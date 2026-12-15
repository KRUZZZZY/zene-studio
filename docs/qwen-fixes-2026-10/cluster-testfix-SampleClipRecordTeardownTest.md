FIXED

# Cluster testfix-SampleClipRecordTeardownTest — test segfaulted on exit

Verdict: **FIXED** (test-only fix; the product code under test was already correct).

## Finding

`SampleClipRecordTeardownTest` failed in the promoting bar `20261213T013845153Z` (tolerated
because it passed alone). Reproduced on this branch: every test case passes, then the process
segfaults during teardown, so `ctest` reports `(SEGFAULT)` and exits 8.

## Decision: REAL — the test is wrong, the product is right

Evidence from this session:

- Baseline (before any change): `ctest` exit 8, `***Exception: SegFault` after
  `PASS: cleanupTestCase()` / `Totals: 4 passed` (`logs/test-1-baseline.log`). Direct runs:
  4 of 8 segfaulted (exit 139); with `MALLOC_PERTURB_=165` (glibc fills freed heap): **8 of 8**
  segfaulted (`logs/test-3-loop-*.log`, `logs/test-5-perturb-*.log`).
- gdb backtrace of a crashing run (`logs/gdb-out-1.log`): the crash is on thread
  `lmms::AudioDumm` in `AudioEngineWorkerThread::drainDeferredPlayHandleEdits()` →
  `QArrayDataPointer<...>::reallocateAndGrow` → libc, while the main thread is already inside
  libc `exit()` (static destruction). The render thread outlived QtTest's exit path.
- Root cause: `tests/src/core/SampleClipRecordTeardownTest.cpp` called `Engine::init(true)` in
  `initTestCase()` but had **no `cleanupTestCase()`** (verified: neither `Engine::destroy` nor
  `cleanupTestCase` occurred in the file). `Engine::init` starts processing
  (`src/core/Engine.cpp:97` `s_audioEngine->startProcessing()`), which starts the dummy device
  thread (`include/AudioDummy.h:104-126`, loops on `isRunning()` calling `renderNextPeriod()`).
  Every render pass ends in `drainDeferredPlayHandleEdits()`
  (`src/core/AudioEngineWorkerThread.cpp:121`), which iterates the static
  `QList<AudioEngineWorkerThread*> workerThreads` (`:48`, declared
  `include/AudioEngineWorkerThread.h:207`). At process exit that static is destroyed while the
  render thread still iterates it — a use-after-free, hence intermittent (~50% unperturbed).
- The behaviour under test is correct: `~SampleClip` (`src/core/SampleClip.cpp:163-175`) calls
  `releaseRecordTakes()` (`:271-284`), which detaches both slots under
  `requestChangesGuard()` and deletes them after releasing it — the new-p15-177 fix. Both test
  cases pass; nothing in the product needed changing.
- This is the documented precedent: `docs/m0-blocker-fixes-2026-10-09/heap-audioports.md`
  records the identical crash in `AudioPortsModelTest` (init without cleanup) fixed by calling
  `Engine::destroy()` from `cleanupTestCase()`; `tests/src/core/AudioPortsModelTest.cpp:93-95`
  still carries that fix. The GUI exit path got the equivalent join in
  `cluster-testfix-ControlAbsentSocket.md` (`Engine::stopAudioEngine()`,
  `src/core/main.cpp:2045`).

Sibling audit: of all `tests/src` files calling `Engine::init`, only this test started a real
engine without destroying/stopping it. The other hits never init an engine
(`RecordToolsNoEngineTest.cpp`, `SettingsNoEngineTest.cpp`, `WriteRefusalGateTest.cpp` are
engine-free premise tests) and `CollabTransportTest` destroys in its per-case `cleanup()`
(`tests/src/core/CollabTransportTestParts1.h:46-57`). `RecordingRealtimeTest` stops its device
in init instead (`tests/src/core/RecordingRealtimeTest.cpp:265`), which is why it does not
crash. No other test shares this defect.

## Fix (test only, `tests/src/core/SampleClipRecordTeardownTest.cpp`)

1. Added `cleanupTestCase()` calling `lmms::Engine::destroy()` (round 1; round 2 made it
   idempotent — see point 3). `Engine::destroy()` calls `stopAudioEngine()` →
   `AudioEngine::stopProcessing()` → `AudioDevice::stopProcessing()`
   (`src/core/audio/AudioDevice.cpp:137-142`), which clears `m_running` and joins the device
   thread (`stopProcessingThread`, `:158-169`), then destroys the engine (joining the worker
   pool in `~AudioEngine`, `src/core/AudioEngine.cpp:641-674`). After that no render thread
   exists when statics are torn down, so the race is gone structurally — not by timing.
