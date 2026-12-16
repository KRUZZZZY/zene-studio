FIXED

# new-p14-331: Replacing a task marks the old task cancelled without stopping it

## Verdict: REAL (fixed)

`TaskCenter::doBegin` (src/core/TaskCenter.cpp, formerly :147-151) replaced a still-active task under the same owner/localId by calling `doFinish(..., TaskState::Cancelled, ...)` only. `doFinish` (src/core/TaskCenter.cpp:191-204, `entry->cancel = nullptr` at :199) discards the stored cancel callback, so the old worker kept running; its token's generation is stale, so its later reports were ignored and it vanished from the active list without ever being asked to stop.

## Fix

In `TaskCenter::doBegin` (src/core/TaskCenter.cpp:147-153), copy the stale entry's cancel callback before finishing it, then invoke the copy after the stale entry is marked cancelled:

- src/core/TaskCenter.cpp:150 — `const std::function<void()> stop = stale->cancel;` (a copy, because `doFinish` drops the stored one; mirrors `TaskCenter::cancel` at src/core/TaskCenter.cpp:247-249)
- src/core/TaskCenter.cpp:151-152 — `doFinish(... Cancelled ...)` then `if (stop) { stop(); }`

Order rationale: the old entry is cancelled first, so a cancel callback that synchronously reports `finish(oldToken, ...)` (e.g. `RenderQueue::cancel` src/core/RenderQueue.cpp:506-526, `BatchFreeze::cancel` src/core/BatchFreeze.cpp:448-455, `PeakJobs::cancel` src/core/PeakJobs.cpp:98-108) finds no active entry for the stale generation and is a no-op; the existing generation re-check at src/core/TaskCenter.cpp:154 then also covers a cancel callback that re-enters `begin()` for the same owner/localId (the newer begin wins and this one returns without inserting). Refusing the replacement instead was rejected: `aLateFinishDoesNotEndAReusedLocalId` / `aLateProgressDoesNotChangeAReusedLocalId` (tests/src/core/TaskCenterTest.cpp) encode replacement-with-stale-generation as the intended contract, and a restart-style caller reusing an id (BrowserIndex, below) relies on it.

## Callers and siblings checked

Every `TaskCenter::begin` caller was inspected:

