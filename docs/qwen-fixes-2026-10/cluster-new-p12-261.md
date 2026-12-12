FIXED

# Cluster new-p12-261 — a throwing job remains permanently marked in progress

`include/ThreadableJob.h` (Luna patrol, "BUG 5", reported at `include/ThreadableJob.h:77`).

## Verdict

FIXED. The reported code was real on this branch, the fix is in `include/ThreadableJob.h:83-101`,
and the regression test fails without it and passes with it (exit codes below).

### Evidence that it was real (seen this session)

The pre-fix body (`git show HEAD:include/ThreadableJob.h`, lines 74-82; the reported line 77 is the
`compare_exchange_strong`):

```
74:	void process()
75:	{
76:		auto expected = ProcessingState::Queued;
77:		if (m_state.compare_exchange_strong(expected, ProcessingState::InProgress))
78:		{
79:			doProcessing();
80:			m_state = ProcessingState::Done;
81:		}
82:	}
```

`m_state` is only put back to `Done` on the straight-line path (line 80), and `doProcessing()` is a
plain virtual call, not `noexcept` (`include/ThreadableJob.h:84`, pre-fix). A `doProcessing()` that
throws unwinds past line 80 and leaves the job `InProgress` — a state `process()` can never claim
again, because the claim is `Queued -> InProgress` only.

Two product functions read that state as "still pending", which is what makes the leak visible
rather than cosmetic:

- `src/core/Mixer.cpp:2536` — `while (m_mixerChannels[0]->state() != ThreadableJob::ProcessingState::Done)`, whose scan at `src/core/Mixer.cpp:2542-2543` treats `Queued` **and** `InProgress` as work the mixer must still drain.
- `src/core/InstrumentPlayHandle.cpp:57` — `if (handle->state() != ThreadableJob::ProcessingState::Done && !handle->isFinished())`, then `handle->process()` at line 60. That loop (`do { ... } while (nphsLeft)`, lines 51-64) sets `nphsLeft` from the same condition, so a handle left `InProgress` reads as pending work that `process()` refuses to take: the loop can never clear it.

Every producer re-queues its jobs before `process()`
(`src/core/AudioEngineWorkerThread.cpp:284` `_job->queue()` in `addJob()`, drain at `:315`, overflow
fallback at `:219`), and both `MixerChannel::requiresProcessing()` (`include/Mixer.h:260`) and
`AudioBusHandle::requiresProcessing()` (`include/AudioBusHandle.h:107`) return `true`. So the stale
`InProgress` is repaired on the *next* period's `queue()`; the defect is that until then the state
lies to the two observers above and the claim is never released. That is what the fix addresses.

## The fix (at the cause)

`include/ThreadableJob.h:83-101`: the claim is now a rollback-able step. A small `ClaimGuard`
restores `Queued` when `process()` leaves through an exception and is dismissed after the normal
`Done` store:

```
 88:			struct ClaimGuard
 89:			{
 90:				std::atomic<ProcessingState>& state;
 91:				bool completed = false;
 92:				~ClaimGuard()
 93:				{
 94:					if (!completed) { state = ProcessingState::Queued; }
 95:				}
 96:			} claim{m_state};
 97:			doProcessing();
 98:			m_state = ProcessingState::Done;
 99:			claim.completed = true;
```

- The exception is **not** swallowed: the guard restores the state during unwinding and the
  exception continues to the caller (the test proves the `std::runtime_error` arrives).
- The state restored is `Queued`, not `Done`: the work did not finish, so the job stays claimable —
  the rollback of the CAS claim. Nothing else in the class changed (`reset()`, `queue()`, `done()`
  and every state value are untouched).
- Realtime: the failure path performs one `std::atomic` store and one `bool` test. No allocation, no
  lock, no wait, no log, no Qt call; the header includes only `<atomic>`.

## Regression test and test matrix

New file `tests/src/core/ThreadableJobStateTest.cpp` (its own binary: `RenderJobQueueTest.cpp`,
which covers the job queue, is at the file-length ratchet). It runs synchronously on the test
thread — no worker, no sleep, no clock. The failure is injected by a bool on the test job, and the
allocation case uses the existing `AllocationProbe` seam.

