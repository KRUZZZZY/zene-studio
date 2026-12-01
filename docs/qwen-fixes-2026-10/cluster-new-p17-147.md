FIXED

# cluster new-p17-147: a cancelled render reports the exit code of the process the queue killed

## Verdict and evidence

REAL, reproduced before the fix and proven by execution. The product fix is unchanged from round 1; round 2
replaced the running-cancellation regression's timed child delay with a release file, because the old seam
could fail on the fixed code when the child finished before the case cancelled (reviewer's point, reproduced
below).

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

## The fix

Two product files, 15 lines, committed in c8e83a7764 and unchanged in round 2:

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

## The regression, and why round 2 replaced its seam

`tests/src/core/RenderTaskLifecycleTest.cpp` holds the three cases; the running-cancellation one no longer
uses a duration:

- `aCancelledRenderReportsTheKilledProcessExitCode` - the child is held on a **release file** this case never
  writes (`ZENE_FAKE_RENDER_HOLD_PATH`). The child registers its pid, then waits until that file exists
  (`waitForRelease()`, bounded at ten minutes only so a case that dies cannot leak a child). It therefore
  cannot finish before the case cancels it, however long the case takes.
- `aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode` - a job cancelled while still queued reports
  `-1` and `started_ms 0`.
- `aRendersExitCodeStaysTheChildsOwn` - a render that writes its file reports 0 and `done`; a child that
  exits 3 leaves the job `failed` with `exit_code 3`.

Round 1's failure, reproduced on the fixed code before the seam changed. The reviewer paused the test after
its child started and resumed seven seconds later; with the old 5000 ms child delay the child had already
exited 0, so the late cancel recorded that real 0 and the assertion failed. A wall-clock `SIGSTOP` could not
hit the spawn-to-cancel window (it is milliseconds; repro-1.log, exit 0), so the pause was inserted
deterministically at the race point instead (a temporary edit, removed before the fix; builds build-1/build-2,
the committed test contains no sleep):

    old seam, 7 s pause after the pid file appears: repro-2.log, EXIT=1
      FAIL! aCancelledRenderReportsTheKilledProcessExitCode() 'exit_code != 0' returned FALSE
            (a render killed by the queue reported exit 0)
    release seam, same 7 s pause:                  repro-3.log, EXIT=0

The queued-cancel case never had a process, so it never had this race.

## Test matrix

| Path | Case |
| --- | --- |
| normal | `aRendersExitCodeStaysTheChildsOwn` - a render that writes its file reports `exit_code 0` and `done` |
| failure | same case, second half - a child that exits 3 leaves the job `failed` with `exit_code 3` |
| cancellation of a running render (the report) | `aCancelledRenderReportsTheKilledProcessExitCode` - child held on a release file, killed, `cancelled`, `exit_code != 0` |
| cancellation before the job starts | `aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode` - `cancelled`, `exit_code -1`, `started_ms 0` |
| exhaustion | `ControlRenderJobTest::staleTargetAndCapacityRefusalAreSafeAndVisible` (MaxJobs full, cancel-all, clear) - passes unchanged |
| reconfiguration | none: the job's export preset is snapshotted at `add()` and untouched by this change; no config key added |
| audio thread | none touched: `RenderQueue` runs on the control thread; the patch allocates, locks, waits and logs nothing, and no per-period render code was edited |
| platforms | the assertion is "not 0" for a killed child, never a signal number, so the Windows `TerminateProcess` value passes too; no Qt-6-only API; the release wait uses `QFileInfo`/`QThread` only, so the stand-in child compiles on every host |

