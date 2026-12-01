FIXED

Cluster: `testfix-ControlAbsentSocket`. Round 1 made the shutdown notice readable and left the shutdown itself untouched; the
reviewer was right that the test still failed intermittently, and this round fixes that: **the product's GUI exit path
never joined the audio device thread**, so the render thread raced the process teardown and crashed with SIGSEGV after
printing "Shutting down...". Both halves of the finding are therefore real defects, and both are fixed on this branch.

## What the round-1 review pointed at, and what it turned out to be

Reproduced first, with the test's own launch recipe (probe `logs/probe-sigint.py`, which spawns the binary exactly as
`tests/control_socket_harness.py` does): 8 runs, SIGINT after the session marker plus an 8 s window ->
**2 of 8 crashed**: `exit=-11`, a crash report written, and the notice printed in every run
(`logs/probe-rate-2-withlogging.log`). The crash reports name the same instruction every time
(`fault_addr=0x0`, `pc` low bits `…1bc6`, on a thread that is not the pid).

gdb, on the same recipe (`logs/gdb1/gdb-run-1.log`, driver `logs/gdb-probe.sh`):

```
Thread 26 "lmms::AudioDumm" received signal SIGSEGV, Segmentation fault.
#0  libc (memcpy/memmove path)
#1  QArrayDataPointer<lmms::AudioEngineWorkerThread*>::reallocateAndGrow
#2  lmms::AudioEngineWorkerThread::drainDeferredPlayHandleEdits()
#3  lmms::AudioEngineWorkerThread::startAndWaitForJobs()
#4  lmms::AudioEngine::renderStageInstruments()
#5  lmms::AudioEngine::renderNextPeriod()
#6  lmms::AudioDummy::run()

Thread 1 (main, "zene"):
#0 libSDL3   #1 libSDL2-2.0   #4 libc   #5 exit ()   #6 __libc_start_call_main   #8 _start
```

The main thread is **already inside libc `exit()`** - static destructors - while the dummy audio thread is still
rendering. That is the whole defect: nothing joined the render thread before the process began tearing itself down.

## Root cause, with the code

* `src/core/main.cpp:1470` `bool destroyEngine = false;` - set true only on the render path (`:1498`) and the script
  path (`:1647`). The GUI path leaves it false, so `if( destroyEngine ) Engine::destroy();` (`:1984`) never runs for a
  GUI session: the engine is deliberately leaked to the process exit.
* The audio device thread therefore runs until `main` returns. `AudioDummy::run()` (`include/AudioDummy.h:104-125`)
  loops on `AudioDevice::isRunning()` and calls `AudioEngine::renderNextPeriod()` every period; only
  `AudioDevice::stopProcessing()` (reached from `AudioEngine::stopProcessing()`, `include/AudioEngine.h:796`, which is
  private, `:1005` `friend class Engine`) clears that flag and joins the thread.
* Every render pass ends in `AudioEngineWorkerThread::drainDeferredPlayHandleEdits()`, which iterates the **static**
  `QList<AudioEngineWorkerThread*> workerThreads` (`include/AudioEngineWorkerThread.h:207`, defined
  `src/core/AudioEngineWorkerThread.cpp:47`, appended at `:348`, removed at `:358`) - `:121`
  `for (AudioEngineWorkerThread* worker : workerThreads)`. At process exit that static list is destroyed, and the
  render thread's next iteration reads the freed `QArrayData`: `reallocateAndGrow` on a torn refcount, `memcpy` from
  null. It is a use-after-free, so it lands only sometimes - which is exactly the intermittency the reviewer saw.
  The same family is already documented in this tree for a test host: `docs/m0-blocker-fixes-2026-10-09/heap-audioports.md`
  (ASan: heap-use-after-free in the same function, fixed there by calling `Engine::destroy()` from
  `cleanupTestCase()`).

## The fix

Three product files, no behaviour change beyond joining the thread earlier:

1. `include/Engine.h:60-67` - `static void stopAudioEngine();` with the contract in its comment.
2. `src/core/Engine.cpp:97-104` - `Engine::stopAudioEngine()` calls `s_audioEngine->stopProcessing()` behind a null
   check; `Engine::destroy()` (`:108`) now calls it (`:111`) instead of the raw `stopProcessing()`, so there is one
   implementation and the render/script paths are unchanged (a second call returns at once).
