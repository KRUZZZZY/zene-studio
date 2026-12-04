FIXED

# Cluster 4872 - session render snapshots can collide across queued jobs

## Verdict: REAL
`renderSource()` in `src/core/ControlCommandsRenderQueue.cpp` (about line 100) named the session snapshot
`zene-queue-<pid>-<epoch ms>.mmp`. Two `render.queue_add` calls in the same millisecond got the same path, the second
`saveProjectFile` overwrote the first snapshot, and the first job to end ran `QFile::remove(job.source)`
(`ControlCommandsRenderQueue.cpp:120,127`, `RenderQueue.cpp:268,530`) on a file the other job still needed.
That is the only place that builds a queue snapshot name (searched `zene-queue-` and `tempPath()` in the render command files).

## Fix
The name gains a `QUuid::createUuid()` component: `zene-queue-<pid>-<ms>-<uuid>.mmp`. `#include <QUuid>` added. No new
command, nothing on the audio thread, saved projects are unaffected (the snapshot is a temp file removed with the job).

## Regression test
`tests/src/core/ProjectToolsTest.cpp`, slot `aSessionSnapshotNeverLandsOnAnExistingFile`.
The test does not race the clock. It points TMPDIR at a scratch dir and plants a decoy file for every name the old
scheme could produce in the next 4 s (`zene-queue-<pid>-<ms>.mmp`), queues two session renders with `start:false`,
and requires that no decoy was overwritten and that the two sources differ and exist. With the old name one of the
queued snapshots lands on a decoy (a name another job already owns), which is the reported overwrite. The 4 s
window is an upper bound that is never waited for. A first version that only queued 60 jobs back to back passed on
the unfixed code (a save takes longer than 1 ms), so it was replaced.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4872.r1/logs)
- RED (before fix, first decoy version): `cmake --build build --target ProjectToolsTest -j4` EXIT=0 (build-red3.log); `cd build/tests && ctest -R ProjectToolsTest --output-on-failure` EXIT=8 (test-red3.log).
  That version's decoy scan also matched the new-style snapshots, so it was corrected (regex on the decoy names only).
- GREEN: build EXIT=0 (build-green2.log); ctest EXIT=0 (test-green2.log), "100% tests passed".
- 4b revert: `git diff -- src/core/ControlCommandsRenderQueue.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build EXIT=0 (build-revert2.log);
  ctest EXIT=8 (test-revert2.log): `FAIL! aSessionSnapshotNeverLandsOnAnExistingFile ... Actual (clobberedDecoys(scratch.path())): 2 Expected (0)`.
- 4b reapply: `git apply fix.patch` EXIT=0; build EXIT=0 (build-reapply2.log); ctest EXIT=0 (test-reapply2.log).
- Family: ControlBounceRenderTest, ControlRenderJobTest, RenderTaskLifecycleTest, RenderSourceGuardTest, ControlRenderOutputPathTest, RenderJobQueueTest, ProjectToolsTest all Passed (test-family2.log; ctest EXIT=8 only because of ControlRenderSurround, below).
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (gates.log).

## Other findings
- `ControlRenderSurround` (ctest 1035, a Python script test) fails on two CLI refusal-wording checks
  (`--channels takes`, `--channels surround is for`). Unrelated to the queue snapshot name; I did not check whether it
  also fails on the base, or whether the CLI binary was stale (it is not a build target I rebuilt).

Delegation: Haiku ran every build and ctest (red, green, revert/reapply, family) and reported exit codes; I read the log lines myself and wrote the fix and test.

## Self-check
- Red/green: with the product change reverted the test fails (ctest EXIT=8, test-revert2.log, clobberedDecoys 2 vs 0); with it applied it passes (EXIT=0, test-green2.log and test-reapply2.log).
- Deterministic: no sleeps, no timing assertion. The seam is the decoy files: every name the old scheme can produce in a 4000 ms window is pre-created in a TMPDIR-redirected scratch dir, so a snapshot that reuses a clock-derived name hits a taken name regardless of scheduling. The window is only an upper bound; a stall longer than it could only make the unfixed code pass, never the fixed code fail.
- Cause and completeness: `ControlCommandsRenderQueue.cpp` renderSource() is the only place that names a queue snapshot (searched `zene-queue-` and `tempPath()` across the render command files). Its callers queueSessionRender -> queued() are the only path; the removal sites (lines 120/127, RenderQueue.cpp:268/530) delete job.source only when ownsSource, now a unique file per job. Bounce commands (ControlCommandsRenderBounce.cpp) do not build snapshot names.
- Collateral: the snapshot is a temp file deleted with its job and never saved or loaded in projects; only its file name changed. The `project` argument path is untouched. No limit added, no command added, no audio-thread code touched.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE evidence is needed.
- Sibling commands (app.*, mastering.*) in ControlCommandsRenderQueue.cpp: unchanged by this fix; only renderSource() (used by render.queue_add) was edited.