2. The poll loop in `clipDestructionWaitsForTheChangeLockBeforeFreeingHandles()` now calls
   `std::this_thread::yield()` instead of tight-spinning (matching
   `tests/src/plugins/PatmanLoadTest.cpp:296` and `tests/src/core/RackTest.cpp:793`, which poll
   the same seam). The decision is still on state (`modelChangeWaiters()`/`deleted`); the 10 s
   deadline remains a hang guard only. No assertion, timeout or tolerance changed; no skip added.
3. **Round 2 — deterministic regression.** Round 1's negative control relied on the exit-time
   segfault, which an ordinary run without the cleanup passes (reviewer verified). The new
   case `engineTeardownIsOwnedByCleanupTestCase()` (plus an `atexit` guard registered in
   `initTestCase()`) detects a missing/empty teardown deterministically, with no allocator
   perturbation, retries or timing:
   - the meta-object must contain the `cleanupTestCase()` slot
     (`metaObject()->indexOfSlot(...) >= 0`);
   - the engine must be a live, running engine (`audioDev()->isRunning()`,
     `include/AudioDevice.h:136`), so there is a real render thread to join;
   - the case destroys and re-inits the engine and deliberately leaves a LIVE engine for
     `cleanupTestCase()` — if that slot is gone or empty, the `atexit` guard
     (`failIfEngineAliveAtExit()`) fails the process at exit on every run.
   `cleanupTestCase()` is now idempotent (`if (Engine::getSong() != nullptr) destroy();`,
   the `DelayControlsTest` precedent at `tests/src/plugins/DelayControlsTest.cpp:60`) because
   `Engine::destroy()` dereferences `s_projectJournal` unguarded (`src/core/Engine.cpp:119`)
   and nulls the statics via `deleteHelper` (`include/Engine.h:143-148`), so a second call
   would crash. Both original cases are unchanged in what they prove.

## Test matrix

| Path | Covered by |
|---|---|
| normal: armed clip destroyed with no period running | `deletingAnArmedClipQueuesBothPreparedTakes` — 2 takes reaped |
| race: destruction during a held change lock | `clipDestructionWaitsForTheChangeLockBeforeFreeingHandles` — 0 freed before the lock, 2 after |
| failure (the reported defect): engine still alive at exit | `engineTeardownIsOwnedByCleanupTestCase` + atexit guard — slot-missing fails the case, empty slot fails the process (below) |
| reconfiguration: destroy then re-init leaves a live engine | `engineTeardownIsOwnedByCleanupTestCase` part (c) — statics null after destroy, live again after init |
| exhaustion/reconfiguration: clip with no armed takes | unchanged path (null slots); family suites pass |
| audio-thread constraints | fix is test-side control-thread code; nothing added to any render function |
| supported platforms | `Engine::destroy()` and `std::this_thread::yield()` are already used by neighbouring tests; no Qt-6-only API, no new header |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-SampleClipRecordTeardownTest.r1/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build baseline | `cmake --build build --target SampleClipRecordTeardownTest -j4` | 0 | `build-1.log` |
| RED baseline | `cd build/tests && ctest -R SampleClipRecordTeardownTest --output-on-failure` | 8 (SEGFAULT after 4 passed) | `test-1-baseline.log` |
| RED direct ×8 | `./SampleClipRecordTeardownTest` ×8 | 139 ×4 of 8 | `test-3-loop-*.log` |
| RED perturbed ×8 | `MALLOC_PERTURB_=165 ./SampleClipRecordTeardownTest` ×8 | 139 ×8 of 8 | `test-5-perturb-*.log` |
| backtrace | `gdb -batch -ex run -ex "thread apply all bt" --args ./SampleClipRecordTeardownTest` | SIGSEGV in `drainDeferredPlayHandleEdits` | `gdb-out-1.log` |
| build GREEN | `cmake --build build --target SampleClipRecordTeardownTest -j4` | 0 | `build-2-green.log` |
| GREEN ctest | `cd build/tests && ctest -R SampleClipRecordTeardownTest --output-on-failure` | 0 | `test-6-green.log` |
| GREEN perturbed ×8 + direct ×4 | `MALLOC_PERTURB_=165 ./SampleClipRecordTeardownTest` ×8; plain ×4 | 0 ×12 | `test-7-green-perturb-*.log`, `test-8-green-direct-*.log` |
| save fix | `git diff -- tests/src/core/SampleClipRecordTeardownTest.cpp > logs/fix.patch` | 0 | `fix.patch` |
| revert fix | `git apply -R logs/fix.patch` | 0 | — |
| rebuild reverted | `cmake --build build --target SampleClipRecordTeardownTest -j4` | 0 | `build-3-reverted.log` |
| 4b RED (perturbed ctest) | `MALLOC_PERTURB_=165 ctest -R SampleClipRecordTeardownTest --output-on-failure` | 8 (SEGFAULT) | `test-9-red-perturbed.log` |
| 4b RED direct ×3 | `MALLOC_PERTURB_=165 ./SampleClipRecordTeardownTest` ×3 | 139 ×3 | `test-10-red-direct-*.log` |
| restore fix | `git apply logs/fix.patch` | 0 | — |
| rebuild restored | `cmake --build build --target SampleClipRecordTeardownTest -j4` | 0 | `build-4-restored.log` |
| 4b GREEN (perturbed ctest) | `MALLOC_PERTURB_=165 ctest -R SampleClipRecordTeardownTest --output-on-failure` | 0 | `test-11-green-restored.log` |
| family build | `cmake --build build --target RecordingRealtimeTest RecordingLatencyTest SampleClipStretchTest -j4` | 0 | `build-5-family.log` |
| family ctest (4 suites) | `ctest -R 'RecordingRealtimeTest\|RecordingLatencyTest\|SampleClipStretchTest\|SampleClipRecordTeardownTest'` | 0 (4 of 4) | `test-12-family.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` | `gates-1.log` |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> testfix-SampleClipRecordTeardownTest` | see `## Self-check` | `submit-1.log` |