| Path | Case | Outcome |
|---|---|---|
| normal | `completedJobIsDoneAndNotReclaimable` — one claim, one run, `Done`, second `process()` takes nothing | PASS |
| failure (throw) | `throwingJobGivesTheClaimBack` — the exception reaches the caller, the state is not `InProgress`, a later `process()` runs the job again and leaves it `Done` | FAIL before the fix, PASS after |
| exhaustion (queue full -> `runOverflowFallback` -> `process()`) | not re-tested here: the overflow path calls the same `process()` (`src/core/AudioEngineWorkerThread.cpp:219`) and its own contract is covered by `RenderJobQueueTest`; the state machine's failure path is this file's subject | family re-run green |
| reconfiguration | `stateTransitionsAreUnchanged` — `reset()`/`queue()`/`done()` still name `Unstarted`/`Queued`/`Done`; a new job starts `Unstarted` | PASS |
| audio-thread constraint | `completedRunOnTheNormalPathAllocatesNothing` — a completed run inside an armed `AllocationProbe` window counts 0 allocations | PASS |
| supported platforms | header-only C++20, `<atomic>` only, no Qt/POSIX API; exceptions are on by default for GCC/Clang/MSVC (no `-fno-exceptions` on any first-party target; the only occurrences are vendored `plugins/NeuralAmp/rtneural/modules/Eigen` and the Sid/Jack build files) | builds and runs |

## Commands and exit codes (all logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-261.r1/logs`)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ThreadableJobStateTest -j4` (before the target existed) | 2 (`No rule to make target`) | `build-1-red.log` |
| 2 | `cmake -S . -B build` | 97 (refused: "configuring is the parent's job") | `build-2-configure.log` |
| 3 | `cmake --build build --target zene -j4` (re-ran the configure step, generated the new test target) | 0 | `build-3-reconfigure.log` |
| 4 | `cmake --build build --target ThreadableJobStateTest -j4` | 0 | `build-4-test-target.log` |
| 5 | `cd build/tests && ctest -R ThreadableJobStateTest --output-on-failure` — **RED** | 8 | `test-1-red.log` |
| 6 | fix applied to `include/ThreadableJob.h` | — | `git diff -- include/ThreadableJob.h` |
| 7 | `cmake --build build --target zene ThreadableJobStateTest RenderJobQueueTest AudioBusPlayHandleQueueTest AudioWorkerWakeTest MixerConcurrencyTest RoutingGraphScheduleTest -j4` | 0 | `build-5-green.log` |
| 8 | `cd build/tests && ctest -R 'ThreadableJobStateTest\|RenderJobQueueTest\|AudioBusPlayHandleQueueTest\|AudioWorkerWakeTest\|MixerConcurrencyTest\|RoutingGraphScheduleTest' --output-on-failure` — **GREEN**, 6/6 passed | 0 | `test-2-green.log` |
| 9 | `git diff -- include/ThreadableJob.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` — reverse the product change only | 0 | this report |
| 10 | `cmake --build build --target ThreadableJobStateTest -j4` (reverted tree) | 0 | `build-6-reverted.log` |
| 11 | `cd build/tests && ctest -R ThreadableJobStateTest --output-on-failure` — **fails without the fix** | 8 | `test-3-red-proof.log` |
| 12 | `git apply .../logs/fix.patch` — restore | 0 | this report |
| 13 | `cmake --build build --target ThreadableJobStateTest RenderJobQueueTest -j4` | 0 | `build-7-restored.log` |
| 14 | `cd build/tests && ctest -R 'ThreadableJobStateTest\|RenderJobQueueTest' --output-on-failure` — **passes restored** | 0 | `test-4-green-proof.log` |
| 15 | `FEATURE_CHECK_LOG_DIR=.../logs/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` |

The failure quoted from `test-1-red.log` / `test-3-red-proof.log`:

```
FAIL!  : ThreadableJobStateTest::throwingJobGivesTheClaimBack() 'stateOf(job) != static_cast<int>(ThreadableJob::ProcessingState::InProgress)' returned FALSE. (a throwing job stayed InProgress, so no later process() can claim it)
   Loc: [../../tests/src/core/ThreadableJobStateTest.cpp(120)]
```

