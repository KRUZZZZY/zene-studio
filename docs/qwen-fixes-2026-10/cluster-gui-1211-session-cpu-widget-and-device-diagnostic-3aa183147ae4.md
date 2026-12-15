FIXED

# gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4: "Dummy playback missed two render deadlines" (round 4)

## Verdict

REAL. The cause (measured in round 3, unchanged): the late periods are the render thread spinning in
`AudioEngineWorkerThread::JobQueue::wait()` (`src/core/AudioEngineWorkerThread.cpp`, a pure busy-wait) for a
pool worker that holds a job. The workers were timesharing threads (`start(QThread::TimeCriticalPriority)`
records a request and changes nothing on Linux), so a loaded host could take a core from a worker mid-job
and the whole period waited. The fix raises each pool worker into the realtime class one level above the
render thread (`src/core/AudioEngineWorkerThread.cpp`, `run()`, via `realtimememory::raiseCurrentThreadToRealtime`,
`src/core/RealtimeMemory.cpp`).

## What round 4 changes (review points)

1. **No locking system call on the render path any more.** Round 3 sampled `getrusage(RUSAGE_THREAD)` and
   `CLOCK_THREAD_CPUTIME_ID` at the start of every period and at the end of a late one. Both take kernel
   locks (task / runqueue) on the audio thread. They are gone: `getrusage`, `clock_gettime(CLOCK_THREAD_CPUTIME_ID)`
   and `RUSAGE_THREAD` no longer appear anywhere in `src/core` or `include` (only in a comment saying so,
   `include/RenderDiagnostics.h:169`). What the render thread does per period now is read thread-local
   counters (`AudioEngineWorkerThread::renderOwnNanos/renderSpinNanos`) and, in `startAndWaitForJobs()`, three
   `steady_clock::now()` reads (vDSO, no system call) that feed them. The kernel thread id is looked up once
   per thread (`gettid`, no lock), in a `thread_local` initialiser.
2. **The useful diagnostics are kept, read off the audio thread.**
   - Each late mark carries `own_job_us` (time the render thread ran pool jobs itself), `worker_wait_us` (time it
     spun waiting for the pool) and a `cause`: `worker-wait`, `own-jobs`, `outside-pool` (neither: work outside
     the pool, or the thread off the CPU) or `unknown`.
   - `mixer.cpu_load` gains `render_thread`: the render thread's kernel totals - `cpu_us`, `runnable_wait_us`
     (runnable but not running, i.e. preempted), `involuntary_switches`, `major_faults`, `minor_faults` - read from
     `/proc/self/task/<tid>/{schedstat,stat,status}` by the control thread that asks
     (`readRenderThreadTotals`, `src/core/RenderDiagnostics.cpp`; flags say which figures the host reports). A
     poller subtracts two readings to see a window. Live check on this host
     (`render-thread-live.log`): two readings 1 s apart gave cpu 64.7 ms -> 94.3 ms, runnable wait 3.7 -> 5.0 ms,
     involuntary switches 1615 -> 2203, major faults 1 -> 1. No control command added (extra fields on the existing reply).
3. **The worker regression no longer depends on host privileges.** `DummyPacingTest::thePoolWorkersAskForTheRealtimeClass`
   defines `sched_setscheduler` in the test executable (interposition: the engine's calls resolve to it, it records
   thread id, policy and priority, then forwards to the real one). It asserts every pool worker (found by thread
   name) asked for `SCHED_FIFO` at a priority >= the render thread's. What a thread ASKS for is the same with or
   without `RLIMIT_RTPRIO`; round 3's read-back of the granted class could not tell the fix from its absence
   when the grant was refused. The test uses only code on the pre-round-1 base, so it builds and fails on its
   behaviour with the whole product change reversed.

## Evidence (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4.r4/logs`)

All from `cycle.sh` (output `cycle.out`); the product patch is the FULL product change since before round 1:
`git diff 956872bb3d -- include src > fix.patch`.

| step | command | EXIT | log |
|---|---|---|---|
| green build | `cmake --build build --target zene DummyPacingTest RealtimeMemoryTest TrackSynthesisLoadTest CpuDiagnosticsDialogTest -j4` | 0 | `build-1.log` |
| green tests | `ctest -R 'DummyPacingTest\|RealtimeMemoryTest\|TrackSynthesisLoadTest\|CpuDiagnosticsDialogTest'` (build/tests) | 0, 4/4 | `test-1.log` |
| green, no RT privilege | `ulimit -r 0 && ./DummyPacingTest thePoolWorkersAskForTheRealtimeClass` (`ulimit -r` printed 0) | 0, PASS | `test-2-green-ulimit0.log` |
| full reversal | `git apply -R fix.patch`; `cmake --build build --target DummyPacingTest -j4` | 0 / 0 | `build-2-reverted.log` |
| red | `ctest -R DummyPacingTest` | **8** | `test-3-reverted.log` |
| red, no RT privilege | `ulimit -r 0 && ./DummyPacingTest thePoolWorkersAskForTheRealtimeClass` | **1** | `test-4-reverted-ulimit0.log` |
| restore | `git apply fix.patch`; rebuild the five targets | 0 / 0 | `build-3-reapplied.log` |
| restored tests | the same ctest | 0, 4/4 | `test-5-reapplied.log` |
| restored, no RT privilege | the same `ulimit -r 0` run | 0, PASS | `test-6-reapplied-ulimit0.log` |

