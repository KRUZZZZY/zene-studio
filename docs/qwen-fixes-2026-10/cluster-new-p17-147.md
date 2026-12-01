FIXED

# cluster new-p17-147: a cancelled render reports the exit code of the process the queue killed

## Verdict and evidence

REAL, reproduced before the fix and proven by execution in this session.

`src/core/RenderQueue.cpp` on base 005dcb217 recorded a job's exit code only inside `conclude()`:

- `src/core/RenderQueue.cpp:241-255` - `conclude()` sets `job->exitCode = exitCode` (line 244).
- `src/core/RenderQueue.cpp:268-279` - `endJob()` called it only for a job still running: before the fix the
  guard was `const bool written = running && conclude(job, ok, exitCode, error);` (now line 277), so a job
  whose state had already changed never reached it.
- `src/core/RenderQueue.cpp:516-524` - `cancel()` sets `job->state = RenderJob::State::Cancelled` before
  the killed child's `QProcess::finished` arrives, so `running` was false in `endJob()` and the status the
  process really exited with was dropped. `RenderJob::exitCode` kept its default 0
  (`include/RenderQueue.h:71`), which is a process's code for success.

The sibling path already did the right thing, which is the intended contract:
`src/core/RenderQueueBounce.cpp:177` sets `job->exitCode = exitCode` in `bounceProcessEnded()` before it
tests for `RenderJob::State::Cancelled`. So a cancelled bounce carried the killed process's status while a
cancelled render did not.

Executed red (test-5.log, exit 8): `a render killed by the queue reported exit 0`, and a job cancelled
before its turn reported `exit_code 0` where the queue has no process to point at.

## The fix

Two product files, 15 lines:

- `include/RenderQueue.h:71-74` - `exitCode` documented as the status the child reported, plus
  `RenderJob::NoProcessExitCode = -1` for a job that ends without a process of its own. -1 is the value the
  queue already used for "could not be started" (`src/core/RenderQueue.cpp:422`).
- `src/core/RenderQueue.cpp:256-262` - `stoppedExitCode()`: a stopped render or bounce reports the status of
  the process that was killed; a conversion reports `NoProcessExitCode`, because its work is a worker of this
  process and has no exit status.
- `src/core/RenderQueue.cpp:276` - `endJob()` records that value for a cancelled job. `conclude()` stays the
  running path: it also fails the job, which a cancelled job must not become.
- `src/core/RenderQueue.cpp:540` - `cancelQueued()` records `NoProcessExitCode` for a job dropped before its
  turn. A job cancelled while its report is being read keeps the status `conclude()` already recorded, which
  is truthful (the process exited and wrote its file; only the report was dropped).

A conversion that fails rather than being cancelled is untouched: it is still running when `finish()` runs,
so `conclude()` records the worker's 1 exactly as before.

## Test matrix

| Path | Case |
| --- | --- |
| normal | `RenderTaskLifecycleTest::aRendersExitCodeStaysTheChildsOwn` - a render that writes its file reports `exit_code 0` and `done` |
| failure | same case, second half - a child that exits 3 leaves the job `failed` with `exit_code 3` |
| cancellation of a running render (the report) | `RenderTaskLifecycleTest::aCancelledRenderReportsTheKilledProcessExitCode` - killed child, `cancelled`, `exit_code != 0` |
| cancellation before the job starts | `RenderTaskLifecycleTest::aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode` - `cancelled`, `exit_code -1`, `started_ms 0` |
| exhaustion | `ControlRenderJobTest::staleTargetAndCapacityRefusalAreSafeAndVisible` (MaxJobs full, cancel-all, clear) - passes unchanged |
| reconfiguration | none: the job's export preset is snapshotted at `add()` and untouched by this change; no config key added |
| audio thread | none touched: `RenderQueue` runs on the control thread; the patch allocates, locks, waits and logs nothing, and no per-period render code was edited |
| platforms | the assertion is "not 0" for a killed child, never a signal number, so the Windows `TerminateProcess` value passes too; no Qt-6-only API and no new `#ifdef` in the test |

