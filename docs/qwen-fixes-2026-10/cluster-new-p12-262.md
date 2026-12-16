FIXED

# Cluster new-p12-262 — requeueing an active job permitted concurrent processing

The finding was correct about the code, and the fix is at the cause it names,
`ThreadableJob::queue()`. A job a worker is inside can no longer be moved back to `Queued`, so
no second claim can run its `doProcessing()` while the first run is still in flight. Two
regressions in `RenderJobQueueTest` fail on the product code with the fix reversed (EXIT=8,
`Actual (job.runs()): 2 / Expected (1): 1`) and pass with it (EXIT=0).

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-262`,
branch `bugs/qwen-new-p12-262`. In the commands below `$LOGS` is
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-262.r1/logs`, and every log named is in it.

## The defect

`queue()` was an unconditional store, while `process()` claims a job with a compare-exchange
from `Queued`:

| File:line | Evidence (state before the fix) |
|---|---|
| `include/ThreadableJob.h:64-67` | `queue()` wrote `m_state = ProcessingState::Queued;` whatever the state was, `InProgress` included |
| `include/ThreadableJob.h:74-82` | `process()` claims with `compare_exchange_strong(expected = Queued, InProgress)` and then runs `doProcessing()` |
| `src/core/AudioEngineWorkerThread.cpp:279-298` | `JobQueue::addJob()` calls `_job->queue()` at `:284` for every job it enqueues, so `queue()` is the only way a job becomes claimable |
| `src/core/Mixer.cpp:477-498`, `:547-555` | `MixerChannel::processed()` calls `incrementDeps()` **from inside a sender's `doProcessing()`**, and `incrementDeps()` calls `AudioEngineWorkerThread::addJob(this)` at `:553` |
| `src/core/AudioEngineWorkerThread.cpp:144-152` | the fallback's own comment: "A job queued FROM a job - MixerChannel::processed() queues the receivers ... from inside the sender's doProcessing()" |

A requeue that arrived while a worker was inside a job's `doProcessing()` therefore forced the
state back to `Queued`; the next `process()` - a second worker's claim, or a second claim from
any thread - won the compare-exchange and entered `doProcessing()` again, overlapping the run
that was still in flight. The same window also loses work in the other direction: the running
worker's closing `m_state = ProcessingState::Done` (`:80` before the fix) could overwrite a
`Queued` written during the run.