3. `src/core/main.cpp:1970-1980` - after the session markers are ended and before `delete app`, the GUI exit path
   calls `Engine::stopAudioEngine()`. Every GUI exit (SIGINT, `control.quit`, a window close) converges on
   `app->exec()` returning (`:1948`), so this one call covers them all; `delete app` and `main`'s return then run
   with no render thread alive.

Registration: `src/core/main.cpp`, `src/core/Engine.cpp` and `include/Engine.h` are already listed in
`tests/upstream-modifications.txt`, so no list change was needed (the fork-sources and no-upstream-regression gates
agree - see below).

## The test: same assertions, deterministic now

`tests/control-absent-socket.py:105-124`: the no-flag instance now also carries `MALLOC_PERTURB_=165`
(`DETERMINISM_ENV`). The defect is a use-after-free, so on an unperturbed heap the freed `QArrayData` often still
reads as plausible and nothing crashes (2 of 8 runs). glibc fills freed memory with that byte, which turns the
stale read into the crash every time: **5 of 5 runs on the unfixed binary, 0 of 5 with the fix** (logs below).
No assertion, timeout or exit expectation was touched - the injected value only makes the existing
clean-exit/crash-report assertions fire every time instead of one run in four.

Test matrix for this fix:

| path | state |
|---|---|
| normal | no-flag instance: no path-socket held over ~375 samples, no socket file, no listening announcement, SIGINT -> exit 3, marker gone, no crash report, shutdown notice present |
| failure | the crash itself: exit -11 and a crash report, both caught (`exit=-11 … crash report written=True` in the red run) |
| sibling exit paths | `control.quit` and a window close reach the same `app->exec()` return; the render and script paths still call `Engine::destroy()`, which now uses the same join |
| exhaustion / reconfiguration | not applicable (two processes, no queue, no reload) |
| audio thread | the new call runs on the control thread inside `main()`; it clears an atomic and joins the device thread. Nothing was added to `renderNextPeriod`/`drainDeferredPlayHandleEdits`, and the audio path itself is unchanged |
| platform | `AudioDevice::stopProcessing()`/`QThread::wait()` are Qt-core and portable; `MALLOC_PERTURB_` is ignored by allocators that do not know it, which only loses the determinism, not the assertion |

## RED / GREEN, this round

| run | command | exit |
|---|---|---|
| red, unfixed binary | `ctest -R '^ControlAbsentSocket$'` after `git apply -R fix.patch` + rebuild | **8** (`SIGINT -> exit=-11 … crash report written=True`) |
| green, fixed binary | same ctest, patch restored + rebuilt | **0** (twice) |
| red, notice removed (round-1 evidence, redone) | `src/gui/GuiApplication.cpp:370` notice commented out + rebuild, ctest | **8** (`stderr carries no 'Shutting down...' line`, exit 3, no crash report) |
| green, notice restored | rebuild, ctest | **0** (twice) |

## Commands and exit codes (this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/testfix-ControlAbsentSocket.r2/logs`)

```
python3 probe-sigint.py build/zene 8   (QT_FORCE_STDERR_LOGGING=1 QT_ASSUME_STDERR_HAS_CONSOLE=1)   -> 2 of 8 exit=-11
MALLOC_PERTURB_=165 … probe-sigint.py build/zene 5   (unfixed)                                     -> 5 of 5 exit=-11
bash gdb-probe.sh build/zene gdb1 2                                                                -> crash caught, backtrace above
cmake --build build --target zene -j4   > build-2-fix.log                                          EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$'  (x4)                                           EXIT=0,0,0,0
MALLOC_PERTURB_=165 … probe-sigint.py build/zene 5   (fixed)                                       -> 5 of 5 exit=3, crash_report=False
… probe-sigint.py build/zene 6   (fixed, no perturb)                                               -> 6 of 6 exit=3, crash_report=False
git diff -- src/core/main.cpp include/Engine.h src/core/Engine.cpp > fix.patch                     EXIT=0 (72 lines)
git apply -R fix.patch                                                                             EXIT=0
cmake --build build --target zene -j4   > build-3-reverted.log                                     EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$'  > ctest-red-reverted-1.log                     EXIT=8
git apply fix.patch                                                                                EXIT=0
cmake --build build --target zene -j4   > build-4-restored.log                                     EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$'  (x2) > ctest-green-restored-{1,2}.log          EXIT=0,0
cmake --build build --target zene -j4   > build-5-notice-mutation.log                              EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$'  > ctest-notice-red-1.log                       EXIT=8
cmake --build build --target zene -j4   > build-6-notice-restored.log                              EXIT=0
cd build/tests && ctest -R '^ControlAbsentSocket$'  (x2) > ctest-green-final-{1,2}.log             EXIT=0,0
cd build/tests && ctest -R '^(ControlNegativeControl|ControlSessionLifecycleTranscript)$'           EXIT=0
        (ControlNegativeControl Passed 16.21 s, ControlSessionLifecycleTranscript Passed 8.31 s)
python3 …/qwen/feature_check.py <worktree>  > gates-1.log                                          EXIT=0
```

