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

## Fix (`src/core/TaskCenter.cpp`)
- `src/core/TaskCenter.cpp:120-132`: first use before any application now detaches the centre
  (`moveToThread(nullptr)`), so it can be pulled later instead of being kept by a maker whose event loop
  may never run. First use with an application still moves to the application thread as before.
- `src/core/TaskCenter.cpp:94-111` (`moveToApplicationThread`, called from every `instance()` at line 132):
  corrects a wrong affinity on every call - synchronous push when called on the object's own thread,
  synchronous pull when called on the application thread for an affinity-less centre, otherwise a queued
  move onto a thread allowed to perform it (`queueMoveToApplicationThread`, lines 67-92: queued to the
  application object for a pull, queued to the centre itself for a push). One queued correction at a time
  (mutex + flag, lines 52-62); the correct-affinity fast path returns before the mutex. A failed queue post
  clears the flag so a later call retries.
- `src/core/TaskCenter.cpp:152-169` (`onMainThread`): when an application exists and the centre's affinity
  is not (yet) the application thread, work is queued to the application object instead of to the centre,
  so a report reaches the main-thread list even while the affinity thread has no running event loop.
  The no-application path is unchanged.

No header change, no new control command, no saved-data or project behaviour change. Every caller already
reaches the centre through `instance()` (`begin`/`progress`/`finish`/`forget` all funnel through
`onMainThread`); `tasks()`/`cancel()`/`clearFinished()` keep their documented main-thread contract.
TaskCenter is never called from the audio thread (include/TaskCenter.h:102-105); the new mutex is only
taken on the already-wrong-affinity slow path of `instance()`, and nothing allocates or locks per audio period.

## Regression tests
Four tests in `tests/src/core/TaskCenterAffinityTest.h` (split companion, included by
`tests/src/core/TaskCenterTest.cpp`, following the `ExportWavDitherInterleavedTest.h` precedent so the
original file stays under the 500-code-line ratchet: 488 code lines after the split), registered in
`tests/fork-sources.txt` and `tests/all-sources.txt`:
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
- Gates: first `feature_check.py` EXIT=1 (file-length FAIL on the inline tests, 600 code lines) - fixed by
  the companion split; second run EXIT=1 (registration, because the new header was not yet staged for the
  `git ls-files` recipe); after `git add` of the five changed files, third run EXIT=0, all PASS
  (`logs/feature-check3.log`); after registering this report in `tests/fork-sources.txt` and staging it,
  a fourth run EXIT=0, all PASS again (`logs/feature-check4.log`).

## Self-check
- ALREADY-FIXED/FALSE-POSITIVE evidence item: not applicable - the verdict is FIXED (first line above),
  backed by the red/green proof below, not by a no-change claim.
- Verdict backed by evidence: base code at `src/core/TaskCenter.cpp:54-66` only moved on first use; the
  four new tests fail on that code (EXIT=4) and pass with the fix (EXIT=0), by the 4b reverse/apply proof above.
- Regression test deterministic: semaphore/FIFO synchronisation and a bounded event-processing loop; no
  sleeps, no QSKIP/xfail, no wall-clock assertion. Test functions are small (direct corrections each).
- Cause and siblings: `begin`/`progress`/`finish`/`forget` all go through `onMainThread`, fixed at
  `src/core/TaskCenter.cpp:152-169`; the affinity correction itself is in `instance()` (line 132 call),
  covering every caller that obtains the singleton freshly.
- Collateral: normal correct-affinity path unchanged (same direct/queued behaviour, fast path returns
  before any lock); no file format, undo, transport or control-surface change; no control command added.
- Realtime: TaskCenter is documented never to be called from the audio thread; no new allocation/lock on
  the audio path.
- Registration/gates: companion header added to `tests/fork-sources.txt` and `tests/all-sources.txt`;
  `feature_check.py` final run EXIT=0 with every gate PASS (`logs/feature-check3.log`).
- Known limitation, stated honestly: a centre first made before an application exists and then used from
  several threads before any application appears keeps the pre-existing behaviour (work queued to the
  centre is retained by Qt while it has no affinity and delivered once the application thread pulls it,
  measured this session); the contract in `include/TaskCenter.h:102-105` already assumes an application
  thread ("posted to it"), and production `main()` creates the application before any worker exists.

## Other findings
None.
