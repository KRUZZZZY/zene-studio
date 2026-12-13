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

1. Added `cleanupTestCase() { lmms::Engine::destroy(); }` (`:107-110`). `Engine::destroy()`
   calls `stopAudioEngine()` → `AudioEngine::stopProcessing()` →
   `AudioDevice::stopProcessing()` (`src/core/audio/AudioDevice.cpp:137-142`), which clears
   `m_running` and joins the device thread (`stopProcessingThread`, `:158-169`), then destroys
   the engine (joining the worker pool in `~AudioEngine`,
   `src/core/AudioEngine.cpp:641-674`). After that no render thread exists when statics are torn
   down, so the race is gone structurally — not by timing.
2. The poll loop in `clipDestructionWaitsForTheChangeLockBeforeFreeingHandles()` now calls
   `std::this_thread::yield()` instead of tight-spinning (matching
   `tests/src/plugins/PatmanLoadTest.cpp:296` and `tests/src/core/RackTest.cpp:793`, which poll
   the same seam). The decision is still on state (`modelChangeWaiters()`/`deleted`); the 10 s
   deadline remains a hang guard only. No assertion, timeout or tolerance changed; no skip added.

Both original cases are unchanged in what they prove: deleting an armed clip queues both
prepared takes, and the destructor waits for the change lock before freeing either handle.

## Test matrix

| Path | Covered by |
|---|---|
| normal: armed clip destroyed with no period running | `deletingAnArmedClipQueuesBothPreparedTakes` — 2 takes reaped |
| race: destruction during a held change lock | `clipDestructionWaitsForTheChangeLockBeforeFreeingHandles` — 0 freed before the lock, 2 after |
| failure (the reported defect): process exit with the engine still running | whole-binary exit code: segfault without the fix, clean exit with it (below) |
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

## Self-check

1. **The regression test FAILS without the change and PASSES with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuild EXIT=0): perturbed `ctest` EXIT=8 (`test-9-red-perturbed.log`,
   SEGFAULT), direct runs EXIT=139 ×3 (`test-10-red-direct-*.log`). Restored
   (`git apply logs/fix.patch`, rebuild EXIT=0): perturbed `ctest` EXIT=0 (`test-11-green-restored.log`),
   8/8 perturbed and 4/4 plain direct runs EXIT=0 (`test-7-*`, `test-8-*`). Baseline before the
   fix: `ctest` EXIT=8 (`test-1-baseline.log`).
2. **Deterministic.** The crash is a use-after-free, so the perturb byte (`MALLOC_PERTURB_=165`,
   glibc's freed-memory fill) makes the stale read crash every run instead of ~half (8/8 red,
   0/8 green) — the same technique as `cluster-testfix-ControlAbsentSocket.md:73-78`. The fix
   removes the race structurally: `Engine::destroy()` joins the device thread and worker pool
   before statics are torn down, independent of timing. The lock test still decides on state
   (`AudioEngine::modelChangeWaiters()`, `SampleRecordHandle::takesReaped()`), never elapsed
   time; the added `yield()` only changes scheduling fairness. No sleep, no widened timeout.
3. **Fix at the cause and complete.** Cause: the test started a real engine and never tore it
   down. `cleanupTestCase()` now destroys it (the `heap-audioports` precedent). Siblings audited:
   every other test calling `Engine::init` either destroys/stops the engine or never inits one
   (list above); `RecordingRealtimeTest` stops its device in init. No product file changed, so
   no caller of product code is affected.
4. **No collateral damage.** Only test-file teardown changed: no product code, no save/load, no
   project data, no new limit or check. Family suites (`RecordingRealtimeTest`,
   `RecordingLatencyTest`, `SampleClipStretchTest`) pass unchanged (`test-12-family.log`, EXIT=0).
   Nothing runs on the audio thread; no allocation/lock/log added anywhere; no command or undo
   step touched (no control command added).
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