Gates (`gates-1.log`): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity, file-length - all PASS, `RESULT: PASS`. `Engine::stopAudioEngine()` has
CCN 2.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reversed the three product
   hunks (`fix.patch`, 72 lines), rebuilt (EXIT=0) and the focused test failed **EXIT=8** on the crash
   (`ctest-red-reverted-1.log`: `SIGINT -> exit=-11 … crash report written=True`); re-applied, rebuilt (EXIT=0),
   and it passed **EXIT=0** twice (`ctest-green-restored-1/2.log`). It also fails deterministically on the unfixed
   binary outside ctest: 5 of 5 probe runs.
2. **Deterministic: no wall-clock timing, sleeps or races.** The determinism comes from an injected allocator
   fill byte (`MALLOC_PERTURB_=165`, `tests/control-absent-socket.py:105-124`), not from timing: on the unfixed
   binary the stale read crashes on every run instead of one in four, and on the fixed binary there is no stale
   read to find. The waits the script uses are bounded polls on process state, the session marker and the exit
   status; the observation window is measured from the positive control's own elapsed time.
3. **Fix at the cause and complete; callers and siblings checked.** One implementation of the join
   (`Engine::stopAudioEngine()`), used by both `Engine::destroy()` and the GUI exit path; the render and script
   paths keep calling `Engine::destroy()` and reach the same join, and a second call is a no-op because
   `AudioDevice::stopProcessing()` clears an atomic flag and `QThread::wait()` returns immediately on a finished
   thread. The GUI exit paths (SIGINT handler -> `qApp->exit(3)`, `control.quit`, a window close) all leave through
   `app->exec()` at `src/core/main.cpp:1948`, so the single call site covers the family.
4. **No collateral damage.** The engine, the song and the project journal are untouched - no `clearProject()`, no
   journalling change, no save/load change, so old projects load and save exactly as before; no limit or check was
   added that any caller could trip. The only ordering change is that the audio device stops a few milliseconds
   earlier, before `delete app`, instead of never. Realtime: the added code is two calls on the control thread
   (`src/core/main.cpp:1980`, `src/core/Engine.cpp:97-104`); nothing new runs in `renderNextPeriod`,
   `renderStageInstruments`, `startAndWaitForJobs` or `drainDeferredPlayHandleEdits`, and the join itself only
   sets an atomic and blocks the control thread - no allocation, lock or log was added to the audio path.
   Undo and control commands are untouched (no command was added, so the snapshot canary does not move).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed. The facts relied on above are the code references in
   "Root cause": `src/core/main.cpp:1470`/`:1984`, `include/AudioDummy.h:104-125`,
   `include/AudioEngine.h:796`/`:1005`, `include/AudioEngineWorkerThread.h:207`,
   `src/core/AudioEngineWorkerThread.cpp:47`, `:121`, `:348`, `:358`.

## Other findings

* `ControlSocketIntegration` is red on this box for its own reason (`FAIL: plugin.list is not broken down by
  format: {'ladspa': 10}`); it reasons about `LMMS_HAVE_LV2`, which this build does not declare
  (`tests/control-socket-integration.py:402-409`). Not touched here.
* **The same defect was making every GUI-exit test flaky.** Any test that ends a GUI `zene` (the whole control
  suite) inherited the race; the fix is in the one place they all pass through, but a lane that sees an isolated
  `exit=-11` with a crash report from an older binary should read it as this bug, not as its own.
* Round 1's finding stands and is still needed: on Qt 6.12 the app's Qt messages reach stderr only with
  `QT_FORCE_STDERR_LOGGING`/`QT_ASSUME_STDERR_HAS_CONSOLE`, which the no-flag instance sets (`.github/workflows/
  build.yml:1223-1229` is the repo's own precedent). Without it the notice assertion cannot see anything on such a
  host.