Reachability today: the mixer keeps each channel to one enqueue per period with its own
`m_queued` flag (`include/Mixer.h:200`; set at `src/core/Mixer.cpp:550` and `:2596`, cleared at
`:2658` after the period's join), and every queue stage joins before the next one queues
(`AudioEngineWorkerThread::startAndWaitForJobs()`, `src/core/AudioEngineWorkerThread.cpp:405-440`,
`globalJobQueue.wait()` at `:436`; called from `src/core/AudioEngine.cpp:596`, `:1117-1118`,
`:1156-1157`). The invariant therefore lived in the mixer, not in the primitive that defines the
state machine - and `ThreadableJob` is the shared base of `MixerChannel` (`include/Mixer.h:78`)
and `PlayHandle` (`include/PlayHandle.h:52`), offered to every caller through the public
`AudioEngineWorkerThread::addJob()`. The fix moves the invariant to the primitive, which is the
only place it holds for all of them.

## The fix

`include/ThreadableJob.h:64-82` — `queue()` moves a job to `Queued` only from a state no worker
owns:

```cpp
inline void queue()
{
	auto expected = m_state.load();
	while (expected != ProcessingState::InProgress)
	{
		if (m_state.compare_exchange_weak(expected, ProcessingState::Queued))
		{
			return;
		}
	}
}
```

* A requeue that arrives while the job is `InProgress` is dropped: the work it asks for is
  already running for this period. The slot `addJob()` took is still consumed and counted
  (`++m_itemsDone` in `JobQueue::run()`, `src/core/AudioEngineWorkerThread.cpp:302-323`), so a
  period's bookkeeping cannot stall; the duplicate claim is simply a no-op.
* A queue that arrives just after the run ends is honoured: the failed compare-exchange re-reads
  the state and queues the now-`Done` job.
* Unchanged: `reset()` (`:59-62`) and `done()` (`:84-87`) are written only by the period owner
  between joins - `Mixer::masterMix` calls `processed()`/`done()` on muted channels before any
  job of that period is queued (`src/core/Mixer.cpp:2592-2593`) and `reset()` after the wait
  loop that joins every worker (`:2600-2616`, `:2657-2659`) - which is why neither needs the
  same guard and neither changes here.

## Regression tests

Both are in `tests/src/core/RenderJobQueueTest.cpp`, the job-queue contract file that already
holds the `ThreadableJob` regressions.

| Test | Lines | What it drives |
|---|---|---|
| `RenderJobQueueTest::requeueingAnActiveJobDoesNotRunItTwice` | `:437-454` | `NestedRequeueJob` (`:164-201`) requeues itself with `queue()` from inside its own `doProcessing()`, then makes the claim a second worker would make (`process()`), on one thread |
| `RenderJobQueueTest::aRequeuedActiveJobIsNotClaimedByASecondThread` | `:458-468` | `CrossThreadRequeueJob` (`:203-249`): a worker thread is held inside `doProcessing()` by a mutex/condition-variable handshake while the case calls `queue()` and `process()` on a second thread |

Assertions: `runs() == 1`, `overlappingEntries() == 0`, `state() == Done`. The first case then
requeues the finished job once more and requires `runs() == 2`, which proves the guard does not
swallow the ordinary per-period requeue.

## Commands and exit codes

Red, before the product change (the test file alone was added):

| Exact command | Result |
|---|---|
| `cmake --build build --target RenderJobQueueTest -j4 > $LOGS/build-1.log 2>&1` | EXIT=0 |
| from `build/tests`: `ctest -R '^RenderJobQueueTest$' --output-on-failure > $LOGS/test-1-red.log 2>&1` | EXIT=8 - `requeueingAnActiveJobDoesNotRunItTwice` and `aRequeuedActiveJobIsNotClaimedByASecondThread` both `Actual (job.runs()): 2 / Expected (1): 1` at `RenderJobQueueTest.cpp(443)` and `(464)`; the other 16 cases passed |

Green, with the fix:

| Exact command | Result |
|---|---|
| `cmake --build build --target zene RenderJobQueueTest MixerConcurrencyTest AudioWorkerWakeTest RoutingGraphScheduleTest AudioBusPlayHandleQueueTest -j4 > $LOGS/build-2.log 2>&1` | EXIT=0 |
| from `build/tests`: `ctest -R '^RenderJobQueueTest$' --output-on-failure > $LOGS/test-2-green.log 2>&1` | EXIT=0 (1 of 1 passed) |
| from `build/tests`: `ctest -R '^(MixerConcurrencyTest\|AudioWorkerWakeTest\|RoutingGraphScheduleTest\|AudioBusPlayHandleQueueTest)$' --output-on-failure > $LOGS/test-3-family.log 2>&1` | EXIT=0 (4 of 4 passed) |
| `cmake --build build --target PdcMixerTest RoutingGraphLiveTest MixerAbRegressionTest AudioEngineNullRenderTest AudioEngineTeardownTest MixerRoutingBackwardCompatTest -j4 > $LOGS/build-3-family.log 2>&1` | EXIT=0 |
| from `build/tests`: `ctest -R '^(PdcMixerTest\|RoutingGraphLiveTest\|MixerAbRegressionTest\|AudioEngineNullRenderTest\|AudioEngineTeardownTest\|MixerRoutingBackwardCompatTest)$' --output-on-failure > $LOGS/test-4-mixer-family.log 2>&1` | EXIT=0 (6 of 6 passed) |

Proof that the test catches the bug (product change reversed, rebuilt, restored, rebuilt):

| Exact command | Result |
|---|---|
| `git diff -- include/ThreadableJob.h > $LOGS/fix.patch` | EXIT=0 (30-line patch, the header only) |
| `git apply -R $LOGS/fix.patch` | EXIT=0 |
| `cmake --build build --target zene RenderJobQueueTest -j4 > $LOGS/build-4-reversed.log 2>&1` | EXIT=0 |
| from `build/tests`: `ctest -R '^RenderJobQueueTest$' --output-on-failure > $LOGS/test-5-reversed-red.log 2>&1` | EXIT=8 - the same two assertions, `job.runs(): 2` |
| `git apply $LOGS/fix.patch` | EXIT=0 |
| `cmake --build build --target zene RenderJobQueueTest -j4 > $LOGS/build-5-restored.log 2>&1` | EXIT=0 |
| from `build/tests`: `ctest -R '^RenderJobQueueTest$' --output-on-failure > $LOGS/test-6-green-restored.log 2>&1` | EXIT=0 (1 of 1 passed) |

## Gates

| Exact command | Result |
|---|---|
| `FEATURE_CHECK_LOG_DIR=$LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-262 > $LOGS/gates-1.log 2>&1` | EXIT=0 - `RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files") all PASS |
| `bash tests/complexity-gate.sh --check > $LOGS/gate-complexity-pre.log 2>&1` | EXIT=0 |
| `bash tests/file-length-gate.sh --check > $LOGS/gate-filelength-pre.log 2>&1` | EXIT=0 |

## Realtime, undo, collateral

* Realtime: the only product change is `queue()`, called from `JobQueue::addJob()` on the audio
  thread. It stays a lock-free atomic load plus compare-exchange on a `std::atomic` whose type is
  an `int` enum: no allocation, no lock, no wait, no I/O and no log, and the loop is bounded by
  the states a job can hold. Nothing was added to any `doProcessing()`, and the new test code is
  not on the audio path.
* Undo and commands: no command, undo step or control-command surface changed;
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.
* Collateral: no save, load, project or wire format is involved; the change is in-memory and
  per-period. The new restriction cannot reject a legitimate caller: every in-tree `addJob()`
  caller passes a job that is `Unstarted` or `Done` (the mixer's `m_queued` plus the per-stage
  join cited above), and the ten job-queue/mixer/engine tests above pass unchanged, including
  the four mixer and routing suites that drive the dependency-driven channel queue.
* Registration: `include/ThreadableJob.h` is inherited code; its ledger entry is extended in
  `tests/upstream-modifications.txt:2383` with this change and both regressions. The test file is
  already registered in `tests/all-sources.txt:3296`, and changed files under `tests/**` need no
  ledger entry.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Yes, seen in this session: `git apply -R $LOGS/fix.patch` EXIT=0, rebuild `build-4-reversed.log`
  EXIT=0, `test-5-reversed-red.log` EXIT=8 with `requeueingAnActiveJobDoesNotRunItTwice` and
  `aRequeuedActiveJobIsNotClaimedByASecondThread` reporting `Actual (job.runs()): 2 /
  Expected (1): 1`; `git apply $LOGS/fix.patch` EXIT=0, rebuild `build-5-restored.log` EXIT=0,
  `test-6-green-restored.log` EXIT=0. The red run reached the assertions about the reported
  behaviour, it did not fail to build.
* **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses).** Yes. `requeueingAnActiveJobDoesNotRunItTwice` is single-threaded and drives
  the exact sequence `queue(); process()` from inside `doProcessing()`. The two-thread case uses
  an explicit handshake (`m_mutex` + `m_entered` condition variable: the worker publishes that it
  is inside `doProcessing()` and waits for the case's second claim to finish) and atomic counters
  for the observations; no `sleep_for`, no timeout, no measured duration. The overlap is detected
  as a second `doProcessing()` entry while the first has not returned (`m_inside.exchange(true)`),
  not by sampling time.
* **The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** Yes. `queue()` has exactly one production caller,
  `JobQueue::addJob()` (`src/core/AudioEngineWorkerThread.cpp:284`); a job it cannot queue is
  still counted by the queue and its duplicate claim no-ops, so the join still completes. The
  siblings in the same state machine, `reset()` and `done()`, keep their unconditional stores and
  their only callers run between joins (`src/core/Mixer.cpp:2592-2593`, `:2657`), documented
  above. No subclass overrides `queue()` (`MixerChannel` overrides only `doProcessing()` and
  `requiresProcessing()`, `include/Mixer.h:277`, `:346`; `PlayHandle` the same,
  `include/PlayHandle.h:113-118`), and no other code writes the state (the only
  `ProcessingState::Queued` writer in the tree is this header).
* **No collateral damage: old projects and saved data still load as before, and any limit or
  check you added does not hit other callers that legitimately exceed it.** Yes. The change
  touches no serialisation, no model and no file format, so old projects load and render as
  before. The added restriction is a state guard, not a limit on work: it refuses only a queue
  for a job a worker is currently inside, which no legitimate caller asks for today, and the six
  mixer/engine tests plus the four queue tests pass with it (EXIT=0 above).
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it.** Not applicable: the verdict is FIXED, and the pre-fix code cited in
  "The defect" is the defect.

## Other findings

* `done()` (`include/ThreadableJob.h:84-87`) and `reset()` (`:59-62`) are still unconditional
  stores. Their callers run between joins (`src/core/Mixer.cpp:2592-2593`, `:2657`), so they are
  not defects today, but a future caller that completes or resets a job while a worker is inside
  it would reopen the same window from the other side. Guarding both by `state()` is the narrow
  follow-up if such a caller ever appears; it is not changed here because nothing needs it.
* Local TSan does not run on this box, so the concurrency claim rests on the state machine and
  the two deterministic regressions (one single-threaded, one two-thread handshake), not on a
  race detector.