Determinism: the test never sleeps and never races. Its seams are the fake child's environment knobs
(`ZENE_FAKE_RENDER_PID_PATH`, `ZENE_FAKE_RENDER_DELAY_MS`, `ZENE_FAKE_RENDER_FAIL`, the seam
`ControlRenderJobTest` already uses). It waits on two observable states only: the child's pid file exists (the
child is up), and `RenderQueue::isRunning()` is false again (the `releaseCurrent()` inside `finish()` has
run, i.e. the status is recorded). `QTRY_*` pumps the event loop; the only sleep is inside the stand-in child,
where it holds the queue slot open.

## Commands and exit codes

Run from the worktree, except ctest, which ran from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-147.r1/logs`.

    cmake --build build --target RenderTaskLifecycleTest -j4 > .../logs/build-6.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-6.log; exit $ec
    Exit: 0

    ctest -R '^RenderTaskLifecycleTest$' --output-on-failure > .../logs/test-5.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-5.log; exit $ec
    Exit: 8 (RED: aCancelledRenderReportsTheKilledProcessExitCode, aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode)

    git apply .../logs/fix.patch > .../logs/patch-4.log 2>&1; echo "apply_exit=$?" | tee -a .../logs/patch-4.log
    Exit: 0

    cmake --build build --target zene RenderTaskLifecycleTest ControlRenderJobTest BounceOutputsTest ProjectToolsTest RenderQueueFreezeRefusalTest RenderSourceGuardTest TaskCenterTest RenderMenuQueueTest -j4 > .../logs/build-7.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-7.log; exit $ec
    Exit: 0

    ctest -R '^(RenderTaskLifecycleTest|ControlRenderJobTest|BounceOutputsTest|ProjectToolsTest|RenderQueueFreezeRefusalTest|RenderSourceGuardTest|TaskCenterTest|RenderMenuQueueTest)$' --output-on-failure > .../logs/test-6.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-6.log; exit $ec
    Exit: 0 (8 of 8 passed)

    git diff -- include/RenderQueue.h src/core/RenderQueue.cpp > .../logs/fix.patch; git apply -R .../logs/fix.patch
    Exit: diff_exit=0, apply_reverse_exit=0 (patch-5.log)

    cmake --build build --target zene RenderTaskLifecycleTest -j4 > .../logs/build-8.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-8.log; exit $ec
    Exit: 0

    ctest -R '^RenderTaskLifecycleTest$' --output-on-failure > .../logs/test-7.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-7.log; exit $ec
    Exit: 8 (inverse-patch RED, the same two cases)

    git apply .../logs/fix.patch > .../logs/patch-6.log 2>&1; echo "apply_exit=$?" | tee -a .../logs/patch-6.log
    Exit: 0

    cmake --build build --target zene RenderTaskLifecycleTest -j4 > .../logs/build-9.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-9.log; exit $ec
    Exit: 0

    ctest -R '^RenderTaskLifecycleTest$' --output-on-failure > .../logs/test-8.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-8.log; exit $ec
    Exit: 0 (reapplied-fix GREEN)

    ctest -R '^(RenderTaskLifecycleTest|ControlRenderJobTest|BounceOutputsTest|ProjectToolsTest|RenderQueueFreezeRefusalTest|RenderSourceGuardTest|TaskCenterTest|RenderMenuQueueTest)$' --output-on-failure > .../logs/test-9.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-9.log; exit $ec
    Exit: 0 (8 of 8 after the reapply)

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-147 > .../logs/gate-2.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/gate-2.log; exit $ec
    Exit: 0 (RESULT: PASS, every row PASS)

## Detour, recorded because it shaped the result

The cases were first written in `tests/src/core/ControlRenderJobTest.cpp`, the queue's own test file. There
they failed and passed exactly as they do now (test-1.log exit 8, test-3.log exit 8 inverse-patch, test-4.log
exit 0), but `feature_check.py` then failed `file-length`: that file was at 497 counted code lines, and
pushing it to 565 made it a new over-500 item (gate-1.log, RESULT: FAIL). A new test file was not available
either: a new target needs a configure, and this lane's cmake guard refuses one
(`bunny-guard: configuring is the parent's job` - configure-1.log, exit 97). The cases therefore moved,
unchanged in content, into `tests/src/core/RenderTaskLifecycleTest.cpp` (206 lines, the file that already
owns a render's cancel lifecycle and the fake-child seams), and all evidence above was produced there.
`ControlRenderJobTest.cpp` is unmodified. No registration list changed, because the final file is already in
`tests/fork-sources.txt:2927`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverting
  only `include/RenderQueue.h` and `src/core/RenderQueue.cpp` and rebuilding gives
  `ctest -R '^RenderTaskLifecycleTest$'` exit 8 (test-7.log; the two new cases fail, the other five pass);
  reapplying the patch gives exit 0 (test-8.log). The same pair was measured before the fix was ever applied
  (test-5.log exit 8) and after it (test-6.log exit 0).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** It uses the stand-in child's `ZENE_FAKE_RENDER_PID_PATH` (its pid file is the "child is up"
  signal), `ZENE_FAKE_RENDER_DELAY_MS` (held open inside the child, not in the test) and
  `ZENE_FAKE_RENDER_FAIL` (exit 3). The waits are `QTRY_VERIFY_WITH_TIMEOUT` on two product states - the pid
  file exists, and `RenderQueue::isRunning()` is false again after `finish()` recorded the status - and on
  `render.queue_report` states. No `QTest::qWait`, no fixed sleep, no thread of the test's own.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** `endJob()` has one caller (`finish()`, `src/core/RenderQueue.cpp:451`), and `finish()` is
  reached from the render process's `finished`/`errorOccurred` handlers and from the conversion worker; all
  three were checked. The siblings: the bounce path already recorded the status
  (`src/core/RenderQueueBounce.cpp:177`), a queued cancel now records the sentinel
  (`src/core/RenderQueue.cpp:540`), a conversion that fails instead of being cancelled still records 1
  through `conclude()`, and a render cancelled while reporting keeps the 0 its successful process reported.
  The value's only consumers are `render.queue_report`/`render.queue_list`
  (`src/core/ControlCommandsRenderQueue.cpp:78`), which pass it through unchanged.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers.** Nothing here is persisted: queue jobs are session state and are never saved,
  so no project or preset file changes shape. No limit, range check or refusal was added or moved; the only
  new value is a constant that cannot reject a caller. The whole render/bounce/queue/freeze family
  (`ControlRenderJobTest`, `BounceOutputsTest`, `RenderQueueFreezeRefusalTest`, `RenderSourceGuardTest`,
  `TaskCenterTest`, `ProjectToolsTest`, `RenderMenuQueueTest`, `RenderTaskLifecycleTest`) passes on the fixed
  tree: test-6.log and test-9.log, exit 0, 8 of 8.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the execution above
  shows the defect before the change.
- No control command was added (no `ControlCommandsSnapshot` change), no undo step was added or merged, and
  no audio-thread code was touched.

## Other findings

- A job still `queued` (not cancelled) reports `exit_code 0` in `render.queue_add`/`render.queue_list`,
  because `RenderJob::exitCode` starts at 0. That is outside this finding (nothing was stopped and nothing
  failed); changing it would alter the payload of every queued job, so it was left alone.
- A cancelled job's `finished_ms` is the moment `cancel()` ran, not the moment its killed process was reaped,
  so it can precede the recorded exit code by the kill latency. Pre-existing and out of scope; the exit code
  is now the part that is truthful.