The failing assertion with the product reversed, with and without privilege:
`FAIL! : DummyPacingTest::thePoolWorkersAskForTheRealtimeClass() 'waitForRequests(workers)' returned FALSE.
(every pool worker asked for a scheduling class)  Loc: DummyPacingTest.cpp(280)`. (With the whole change reversed
the round-1/2 Dummy assertions fail as well, `theRenderThreadStartsAtHighPriority` and
`theRenderThreadReallyRunsFifo`; they are untouched here.)

Other checks: `python3 tests/control-cpu-diagnostics.py build/zene` EXIT=0 (`control-cpu-diag.log`);
`feature_check.py <worktree>` EXIT=0, 8/8 PASS (`feature-check-1.log`). A second, unmodified run of the
DummyPacingTest binary twice: 7/7 pass, 2.6-2.9 s (`test-7-timing-*.log`; the ctest run inside the cycle took
70 s under a host load average of 42, not a regression).

Round-3 measurements that justify the fix (not repeated this round, still the evidence): five late periods with
the render thread's own jobs 1-77 us (once 1.4 ms) and 10-67 ms in the spin; interleaved A/B, 100 busy loops,
80 plays of the seeded six-track session each: workers timesharing 28 late periods (24 worker-wait), workers
realtime 4 (none worker-wait). Those marks were classified with the round-3 diagnostics; the round-4 diagnostics
carry the same worker-wait figure (same counter, same clock) and were not re-run under load this round.

## Self-check

- Regression fails with the whole product change reversed and passes with it? Yes, with and without realtime
  privilege (table above): reversed EXIT=8 (ctest) and EXIT=1 (`ulimit -r 0`); restored EXIT=0 / EXIT=0.
- Deterministic (no wall-clock, sleeps, races)? The seam is the interposed `sched_setscheduler`, which records
  what each thread asked for; nothing asserts a duration or the kernel's grant. The only waiting is a bounded
  poll for a state (a worker applies its class as the first thing `run()` does).
- Fix at the cause, siblings checked? The cause is the pool workers' scheduling class; all workers (every
  backend shares the pool) are raised. The Dummy keeps its round-2 raise (same shared helper). Alsa/Oss/Pulse/Sndio
  device threads still only request a priority: follow-up below. Diagnostics: no remaining per-period system call.
- Collateral damage? No saved data or format touched. A thread not permitted a realtime class keeps its class
  (`raiseCurrentThreadToRealtime` returns false). The old mark fields `thread_cpu_us`, `involuntary_switches`,
  `major_faults`, `minor_faults` (round 3 only, never released) are replaced by the new ones; `control-cpu-diagnostics.py` passes.
- Realtime? Nothing on the render path allocates, locks, waits, logs or makes a system call per period: thread-local
  loads, `steady_clock` reads (vDSO), relaxed atomic stores in the late-mark ring. `gettid` runs once per thread.
  The `/proc` reads happen only in the control thread's `mixer.cpu_load`. No control command added.
- Registration: round-4 lines in `tests/upstream-modifications.txt` for `include/AudioEngine.h`,
  `include/AudioEngineWorkerThread.h`, `src/core/AudioEngine.cpp`, `src/core/AudioEngineWorkerThread.cpp`
  (the round-3 lines for them were replaced); `feature_check.py` 8/8 PASS.
- State-sequence (`src/core/AudioEngine*` changed): in the proof manifest, test
  `aLatePeriodReadsBackItsCostAndTheRenderThreadTotals`.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED).
- Races: no TSan on this box (not run). Reasoning: the new counters are thread-local to the render thread;
  `m_periodStartOwnNanos/m_periodStartSpinNanos` are touched by the render thread only; `m_renderThreadId` is a
  relaxed atomic written by the render thread and read by the control thread (a stale value only misreports
  which thread's totals are read); the ring slots keep their existing single-writer sequence protocol.
- Not verified: that the remaining (non worker-wait) late periods have one cause; the per-event claim that a
  spin was a descheduled worker is inferred from the A/B effect.

Delegation: Haiku ran `cycle.sh` (the green build/tests, the full-reversal red cycle and the restore); I wrote the
design, code, tests and report, and checked every log it produced myself.

## Other findings

- The render thread shows ~590 involuntary context switches per second in the live reading above (3-4 per
  period), with little runnable wait (1.3 ms/s). The workers now run one priority above the render thread, so
  their wake-ups may preempt it; the new `render_thread` totals make this measurable. Not changed here.
- Late periods in round 3's A/B that were not worker-wait: swap-in stalls (major faults, gui-1203's RLIMIT_MEMLOCK
  limit) and periods with the thread idle for 6-10 ms; their cause is not established.
- Alsa/Oss/Pulse/Sndio device threads share the "priority request changes nothing on Linux" gap
  (`src/core/audio/AudioAlsa.cpp:308` and siblings): follow-up, reuse `raiseCurrentThreadToRealtime()` with a
  test that interposes `sched_setscheduler` like this one.
- `JobQueue::wait()` is a pure busy-wait; a bounded spin-then-yield would stop a host without realtime
  permission from burning a core during a stalled period. Not changed here.
