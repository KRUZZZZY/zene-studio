ALREADY-FIXED

new-p17-232: ALREADY-FIXED

Finding: "Latency refresh reads the target vector after its lock has been released". `refreshClips` called
`clip->objects()`, which returns a reference to `m_objects` after its lock is released, checked `.empty()`, and then
fetched `firstObject()` separately.

## Evidence

- The code the finding describes is gone. Commit `b031787768` ("fix: snapshot automation targets during latency
  refresh (new-p16-299)") changed exactly that line, from
  `on && !clip->objects().empty() ? upstreamFrames(clip->firstObject()) : 0` to a locked snapshot.
  `git merge-base --is-ancestor b031787768 HEAD` returned ANCESTOR_EXIT=0, so the fix is on this branch.
- Current code: `src/core/AutomationLatency.cpp:284-287`. The refresh copies `clip->objectsSnapshot()` and passes that
  copy to `sharedTargetLatency`. The legacy `objects()` reference and the separate `firstObject()` call are not used.
- `src/core/AutomationClip.cpp:344-348`: `objectsSnapshot()` copies `m_objects` while it holds `m_clipMutex`. This is
  the same mutex `removeObject` holds while it erases (`src/core/AutomationClip.cpp:239-244`). The copy is either
  entirely before a removal or entirely after it. The vector holds `QPointer<AutomatableModel>`
  (`include/AutomationClip.h:77`), so an element whose model has been destroyed reads as null, and
  `sharedTargetLatency` skips it (`src/core/AutomationLatency.cpp:142`).
- Lifetime and threads. Every caller of `refreshClips` runs on the UI thread, and so do removal and model destruction:
  - The poll `QTimer` is created in `AutomationLatency::poll` (`src/core/AutomationLatency.cpp:248`) and is never moved
    to another thread (no `moveToThread` in the file). It fires on the UI thread that called `setEnabled` or `load`.
  - `setEnabled` is called from `src/core/ControlCommandsW3Engine.cpp:64`. Control handlers run on the UI thread
    through `ControlRegistry::runOnUiThread` (`src/core/ControlRegistry.cpp:219-230`, `Qt::BlockingQueuedConnection`).
  - `refreshAfterProjectLoad` is called from Song load (`src/core/Song.cpp:2358`). The `projectLoaded` one-shot is
    queued on `m_poll`'s thread (`src/core/AutomationLatency.cpp:389-391`).
  - The only production `removeObject` caller is the GUI `src/gui/clips/AutomationClipView.cpp:124`.
  - The audio thread only reads the published scalar banks (`readSnapshot`, `src/core/AutomationLatency.cpp:204-221`).

  So no other thread can destroy a target in the middle of a refresh, and the change guard (which exists to exclude
  the render thread) is not needed for this control-thread read. Local TSan does not run on this box; this
  concurrency conclusion comes from reading the code, as cited above.
- An existing regression test covers it: `W3EngineTest::latencyRefreshUsesTargetStateCapturedUnderItsLock`
  (`tests/src/core/W3EngineTest.cpp:304-338`). It uses the LMMS_TESTING seam `AutomationClip::setObjectsReadProbeForTest`
  (`src/core/AutomationClip.cpp:333-336`) to remove the target at the exact unlocked point in `objects()`. Its RED
  run (EXIT=8, 0 frames stamped instead of 64) and GREEN run (EXIT=0) against the original code are recorded in
  `docs/qwen-fixes-2026-10/cluster-new-p16-299.md`.

## Commands run this session (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-232.r1/logs)

- `cmake --build build --target zene W3EngineTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?`: EXIT=0
- From `build/tests`: `ctest -R '^W3EngineTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`:
  EXIT=0 (`100% tests passed out of 1`)
- From `build/tests`: `./W3EngineTest latencyRefreshUsesTargetStateCapturedUnderItsLock > .../logs/test-2.log 2>&1; echo EXIT=$?`:
  EXIT=0. The test binary sends no per-function text to the log, only fontconfig noise. QtTest exits non-zero for an
  unknown or failing function, so EXIT=0 shows the function ran and passed.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gate-1.log 2>&1; echo EXIT=$?`:
  EXIT=0 (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS)

No product code or test changed in this job. The commit contains only this report.

## Self-check

- Regression test fails without the fix and passes with it: there is no new product change. The existing test
  `latencyRefreshUsesTargetStateCapturedUnderItsLock` was RED (EXIT=8) with the old refresh and GREEN (EXIT=0) with
  the snapshot, as recorded in cluster-new-p16-299.md. It passes on this branch this session (test-1.log and
  test-2.log, EXIT=0).
- Deterministic: yes. It has no sleeps and no timing. The `setObjectsReadProbeForTest` seam performs the removal
  synchronously at the unlocked point.
- At the cause and complete: refresh uses `objectsSnapshot()` (`AutomationLatency.cpp:285`). There are no other
  production callers of `AutomationClip::objects()` in `AutomationLatency.cpp`. The sibling read
  `compensatedClips` (`AutomationLatency.cpp:304-317`) reads only per-clip scalars and no target vector.
- No collateral damage: no file changed except this report. Save and load are unchanged.
- ALREADY-FIXED evidence: `src/core/AutomationLatency.cpp:284-287`, `src/core/AutomationClip.cpp:344-348`, and commit
  `b031787768` (an ancestor of HEAD). The thread facts are at the file:line citations above.

Delegation: one Haiku built zene and W3EngineTest, ran ctest and the gates, and reported the exit codes and the gate
table. A second Haiku traced the threads: it confirmed `runOnUiThread` and that `poll` has no `moveToThread`. Its shell
search was blocked, so I found the removeObject and setEnabled callers myself with fff. Sonnet was not used: there was
no fix or test to write.

## Other findings

- None.

## Re-verification (second session, r1)

- `git merge-base --is-ancestor b031787768 HEAD; echo ANC=$?`: ANC=0. Cited lines rechecked: `AutomationLatency.cpp:285`
  (`objectsSnapshot()`), `AutomationClip.cpp:239` (`removeObject` locks `m_clipMutex`), `AutomationClip.cpp:344-347`.
- `cmake --build build --target zene W3EngineTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?`: EXIT=0
- From `build/tests`: `ctest -R '^W3EngineTest$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?`: EXIT=0
  (`100% tests passed out of 1`)
- From `build/tests`: `./W3EngineTest latencyRefreshUsesTargetStateCapturedUnderItsLock > .../logs/test-5.log 2>&1; echo EXIT=$?`: EXIT=0
- `submit_check.py ... new-p17-232 > .../logs/submit-2.log 2>&1; echo EXIT=$?`: EXIT=0, `RESULT: PASS - submit`

Delegation (second session): one Haiku ran the build, the ctest and the direct test run, and reported the exit codes. I
checked the logs' tails myself.