- Monotonic local ids (replacement cannot occur today, fix is inert for them): `BatchFreeze::start` (src/core/BatchFreeze.cpp:274,280-281), `RenderQueue::add` (src/core/RenderQueue.cpp:339,346-347), `StemJobManager::enqueue` (src/core/StemJobManager.cpp:210,215-216), `PeakJobs::start` (src/core/PeakJobs.cpp:79-80), `PluginFactoryBackgroundScan` (`++m_backgroundTaskLocal`, src/core/PluginFactoryBackgroundScan.cpp:131), `StemSplitController::beginPreparation` (`++m_preparationLocal`, src/gui/StemSplitController.cpp:337), video extraction (`nextExtraction++`, src/core/ControlCommandsVideo.cpp:296-300).
- Reused id 0: `BrowserIndex::start` (src/core/BrowserIndex.cpp:265-266, cancel = set atomic flag; guarded by `claim()` at :247 so a second begin while running is refused upstream) and mastering (`src/core/ControlMasteringSupport.cpp:349`, empty cancel, so the fix is a no-op there as before).
- Sibling discard path `TaskCenter::forget` (src/core/TaskCenter.cpp:206-219) intentionally drops cancel callbacks per include/TaskCenter.h:123 ("its cancel functions are dropped") and was left unchanged: both real callers cancel manually around it — `StemJobManager::~StemJobManager` sets every job's `cancelRequested` right after `forget(this)` (src/core/StemJobManager.cpp:124-143), and `StemSplitController::~StemSplitController` sets the preparation's cancel flag before `forget(this)` (src/gui/StemSplitController.cpp:80-85). Invoking callbacks during destruction would run `this`-capturing lambdas (e.g. StemSplitController's `[this, preparation]` cancel at :338) on a dying object.
- `trimFinished`/`clearFinished` only remove already-ended entries whose cancel was dropped at their own finish; no change needed.

No header change, no new control commands, no audio-thread code touched (TaskCenter is main-thread state; the cancel callback already runs on the main thread per include/TaskCenter.h:72).

## Regression test

`TaskCenterTest::replacingATaskCancelsTheOldOne` (tests/src/core/TaskCenterTest.cpp:293-307): begins a cancellable task, begins a replacement under the same owner/localId on the main thread (synchronous via `onMainThread`, no sleeps/races — all state is captured before the asserts and the new task is finished before asserting, so a failure leaves nothing open), then checks the old cancel ran exactly once, the old entry is `Cancelled`, the new entry is a different running task, and late progress/finish reports from the old token do not touch the replacement. The test was compacted after the first gates run (see below) to stay under the 500-code-line file-length ratchet; the definitive RED/GREEN pair below uses the final form.

## Commands and EXIT codes (logs in .../runs/new-p14-331.r1/logs)

RED (test added, product code unchanged):

- `cmake --build build --target TaskCenterTest` > build-2.log — EXIT=0
- `ctest -R '^TaskCenterTest$' --output-on-failure` (from build/tests) > test-2.log — EXIT=8; only the new test failed: `Actual (oldCancels): 0, Expected (1)`, 17 passed / 1 failed.

GREEN (after the fix in src/core/TaskCenter.cpp):

- `cmake --build build --target zene TaskCenterTest` > build-3.log — EXIT=0
- `ctest -R '^TaskCenterTest$' --output-on-failure` > test-3.log — EXIT=0
- Sibling family: `cmake --build build --target BatchFreezeTest RenderTaskLifecycleTest PeakJobsTest TaskIndicatorTest` > build-4.log — EXIT=0; `ctest -R 'TaskCenter|TaskIndicator|PeakJobs|RenderTask|BatchFreeze' --output-on-failure` > test-5.log — EXIT=0 (5/5 passed). (An earlier `ctest` attempt, test-4.log EXIT=8, was only "Not Run" because those binaries had not been built yet; fixed by build-4.)

Proof the test catches the bug (procedure 4b, final test form; fix.patch = `git diff -- src/core/TaskCenter.cpp`):

- `git apply -R .../logs/fix.patch` — EXIT=0; rebuild > build-8.log — EXIT=0; `ctest -R '^TaskCenterTest$'` > test-9.log — EXIT=8 (`oldCancels` actual 0, 17 passed / 1 failed)
- `git apply .../logs/fix.patch` — EXIT=0; rebuild `zene TaskCenterTest` > build-9.log — EXIT=0; `ctest -R '^TaskCenterTest$'` > test-10.log — EXIT=0
- Sibling family re-run on the final form: `ctest -R 'TaskCenter|TaskIndicator|PeakJobs|RenderTask|BatchFreeze'` > test-11.log — EXIT=0 (5/5)

Gates:

- First `feature_check.py` run > gates-1.log — EXIT=1: FAIL file-length, `tests/src/core/TaskCenterTest.cpp` measured 508 code lines (my first test version pushed it over 500). The test was compacted (same scenario and assertions, fewer lines) and the 4b pair above was re-run with the final form.
- Second `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > gates-2.log — EXIT=0: all 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

Files changed: `src/core/TaskCenter.cpp` (fork-NEW file, already registered; no list change needed — fork-sources gate PASS), `tests/src/core/TaskCenterTest.cpp`, and this report.

## Self-check

Answers to the submit_check.py ASK items (first run pre-commit, logs/submit-1.log EXIT=1: only "nothing committed", "working tree clean" and "tests added or changed" failed, which the commit below addresses; gates PASS):

- ? Regression test FAILS with the product change reverted and PASSES with it: YES. `git apply -R` of the `src/core/TaskCenter.cpp`-only patch (logs/fix.patch) + rebuild (build-8.log EXIT=0) + `ctest -R '^TaskCenterTest$'` (test-9.log EXIT=8, `oldCancels` actual 0 vs expected 1, 17 passed/1 failed); `git apply` back (EXIT=0) + rebuild (build-9.log EXIT=0) + same ctest (test-10.log EXIT=0). Both directions run with the final compacted test form.
- ? Deterministic, no wall-clock/sleeps/races: YES. The test (tests/src/core/TaskCenterTest.cpp:293-307) runs entirely on the main thread: `TaskCenter::begin` called from the main thread executes `doBegin` synchronously through `onMainThread` (src/core/TaskCenter.cpp:84-92), so the replacement and the old cancel callback have happened by the next statement — no event-loop waits, timestamps, thread pools or sleeps. The only seam used is the existing public API (`begin`/`progress`/`finish`) plus a counter captured by the old task's cancel lambda.
- ? Fix at the cause and complete — every caller and sibling checked: YES (see "Callers and siblings checked" above). All nine `TaskCenter::begin` call sites were read; the seven monotonic-id callers (BatchFreeze, RenderQueue, StemJobManager, PeakJobs, PluginFactoryBackgroundScan, StemSplitController, video extraction) cannot hit replacement, BrowserIndex (id 0) is guarded by `claim()` and its cancel is an atomic store, mastering's cancel is empty. The sibling discard path `forget()` was deliberately left unchanged because it is documented to drop callbacks (include/TaskCenter.h:123) and both destructor callers cancel manually (src/core/StemJobManager.cpp:124-143, src/gui/StemSplitController.cpp:80-85); `trimFinished`/`clearFinished` only drop already-ended tasks.
- ? No collateral damage: YES. No saved/project data format changes (TaskCenter is session-only state, include/TaskCenter.h:106), no new limits or checks added — the only behaviour change is that a replaced task's existing cancel callback is now invoked once. An empty cancel (mastering, most internal tasks) is a no-op, exactly as before. Neighbour families re-run green: TaskCenterTest, TaskIndicatorTest, PeakJobsTest, RenderTaskLifecycleTest, BatchFreezeTest (test-11.log EXIT=0, 5/5), and the full feature_check gates PASS (gates-2.log EXIT=0). No audio-thread code was touched and no control commands were added.
- ? ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — the verdict is FIXED (real bug, reproduced RED before the fix: test-2.log EXIT=8).