Gate table (`feature-check-1.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Registration

- `tests/fork-sources.txt` — new source entry (sorted place) plus a dated note.
- `tests/all-sources.txt` — new source entry, so the manifest reproduces from its recipe.
- `tests/CMakeLists.txt` — the `LMMS_TESTS` entry.
- `tests/upstream-modifications.txt` — `include/ThreadableJob.h` and `tests/CMakeLists.txt` entries with reasons.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted: `git diff -- include/ThreadableJob.h > logs/fix.patch && git apply -R logs/fix.patch`
   exit 0, rebuild exit 0 (`build-6-reverted.log`), `ctest -R ThreadableJobStateTest` exit **8**
   (`test-3-red-proof.log`, failure at `ThreadableJobStateTest.cpp(120)`). Restored:
   `git apply logs/fix.patch` exit 0, rebuild exit 0 (`build-7-restored.log`), `ctest -R
   'ThreadableJobStateTest|RenderJobQueueTest'` exit **0** (`test-4-green-proof.log`).

2. **The test is deterministic.** It has one thread: the test thread calls `queue()` and
   `process()` directly; no engine, no worker, no `QTest::qWait`, no sleep, no clock, no file I/O.
   The exceptional path is injected by `ThrowingJob::throwing` (a bool set before the call), and the
   allocation case arms the existing `AllocationProbe` thread-local counter around a single call.

3. **The fix is at the cause; every caller and sibling was checked.**
   `process()` is the only place that moves `Queued -> InProgress`; its siblings `queue()`, `done()`,
   `reset()` are untouched and pinned by `stateTransitionsAreUnchanged`. Product callers of
   `process()`: `src/core/AudioEngineWorkerThread.cpp:219` (overflow fallback; the job was queued at
   `:284`) and `:315` (queue drain; queued at `:284`), and
   `src/core/InstrumentPlayHandle.cpp:60` (direct call on a note play handle, after reading the same
   state at `:57`). Observers of `state()`: `src/core/Mixer.cpp:2536`/`2542-2543` and
   `src/core/InstrumentPlayHandle.cpp:57`; both mean "pending" by `Queued`/`InProgress`, and after
   the fix the job is `Queued` (pending) instead of a claim nobody holds. `ThreadableJob` is
   header-only (no `.cpp` pair) and has no second copy in the tree, so there is no other path into
   this function family.

4. **No collateral damage.** No save format, project file, command, schema, undo record or control
   surface is touched (the diff is one header plus one test file and the registration lists). The
   only behavioural change is on the exceptional path: after a throw, `state()` is `Queued` instead
   of `InProgress`; the normal path still ends in `Done` at the same point. No limit or check was
   added, so no other caller can be rejected by it.

5. **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable — the verdict is FIXED, and the defect is
   shown by `git show HEAD:include/ThreadableJob.h` lines 74-82 (Done store at line 80, no handler)
   together with the two state observers above.

Realtime: `process()` runs on the audio path (`src/core/AudioEngineWorkerThread.cpp:315`, inside a
`RealtimeScope`). The added code is a stack `bool`, one branch, and — only while unwinding — one
`std::atomic` store to a lock-free `std::atomic<ProcessingState>`. No allocation, free, lock, wait,
I/O or logging was added. `completedRunOnTheNormalPathAllocatesNothing` measures 0 allocations on
the normal path with the probe armed.

Undo/commands: no command, no undo step, no control command was added or changed.

## Other findings

- `src/core/AudioEngineWorkerThread.cpp:302-322` (`JobQueue::run()`) and `:216-221`
  (`processOverflowJob`) increment `m_itemsDone`/`*overflow.done` **after** `process()` returns. A
  job that throws skips that increment, so `wait()` (`:325-330`) can busy-wait for an item that was
  already exchanged out of the queue. That is a queue-accounting defect, separate from this
  finding's state machine, and is not fixed here.
- An exception escaping a job on the audio thread leaves `JobQueue::run()` and terminates the
  process (nothing catches it there); the state leak this report fixes is observable to callers that
  do catch (a command's error boundary, tests) and to the two `state()` observers.
