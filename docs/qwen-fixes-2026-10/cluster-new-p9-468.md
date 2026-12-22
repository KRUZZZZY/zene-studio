FIXED

## Verdict
REAL. Fixed in `src/core/TaskCenter.cpp`.

## Evidence
Before the fix, `TaskCenter::instance()` (`src/core/TaskCenter.cpp:54-66` at base `8e48d6bd35`) moved the
singleton to the application thread only inside the first-use lambda, and only when a `QCoreApplication`
already existed. A centre first made before any application existed kept its maker's thread affinity for
good; later `instance()` calls never reconsidered it, so `onMainThread()` queued its work to that worker.

Qt constraint (official docs, `qobject.html`, `QObject::moveToThread`, consulted this session): the function
is not thread-safe, the current thread must be the object's current affinity thread (a "push"), except that
an object with no thread affinity can be "pulled" to the current thread. A measured scratch program this
session confirmed both halves on this Qt: pulling a worker-affinity object from the main thread returned
false and left the affinity unchanged, while a null-affinity object pulled on the application thread took
that thread, and a meta-call queued while affinity was null was delivered after the pull (`logs/nullaff2.out`).

## Fix (`src/core/TaskCenter.cpp`, `include/TaskCenter.h`)
- `src/core/TaskCenter.cpp:124-135`: first use before any application detaches the centre
  (`moveToThread(nullptr)`), so it can be pulled later instead of being kept by a maker whose event loop
  may never run. First use with an application still moves to the application thread as before.
- `src/core/TaskCenter.cpp:96-114` (`moveToApplicationThread`, called from every `instance()`):
  corrects a wrong affinity on every call - synchronous push when called on the object's own thread,
  synchronous pull when called on the application thread for an affinity-less centre, otherwise a queued
  move onto a thread allowed to perform it (`queueMoveToApplicationThread`, lines 67-94: queued to the
  application object for a pull - which then posts `flushPending` - queued to the centre itself for a push).
  A synchronous move is never blocked by an already-queued correction (round 2: the queued flag used to
  stop an application-thread caller from pulling at once). One queued correction at a time (mutex + flag);
  the correct-affinity fast path returns before the mutex. A failed queue post clears the flag.