Note on step 4b: the "product change" of this cluster is the test's own teardown (the product
code was correct), so the patch reversed/restored is `tests/src/core/SampleClipRecordTeardownTest.cpp`
itself. Without it the binary segfaults (ctest 8 / direct 139 under the allocator perturb);
with it, exit 0. The defect's original intermittent form (no perturb) also reproduces the
segfault ~half the time (`test-3-loop-*.log`).

### Round 2 commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-SampleClipRecordTeardownTest.r2/logs`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build GREEN (round-2 test) | `cmake --build build --target SampleClipRecordTeardownTest -j4` | 0 | `build-1-green-attempt.log` |
| GREEN ctest | `cd build/tests && ctest -R '^SampleClipRecordTeardownTest$' --output-on-failure` | 0 (5 passed) | `test-1-green.log`, `test-2-green-direct.log` |
| save fix | `git diff -- tests/src/core/SampleClipRecordTeardownTest.cpp > logs/fix.patch` | 0 | `fix.patch` |
| negative control A: slot removed | edit out `cleanupTestCase()`, rebuild (`build-2-nocleanup.log`, EXIT=0), `ctest -R '^SampleClipRecordTeardownTest$' --output-on-failure` (ordinary run, no perturb) | **8** — `FAIL! engineTeardownIsOwnedByCleanupTestCase() 'slotIndex >= 0' returned FALSE` + atexit guard message | `test-3-red-nocleanup.log` |
| negative control B: slot emptied | empty `cleanupTestCase()` body, rebuild (`build-3-emptycleanup.log`, EXIT=0), same ctest | **8** — all 5 cases pass, then atexit guard fails the process (`engine still alive at process exit`) | `test-4-red-empty.log` |
| restore fix | `git apply logs/fix.patch` (after `git checkout -- <test>` discarded the control edits; the patch holds the round-2 version) | 0 | `build-4-restored.log` |
| 4b GREEN | rebuild + `ctest -R '^SampleClipRecordTeardownTest$' --output-on-failure` | 0 | `test-5-green-restored.log` |
| GREEN direct ×3 + perturbed ×2 | `./SampleClipRecordTeardownTest` ×3; `MALLOC_PERTURB_=165 ./SampleClipRecordTeardownTest` ×2 | 0 ×5 | `test-6-green-direct-*.log`, `test-7-green-perturb-*.log` |
| family | build + `ctest -R 'RecordingRealtimeTest\|RecordingLatencyTest\|SampleClipStretchTest\|SampleClipRecordTeardownTest'` | 0 (4 of 4) | `build-5-family.log`, `test-8-family.log` |
| gates | `feature_check.py <worktree>` | 0, `RESULT: PASS` | `gates-1.log` |
| completion check | `submit_check.py <worktree> testfix-SampleClipRecordTeardownTest` | see `## Self-check` | `submit-1.log` |

