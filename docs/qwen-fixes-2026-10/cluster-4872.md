FIXED

# Cluster 4872 - session render snapshots can collide across queued jobs

## Verdict: REAL
`renderSource()` in `src/core/ControlCommandsRenderQueue.cpp` (line ~100) named the session snapshot
`zene-queue-<pid>-<epoch ms>.mmp`. Two `render.queue_add` calls in the same millisecond got the same path: the second
`saveProjectFile` overwrote the first snapshot, and the first job to end ran `QFile::remove(job.source)`
(`ControlCommandsRenderQueue.cpp:120,127`, `RenderQueue.cpp` cancel/finish removal of `ownsSource`) on a file the other
job still needed. It is the only place that builds a queue snapshot name.

## Fix
The name gains a `QUuid::createUuid()` component: `zene-queue-<pid>-<ms>-<uuid>.mmp` (`#include <QUuid>`).
The clock now comes from `RenderQueue::snapshotClockMs()`, a test seam (`RenderQueue::setSnapshotClockForTesting`,
`include/RenderQueue.h`, `src/core/RenderQueue.cpp`, in the style of the existing `setReportProbeForTesting`): by default it
returns the real `QDateTime::currentMSecsSinceEpoch()`, so production behaviour is unchanged. No control command added,
nothing on the audio thread, saved projects unaffected (the snapshot is a temp file removed with its job).

## Regression test (round 2: reviewer's test-proves-nothing point addressed)
`tests/src/core/ProjectToolsTest.cpp`, slot `sameMillisecondSessionSnapshotsAreIndependent`. It installs a fixed clock
through the seam, so both `render.queue_add` (`start:false`) requests are taken in the same millisecond with no timing.
The session is changed between the two requests. It then asserts BEHAVIOUR, not the filename format:
1. the two jobs' `source` files differ;
2. the first snapshot's bytes are unchanged after the second save (no overwrite);
3. the second snapshot differs from the first;
4. cancelling the first job removes only its own source and the second source still exists.
The earlier decoy-file test (whose scan could count new files, and which did not force equal timestamps) is gone.
Order of commits: `d18c3cbd76` adds the seam and the test with the original pid-and-clock naming (the test builds and is red on
its behaviour assertion); the UUID change is the product diff proven below, so the red run reverses only the UUID line and the
test still builds.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4872.r2/logs)
- RED (base d18c3cbd76, original naming): `cmake --build build --target ProjectToolsTest -j4` EXIT=0 (build-red.log);
  `cd build/tests && ctest -R '^ProjectToolsTest$' --output-on-failure` EXIT=8 (test-red.log):
  `FAIL! sameMillisecondSessionSnapshotsAreIndependent() 'firstSource != secondSource' returned FALSE (two snapshots share one source file)`.
- GREEN (UUID fix): build EXIT=0 (build-green2.log); ctest EXIT=0 (test-green2.log).
- 4b revert: `git diff -- src/core/ControlCommandsRenderQueue.cpp > fix.patch`; `git apply -R fix.patch` EXIT=0; build EXIT=0 (build-revert.log);
  ctest EXIT=8 (test-revert.log), same FAIL line as above.
- 4b reapply: `git apply fix.patch` EXIT=0; build EXIT=0 (build-reapply.log); ctest EXIT=0 (test-reapply.log).
- Constant-suffix variant (UUID argument replaced by `.arg(QStringLiteral("fixed"))`): build EXIT=0 (build-constant.log);
  ctest EXIT=8 (test-constant.log): same `two snapshots share one source file` FAIL. The file was then restored from a copy and
  `git diff | cmp - fix.patch` EXIT=0.
- Family (zene + ProjectToolsTest ControlRenderJobTest RenderTaskLifecycleTest RenderSourceGuardTest ControlRenderOutputPathTest
  ControlBounceRenderTest RenderJobQueueTest): build EXIT=0 (build-family.log); ctest EXIT=0, 7/7 passed (test-family.log).
  RenderQueue.h changed, and the `zene` target plus every listed render test were rebuilt.
- Gates: `feature_check.py <worktree>` EXIT=0, RESULT: PASS (gates.log).

## Other findings
- Round 1 noted `ControlRenderSurround` (ctest 1035, Python CLI test) failing on two CLI wording checks; unrelated, not re-investigated this round.

Delegation: Haiku ran the red build/test in this round; its second job (revert/variant/family runs) died on an API rate limit, so I ran those builds and tests myself.

## Self-check
- Red/green: with the UUID reversed the test fails (ctest EXIT=8, test-revert.log) and with it applied passes (EXIT=0, test-green2.log / test-reapply.log); the constant-suffix variant also fails (EXIT=8, test-constant.log).
- Deterministic: no sleeps, no wall-clock reliance. The seam is `RenderQueue::setSnapshotClockForTesting` with a fixed clock (1700000000123), so both snapshots share one millisecond by construction. The only variable left is the UUID, which is exactly what the fix adds.
- Cause and completeness: `renderSource()` is the only builder of a queue snapshot name (searched `zene-queue-` and `tempPath()` across the render command files); the sole callers are queueSessionRender -> queued(). Bounce commands do not build snapshot names. `ownsSource` removals only touch the job's own file.
- Collateral: the snapshot is a temp file deleted with its job and never saved or loaded in a project; only its name changed. `project` argument path untouched. The seam defaults to the real clock. No limit, no command, no audio-thread code added.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE evidence is needed.
- Sibling commands (app.*, mastering.*) in ControlCommandsRenderQueue.cpp: unchanged; only renderSource() (used by render.queue_add) was edited.