- Ordering (round 2, the reviewer's startup probe): posting each operation separately let a post-startup
  progress, queued straight to the application, overtake a pre-startup begin still waiting for its thread,
  and the progress was then lost (`entries=1 progress=-1.0`). `onMainThread` (`src/core/TaskCenter.cpp:156-182`)
  now puts every off-thread operation into one mutex-guarded FIFO (`m_pending`, `include/TaskCenter.h:168-175`)
  in call order and posts one `flushPending` to the application thread; `flushPending`
  (`src/core/TaskCenter.cpp:184-208`, a private slot) runs the queue oldest-first on the application thread.
  A call already on that thread flushes the queue before running its own work, so nothing overtakes older
  posted work, while work posted from a worker still is not applied until the application thread processes
  events (the existing `aWorkersReportReachesTheMainThread` contract). With no application yet, operations
  simply accumulate in the FIFO in order and are flushed once the application thread runs.

No new control command, no saved-data or project behaviour change. Every caller already reaches the centre
through `instance()` (`begin`/`progress`/`finish`/`forget` all funnel through `onMainThread`);
`tasks()`/`cancel()`/`clearFinished()` keep their documented main-thread contract. TaskCenter is never
called from the audio thread (include/TaskCenter.h:102-105); locks are taken only when posting/collecting
task operations off the main thread or on the wrong-affinity slow path, never per audio period. Local TSan
does not run on this box (per the brief); the race argument is by inspection: `m_pending`/`m_flushQueued`/
`m_flushing` are only touched under `m_pendingMutex`, flush batches execute outside that lock and only run
internal list operations, and `instance()` takes the affinity mutex only in `moveToApplicationThread`,
never nested inside the pending lock.

## Regression tests
Five tests in `tests/src/core/TaskCenterAffinityTest.h` (split companion, included by
`tests/src/core/TaskCenterTest.cpp`, following the `ExportWavDitherInterleavedTest.h` precedent so the
original file stays under the 500-code-line ratchet), registered in `tests/fork-sources.txt` and
`tests/all-sources.txt`. The load-bearing one is real pre-application construction, not a simulation:
- `aTaskBegunBeforeStartupKeepsItsProgressAfterStartup` spawns this same binary with a
  `preapp-taskcenter` argument handled in `main()` before any `QCoreApplication` is created
  (`tests/src/core/TaskCenterTest.cpp:569-572`). The child makes the singleton and begins a task on a
  worker thread (joined), then creates the application, reports progress 0.5 from a second worker and
  finishes from a third; it must print `entries=1 progress=0.500000 affinity_ok=1 progress_delivered=1
  finished=1` and exit 0. Synchronisation is thread joins, the parent's `QProcess::waitForFinished`
  (child-exit synchronisation, not a sleep), and the child's bounded `processEvents()` loop. On the
  round-1 code this exact probe printed `progress=-1.000000 ... progress_delivered=0`.
- `instanceWithoutAffinityIsPulledToTheApplicationThread` - affinity-less centre pulled by an `instance()`
  call on the application thread.
- `instanceCalledOnItsWorkerThreadMovesItToTheApplicationThread` - `instance()` on the object's own
  worker thread pushes it to the application thread (semaphore synchronisation, no sleeps).
- `instanceCalledFromTheApplicationThreadMovesAWorkerAffinityBack` - `instance()` on the application
  thread queues the push onto the worker; a sentinel queued behind it in the worker's queue proves the
  move ran first (FIFO), no wall-clock polling.
- `aReportReachesTheApplicationThreadWhenTheAffinityThreadNeverRuns` - affinity thread never started;
  a worker's progress report still lands on the application thread's list (bounded `processEvents()`
  loop, the existing QTRY-style pattern simplified to a fixed iteration count).

## Commands (all output in the log folder; exits copied from the logs)
- RED build: `cmake --build build --target TaskCenterTest -j4 > logs/build-1.log 2>&1` EXIT=0
- RED run: `./TaskCenterTest <4 new tests> > logs/test-red-1.log 2>&1` EXIT=4 (4 failed: null affinity kept,
  worker affinity kept from both callers, report not delivered)
- GREEN build: `cmake --build build --target TaskCenterTest zene -j4 > logs/build-2.log 2>&1` EXIT=0
- GREEN run: `./TaskCenterTest <4 new tests> > logs/test-green-1.log 2>&1` EXIT=0 (6 passed)
- Family: `ctest -R TaskCenterTest --output-on-failure > logs/test-1.log 2>&1` EXIT=0
- Related (after building the two sibling binaries; an earlier run EXIT=8 was only "executable not found"):
  `ctest -R 'TaskCenterTest|TaskIndicatorTest|RenderTaskLifecycleTest' --output-on-failure > logs/test-related2.log 2>&1` EXIT=0 (3/3 passed)
- 4b proof, final form: `git diff -- src/core/TaskCenter.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0;
  rebuild EXIT=0 (`logs/build-5.log`); `./TaskCenterTest <4 new tests> > logs/test-4b-final-red.log 2>&1` EXIT=4
  (4 failed); `git apply logs/fix.patch` EXIT=0; rebuild `zene` EXIT=0 (`logs/build-6.log`);
  `./TaskCenterTest <4 new tests> > logs/test-4b-final-green.log 2>&1` EXIT=0 (6 passed)
- Round 2 (logs are the `new-p9-468.r2` folder): RED build EXIT=0 (`build-2.log`, after fixing a
  capture-of-static compile error in the probe, `build-1.log` EXIT=2); RED run of the new probe test on
  the round-1 code `./TaskCenterTest aTaskBegunBeforeStartupKeepsItsProgressAfterStartup` EXIT=1 with
  `PREAPP entries=1 progress=-1.000000 affinity_ok=1 progress_delivered=0 finished=1` (`test-red-1.log`).
  GREEN filtered run of all five affinity tests EXIT=0 (`test-green-3.log`); family
  `ctest -R 'TaskCenterTest|TaskIndicatorTest|RenderTaskLifecycleTest'` EXIT=0 (`test-2.log`, `test-3.log`).
  Reviewer's mutant: with the pre-application detachment (`moveToThread(nullptr)`) removed,
  `ctest -R '^TaskCenterTest$'` EXIT=8, probe `affinity_ok=0` (`test-mutant.log`); detachment restored.
  4b: `git diff -- src/core/TaskCenter.cpp include/TaskCenter.h > logs/fix.patch && git apply -R
  logs/fix.patch` EXIT=0, rebuild EXIT=0 (`build-4b-red.log`), probe test EXIT=1
  (`progress=-1.000000 progress_delivered=0`, `test-4b-red.log`); `git apply logs/fix.patch` EXIT=0,
  rebuild EXIT=0 (`build-4b-green.log`), probe test EXIT=0 (`test-4b-green.log`).
- Gates: first `feature_check.py` EXIT=1 (file-length FAIL on the inline tests, 600 code lines) - fixed by
  the companion split; second run EXIT=1 (registration, because the new header was not yet staged for the
  `git ls-files` recipe); after `git add` of the five changed files, third run EXIT=0, all PASS
  (`logs/feature-check3.log`); after registering this report in `tests/fork-sources.txt` and staging it,
  a fourth run EXIT=0, all PASS again (`logs/feature-check4.log`). Round 2: first
  `feature_check.py` EXIT=1 (complexity: probe CCN 13 - split into helpers, retested green in
  `test-5.log` EXIT=0); second run EXIT=0, all PASS (`logs/feature-check2.log` in the r2 log folder).

## Round 3 (logs: the `new-p9-468.r3` folder)
Remaining gap found by the diagnostic checkpoint: a begin made on a worker before the application existed sat
in `m_pending` with no flush posted (no application, so none could be); when the application then started and
only the application thread called `instance()`, the pull moved the centre but nothing woke the queue, so the
task was never listed (`PREAPP2 entries=0 running=0`) until some later worker report happened to post a flush.
- Fix, `src/core/TaskCenter.cpp:108-113` (`moveToApplicationThread`): after the synchronous `moveToThread`
  to the application thread, post a queued `flushPending` on the centre, so work queued before the move is
  delivered in order from the application's own loop. An empty queue makes it a no-op. The ordered
  `m_pending` FIFO and the pre-startup detach (`TaskCenter.cpp:133-135`) are unchanged.
- New test `aTaskBegunBeforeStartupIsDeliveredWithoutAnotherReport` plus second child-process probe mode
  `preapp-taskcenter-begin` (`tests/src/core/TaskCenterAffinityTest.h` `preApplicationBeginOnlyProbe`,
  dispatched from `main()` in `tests/src/core/TaskCenterTest.cpp`): a worker begins before any
  `QCoreApplication` exists, the application starts, only the application thread calls `instance()`, events
  are pumped (bounded), and the probe asserts `entries==1`, state Running and affinity == application thread.
  The existing `preapp-taskcenter` mode (begin before startup, progress and finish after) is kept.
- RED (product change reversed: `git diff -- src/core/TaskCenter.cpp > logs/fix.patch && git apply -R`,
  EXIT=0; rebuild `build-2-red.log` EXIT=0; `ctest -R '^TaskCenterTest$'` `test-2-red.log` EXIT=8, 22 passed,
  1 failed): `FAIL! aTaskBegunBeforeStartupIsDeliveredWithoutAnotherReport ... PREAPP2 entries=0 running=0
  affinity_ok=1`.
- GREEN (`git apply logs/fix.patch` EXIT=0; rebuild `build-3-green.log` EXIT=0; `test-3-green.log` EXIT=0).
  An earlier green run with the fix, before the reversal: `build-1.log` EXIT=0, `test-1.log` EXIT=0.
- Reviewer's second point (test must catch the missing pre-application detachment): with
  `made->moveToThread(nullptr)` removed, rebuild `build-4-mutant.log` EXIT=0, `ctest -R '^TaskCenterTest$'`
  `test-4-mutant.log` EXIT=8 (21 passed, 2 failed): both
  `aTaskBegunBeforeStartupKeepsItsProgressAfterStartup` (`PREAPP ... affinity_ok=0`) and the new test
  (`PREAPP2 entries=1 running=1 affinity_ok=0`) fail. The line was then restored (`git diff` shows only the
  three added lines above).
- Final tree: rebuild `build-5.log` EXIT=0; `ctest -R 'TaskCenterTest|TaskIndicatorTest|RenderTaskLifecycleTest'`
  `test-5.log` EXIT=0 (3/3 passed); `feature_check.py` `feature-check-1.log` EXIT=0, RESULT: PASS (all rows PASS).
- Race reasoning (local TSan does not run here): the added call only posts a queued event to the centre after
  the move completed on the thread that performed it; `flushPending` takes `m_pendingMutex` itself and is
  idempotent on an empty queue, and a flush already posted by `onMainThread` or the nullptr-affinity lambda
  simply finds nothing left to do.
- Delegation: Haiku ran the builds, ctest runs, the 4b reversal sequence, the detach-removal run and the
  gates; I wrote the fix, the probe and the report and read each log.

## Self-check
- ALREADY-FIXED/FALSE-POSITIVE evidence item: not applicable - the verdict is FIXED (first line above),
  backed by the red/green proof below, not by a no-change claim.
- Verdict backed by evidence: base code at `src/core/TaskCenter.cpp:54-66` only moved on first use; the
  four new tests fail on that code (EXIT=4) and pass with the fix (EXIT=0), by the 4b reverse/apply proof above.
- Regression test deterministic: the probe test's synchronisation is thread joins, child-exit waiting
  (`QProcess::waitForFinished`) and a bounded `processEvents()` loop in the child; the other tests use
  semaphore/FIFO sentinels. No sleeps, no QSKIP/xfail, no wall-clock assertion (the 30 s wait bound is a
  child-exit timeout, reached only on a hung child). It fails with the detachment removed (EXIT=8) and
  with the round-2 product change reversed (EXIT=1), and passes restored (EXIT=0) - see Commands.
- Cause and siblings: `begin`/`progress`/`finish`/`forget` all go through `onMainThread`, now the single
  FIFO at `src/core/TaskCenter.cpp:156-208`, so a pre-startup begin, a post-startup progress and a finish
  keep their order; the affinity correction is in `instance()`, covering every fresh caller.
- Collateral: normal correct-affinity worker reports are still not applied until the application thread
  processes events (existing `aWorkersReportReachesTheMainThread` passes unchanged); main-thread calls
  still take effect immediately; no file format, undo, transport or control-surface change; no control
  command added. Old projects load exactly as before (no serialised state in TaskCenter).
- Realtime: TaskCenter is documented never to be called from the audio thread; the pending mutex is only
  taken when posting or flushing task operations, never per audio period.
- Registration/gates: companion header added to `tests/fork-sources.txt` and `tests/all-sources.txt`;
  this report registered in `tests/fork-sources.txt`; `feature_check.py` round-1 final run EXIT=0 all PASS.
- Ordering note (round 2, replaces the round-1 limitation paragraph, whose "retained by Qt" claim the
  reviewer disproved): operations are no longer queued to the centre object at all, so there is no
  cross-queue overtaking left to reason about - pre-application operations sit in `m_pending` in call
  order and are flushed, in that order, once the application thread runs `flushPending`.

## Other findings
None.