Round-2 RED summary: with the cleanup slot removed, an ordinary (unperturbed) run now FAILS
deterministically (ctest EXIT=8) on two independent detections — the meta-object slot check and
the atexit guard. With the slot present but emptied, the case itself passes and the atexit
guard alone fails the process (EXIT=8). Restored, EXIT=0.

## Self-check

1. **The regression test FAILS without the change and PASSES with it.** Round 1 (r1 logs):
   reverted (`git apply -R logs/fix.patch`, rebuild EXIT=0): perturbed `ctest` EXIT=8
   (`test-9-red-perturbed.log`, SEGFAULT), direct EXIT=139 ×3; restored: EXIT=0 (8/8 perturbed,
   4/4 plain). Round 2 (r2 logs), both on ordinary unperturbed runs: cleanup slot removed →
   `ctest` EXIT=8 (`test-3-red-nocleanup.log`: meta-object FAIL + atexit guard); slot emptied →
   `ctest` EXIT=8 (`test-4-red-empty.log`: atexit guard alone); restored
   (`git apply logs/fix.patch`, rebuild EXIT=0) → `ctest` EXIT=0 (`test-5-green-restored.log`),
   direct ×3 and perturbed ×2 EXIT=0.
2. **Deterministic.** Round 2 removed the dependence on the exit-time race and on
   `MALLOC_PERTURB_`: the lifecycle case asserts state (slot exists; `audioDev()->isRunning()`
   true; statics null after destroy, live after re-init) and leaves a live engine for
   `cleanupTestCase()`, while the `atexit` guard fails the process if the engine is still
   alive at exit — every run, no timing. The lock test still decides on state
   (`AudioEngine::modelChangeWaiters()`, `SampleRecordHandle::takesReaped()`), never elapsed
   time; the added `yield()` only changes scheduling fairness. No sleep, no widened timeout.
3. **Fix at the cause and complete.** Cause: the test started a real engine and never tore it
   down. `cleanupTestCase()` now destroys it (the `heap-audioports` precedent). Siblings audited:
   every other test calling `Engine::init` either destroys/stops the engine or never inits one
   (list above); `RecordingRealtimeTest` stops its device in init. No product file changed, so
   no caller of product code is affected.
4. **No collateral damage.** Only test-file teardown changed: no product code, no save/load, no
   project data, no new limit or check. Family suites (`RecordingRealtimeTest`,
   `RecordingLatencyTest`, `SampleClipStretchTest`) pass unchanged (r1 `test-12-family.log`;
   r2 `test-8-family.log`, EXIT=0). Nothing runs on the audio thread; no allocation/lock/log added
   anywhere; no command or undo step touched (no control command added). The lifecycle case's
   destroy/re-init runs on the control thread exactly as `Engine::destroy()`/`init()` do elsewhere.
5. **Verdict evidence.** Verdict is FIXED (test repair), not ALREADY-FIXED/FALSE-POSITIVE. The
   code showing the defect: missing teardown in the test vs `Engine::init` starting processing
   (`src/core/Engine.cpp:97`), the static list iterated on the render thread
   (`src/core/AudioEngineWorkerThread.cpp:48`, `:121`), and the precedent fix
   (`tests/src/core/AudioPortsModelTest.cpp:93-95`). The product behaviour the test proves is
   correct at `src/core/SampleClip.cpp:163-175` and `:271-284`.

## Other findings

- `tests/src/core/PhaseDSidechainTest.cpp:1241-1244` and
  `tests/src/core/MpeInputPathTest.cpp:661-664` contain the same tight-spin poll on
  `modelChangeWaiters()` without `yield()`. They were not part of this finding and were left
  alone; worth the same one-line scheduling fix if either flakes under load.
- The wider family of "engine started, process exits without joining" is now covered at every
  entry point except a raw `Engine::init` host that never calls destroy/stop — that remains a
  host-contract obligation (as in `heap-audioports`), not a product defect to harden further here.