Determinism: the test never sleeps, never reads a clock and never races. Its seam is the fake child's
environment (`ZENE_FAKE_RENDER_PID_PATH` = "the child is up", `ZENE_FAKE_RENDER_HOLD_PATH` = "stay alive until
this file exists", `ZENE_FAKE_RENDER_FAIL` = exit 3). The waits are `QTRY_VERIFY_WITH_TIMEOUT` on product
states only: the pid file exists, and `RenderQueue::isRunning()` is false again after `finish()` recorded the
status. The only sleep anywhere is the child's 5 ms poll of the release file, which is a leak guard and is not
a schedule the test depends on.

## Commands and exit codes

Run from the worktree, except ctest and the single-case runs, which ran from `build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-147.r2/logs` (round 1's were in `...new-p17-147.r1/logs`
and are cited where they are still the same run).

    cmake --build build --target RenderTaskLifecycleTest -j4 > .../logs/build-1.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-1.log; exit $ec
    Exit: 0 (old seam + the temporary 7 s pause)

    QT_QPA_PLATFORM=offscreen ./RenderTaskLifecycleTest aCancelledRenderReportsTheKilledProcessExitCode > .../logs/repro-2.log 2>&1; echo EXIT=$?
    Exit: 1 (reviewer's failure on the fixed code, reproduced)

    cmake --build build --target RenderTaskLifecycleTest -j4 > .../logs/build-2.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-2.log; exit $ec
    Exit: 0 (release seam + the same temporary 7 s pause)

    QT_QPA_PLATFORM=offscreen ./RenderTaskLifecycleTest aCancelledRenderReportsTheKilledProcessExitCode > .../logs/repro-3.log 2>&1; echo EXIT=$?
    Exit: 0 (the seam removes the dependence; the pause was then removed)

    cmake --build build --target RenderTaskLifecycleTest -j4 > .../logs/build-3.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-3.log; exit $ec
    Exit: 0

    ctest -R '^RenderTaskLifecycleTest$' --output-on-failure > .../logs/test-1.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-1.log; exit $ec
    Exit: 0

    git diff 005dcb2171 -- include/RenderQueue.h src/core/RenderQueue.cpp > .../logs/fix.patch; git apply -R .../logs/fix.patch
    Exit: diff_exit=0, apply_reverse_exit=0 (patch-1.log)

    cmake --build build --target zene RenderTaskLifecycleTest -j4 > .../logs/build-4.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-4.log; exit $ec
    Exit: 0

    ctest -R '^RenderTaskLifecycleTest$' --output-on-failure > .../logs/test-2.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-2.log; exit $ec
    Exit: 8 (inverse-patch RED: aCancelledRenderReportsTheKilledProcessExitCode and aQueuedRenderCancelledBeforeItStartsReportsNoProcessExitCode)

    git apply .../logs/fix.patch > .../logs/patch-2.log 2>&1; echo "apply_exit=$?"
    Exit: 0

    cmake --build build --target zene RenderTaskLifecycleTest ControlRenderJobTest BounceOutputsTest ProjectToolsTest RenderQueueFreezeRefusalTest RenderSourceGuardTest TaskCenterTest RenderMenuQueueTest -j4 > .../logs/build-5.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/build-5.log; exit $ec
    Exit: 0

    ctest -R '^(RenderTaskLifecycleTest|ControlRenderJobTest|BounceOutputsTest|ProjectToolsTest|RenderQueueFreezeRefusalTest|RenderSourceGuardTest|TaskCenterTest|RenderMenuQueueTest)$' --output-on-failure > .../logs/test-3.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/test-3.log; exit $ec
    Exit: 0 (8 of 8 passed)

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-147 > .../logs/gate-1.log 2>&1; ec=$?; echo EXIT=$ec >> .../logs/gate-1.log; exit $ec
    Exit: 0 (RESULT: PASS, every row PASS)

Round 1's first pair, kept because it is the same fix and the same assertions failing and passing:
test-5.log (r1) exit 8 before the fix existed, test-6.log (r1) exit 0 for the family, test-7.log (r1) exit 8
after reversing the product change, test-8.log (r1) exit 0 after restoring it.

## Registration and gate notes

No registration list changed: `tests/src/core/RenderTaskLifecycleTest.cpp` is already in
`tests/fork-sources.txt:2927`, and the product files are already registered. The file-length gate is the
reason the cases live there rather than in `ControlRenderJobTest.cpp` (round 1: gate-1.log r1, RESULT: FAIL,
"new file over 500 lines" once that file's counted code lines passed 500), and a new test target is not
available in this lane because the cmake guard refuses a configure (`bunny-guard: configuring is the parent's
job`, r1 configure-1.log exit 97). `ControlRenderJobTest.cpp` is unmodified.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it restored (exit codes).**
  With only `include/RenderQueue.h` and `src/core/RenderQueue.cpp` reverted (`git apply -R fix.patch`,
  patch-1.log exit 0) and rebuilt (build-4.log exit 0), `ctest -R '^RenderTaskLifecycleTest$'` exits 8, with
  both new cases failing and the other five passing (test-2.log). Reapplying the patch (patch-2.log exit 0),
  rebuilding (build-5.log) and rerunning exits 0 (test-3.log, 8 of 8 tests).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam).** The running-cancel
  case holds its child on `ZENE_FAKE_RENDER_HOLD_PATH`, a file it never writes, so the child cannot finish
  before the cancel regardless of how long the case takes - proven by inserting the reviewer's seven-second
  pause: the old seam failed (repro-2.log exit 1), the release seam passed (repro-3.log exit 0). The other
  values it injects are `ZENE_FAKE_RENDER_PID_PATH` (child is up) and `ZENE_FAKE_RENDER_FAIL` (exit 3); waits
  are on `render.queue_report` state and `RenderQueue::isRunning()`. No `qWait`, no clock, no test thread.
- **The fix is at the cause and complete.** `endJob()` has one caller (`finish()`,
  `src/core/RenderQueue.cpp:451`), reached from the render process's `finished`/`errorOccurred` handlers and
  from the conversion worker; all three were checked. Siblings: the bounce path already recorded the status
  (`src/core/RenderQueueBounce.cpp:177`), a queued cancel records the sentinel
  (`src/core/RenderQueue.cpp:540`), a failed conversion still records 1 through `conclude()`, and a render
  cancelled while reporting keeps the 0 its successful process reported. The value's only consumers are
  `render.queue_report`/`render.queue_list` (`src/core/ControlCommandsRenderQueue.cpp:78`).
- **No collateral damage.** Jobs are session state and never saved, so no project or preset changes shape; no
  limit, range or refusal was added or moved; the only new value is a constant that cannot reject a caller.
  The whole render/bounce/queue/freeze family passes (test-3.log, 8 of 8, exit 0). The `Testing/` directory
  the reviewer mentioned was not touched (it is not in `git status`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED and the execution above
  shows the defect before the change.
- No control command was added, no undo step was added or merged, and no audio-thread code was touched.

## Other findings

- The round-1 case `aRenderCancelledThroughAppTasksLeavesTheDestinationAndNoScratch` (pre-existing, not this
  finding's test) still uses `ZENE_FAKE_RENDER_DELAY_MS=5000`; its assertions are about the destination file
  and the bounce scratch directory, not the exit code, so it was left exactly as it is.
- A job still `queued` (not cancelled) reports `exit_code 0`, because `RenderJob::exitCode` starts at 0. That
  is outside this finding (nothing was stopped and nothing failed); changing it would alter the payload of
  every queued job, so it was left alone.
- A cancelled job's `finished_ms` is the moment `cancel()` ran, not the moment its killed process was reaped,
  so it can precede the recorded exit code by the kill latency. Pre-existing and out of scope.
