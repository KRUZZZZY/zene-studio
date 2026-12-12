FIXED

# gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4: "Dummy playback missed two render deadlines" (round 3)

## Verdict

REAL. Rounds 1 and 2 attributed the late periods to the Dummy render thread's own scheduling
class. Round 3 measured first, as the diagnostic checkpoint asked, and the cause is a different
thread: **the engine's pool workers**. In every late period the render thread's own jobs took
under 100 us (once 1.4 ms); the rest of the 10-67 ms was the render thread spinning in
`AudioEngineWorkerThread::JobQueue::wait()` (`src/core/AudioEngineWorkerThread.cpp`, a pure
busy-wait) for a worker that held a job. The workers ran as ordinary timesharing threads
(`start(QThread::TimeCriticalPriority)` records a request and changes nothing on Linux, as
rounds 1-2 measured), so a loaded host could take a core away from a worker mid-job and the
whole period waited for it. The fix raises each pool worker into the realtime class, and the
late mark now says which of these happened.

## 1. Measure first: the diagnostic (mixer.cpu_load)

Each `LatePeriodLog` mark now carries, for the render thread over that period:
`thread_cpu_us` (CLOCK_THREAD_CPUTIME_ID), `involuntary_switches`, `major_faults`,
`minor_faults` (getrusage RUSAGE_THREAD), `worker_wait_us` (time spent in the job-queue spin),
and `cause` (`worker-wait`, `cpu-bound`, `memory`, `off-cpu`, `unknown`). Exposed through the
existing `mixer.cpu_load` reply (`src/core/ControlCommandsTrackLooks.cpp`); no control command
added. Sampled at period start and read only when a period turns out late
(`src/core/AudioEngine.cpp`, `sampleRenderThreadUsage`): two clock reads and two getrusage
calls per period, no allocation, lock or wait.

A thread-CPU-time reading alone is misleading here, and the first run showed it: a spinning
render thread has CPU time equal to wall time, so every late mark classified as "cpu-bound".
The spin time had to be separated out (`worker_wait_us`) before the marks meant anything.

## 2. Reproduction and classification

Seeded (`random.Random(1211)`) session over the control socket, driven by
`repro_session.py` (log folder): six instrument tracks (tripleoscillator, the only instrument
loadable in this build tree), four clips each at bars 1, 5, 9, 13, notes every bar; played from
1.1 through bar 5, repeated; run with 100 busy-loop processes on the 20-core host
(load average 100-130).

| mark (this session) | took | thread CPU | render thread's own jobs | spin for workers | class |
|---|---|---|---|---|---|
| tick 263 | 10.0 ms | 10.0 ms | 11 us | 9.9 ms | worker held a job |
| tick 324 | 52.0 ms | 51.8 ms | 6 us | 51.9 ms | worker held a job |
| tick 503 | 66.8 ms | 66.6 ms | 35 us | 66.6 ms | worker held a job |
| tick 401 | 21.9 ms | 20.4 ms | 1.4 ms | 20.3 ms | worker held a job |
| tick 603 | 22.2 ms | 22.1 ms | 77 us | 22.0 ms | worker held a job |

(`lateprobe-2.txt`, from a temporary probe that is not in the tree.) Marks also fell at 4.1,
4.3 (tick 702-704, the finding's position) and, in later runs, 1.1. Even without added load one
period at 4.3 took 9.4 ms with 9.16 ms of thread CPU. So the render *work* at first note-on or
clip start is not the cost: the pre-allocation / pre-warm branch of the checkpoint does not
apply, and no CPU-time budget assertion at the first note-on is added (the measured work is
under 100 us). The thread is not preempted either (the spin is on the CPU), so the
checkpoint's "far below wall time" branch does not apply to these marks; the closest match is
its preemption branch, applied one thread over: the preempted thread is the worker.

## 3. Fix

- `include/RealtimeMemory.h`, `src/core/RealtimeMemory.cpp`: new `realtimePriorityFor()` (pure
  priority choice: middle of the SCHED_FIFO range plus a level offset, clamped to the range and
  to a finite non-zero RLIMIT_RTPRIO) and `raiseCurrentThreadToRealtime(levels)` (SCHED_FIFO,
  else SCHED_RR, else the thread keeps its class; no-op off Linux). The round-2 code in
  `AudioDummy.h` moved here unchanged in behaviour.
- `src/core/AudioEngineWorkerThread.cpp` `run()`: each worker calls
  `raiseCurrentThreadToRealtime(1)` once at thread start, one level above the render thread so
  the thread that spins on a job can never keep that job's holder off a core.
  `startAndWaitForJobs()` totals the spin (`renderSpinNanos()`, a thread-local).
- `include/AudioDummy.h`: calls the shared helper (round-2 behaviour, `QThread::HighPriority`
  request kept for other platforms).

Where RLIMIT_RTPRIO is 0 and the process is unprivileged the raise cannot happen and the
threads keep their class; the fix gives nothing there, and the new marks will say `worker-wait`
or `off-cpu` rather than leave it guessed. This box: `ulimit -r` = 99.

Siblings: the other QThread backends (Alsa/Oss/Pulse/Sndio) still only request a priority; the
pool workers they share are now raised (every backend gets the fix). Their own device threads are
outside this finding and unchanged (follow-up below).

## 4. Result under the finding's load (A/B, not a unit test)

Same host, same load (100 busy loops), interleaved by round, 4 rounds x 20 plays of the seeded
session per arm; the "before" arm is the same binary with the 19 workers set back to SCHED_OTHER
through `os.sched_setscheduler` right after start (the round-2 state).

| arm | plays | late periods | causes |
|---|---|---|---|
| workers timesharing (round 2) | 80 | 28 | worker-wait 24, off-cpu 4 |
| workers realtime (this fix) | 80 | 4 | off-cpu 3, memory 1 |

(`ab-*.log`, `summ.py`.) The worker-wait class went from 24 to 0. **It is not claimed that all
late periods are gone.** What is left, under a load average above 100, is two other classes:
`memory` (a major fault, tens to thousands of ms: the swap stall gui-1203 already documented and
which RLIMIT_MEMLOCK of 8 MB cannot pin) and `off-cpu` (render thread descheduled, 200 us of
CPU in 6-10 ms, 2 involuntary switches; cause not established - the cause of those is not
identified here). The earlier single heavy run was 8 lates vs 5 with different load; the
interleaved A/B above is the comparison that holds the load fixed. That the 24 spins were
specifically descheduled workers is inferred from the A/B effect, not observed per event.

## 5. Regression tests

- `tests/src/core/DummyPacingTest.cpp` `thePoolWorkersReallyRunFifo` (Linux): finds the pool
  workers by thread name (`/proc/self/task/*/comm`) and reads `sched_getscheduler(tid)` back
  from the kernel: SCHED_FIFO where RLIMIT_RTPRIO permits, SCHED_OTHER where not. It uses only
  API on the branch base, so it builds and fails on behaviour with the product change
  reversed. Round 1-2 assertions (`theRenderThreadStartsAtHighPriority`,
  `theRenderThreadReallyRunsFifo`) are untouched and still pass.
- `tests/src/core/RealtimeMemoryTest.cpp`
  `theRealtimePriorityIsTheMiddleOfTheRangeBoundedByTheLimit`: the priority arithmetic, no kernel.
- `tests/src/core/TrackSynthesisLoadTest.cpp` `aLateMarkClassifiesWhereTheRenderThreadSpentTheTime`:
  the five causes by injected figures (a spin-inflated CPU time classifies as worker-wait, not
  cpu-bound), the ring keeps every figure, and a forced late period reads back through
  `mixer.cpu_load` with the new fields.

No wall-clock timing is asserted. The kernel read-back polls for a state (the worker applies its
class as the first thing `run()` does); it asserts no duration.

## 6. Commands and exit codes (log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4.r3/logs`)

- Diagnostic build: `cmake --build build --target zene -j4` EXIT=0 (`build-2.log`; `build-1.log`
  EXIT=2 was a default-member-initialiser compile error, fixed by an overload).
- Probe builds (temporary, removed before the fix): `build-4-probe.log`, `build-5-probe.log` EXIT=0.
- Reproduction: `repro_session.py <zene> N burners [mode]`: `repro-1..11.log`, `ab-*.log`.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, 8/8 PASS (`feature-check-1.log`).
- Green: `cmake --build build --target zene DummyPacingTest RealtimeMemoryTest TrackSynthesisLoadTest CpuDiagnosticsDialogTest -j4`
  EXIT=0 (`build-6.log`); `ctest -R 'DummyPacingTest|RealtimeMemoryTest|TrackSynthesisLoadTest|CpuDiagnosticsDialogTest'`
  from `build/tests` EXIT=0, 4/4 (`test-1.log`).
- 4b (`cycle.sh`, `cycle.out`; product patch `fix.patch` = `git diff -- include src`):
  `git apply -R fix.patch` EXIT=0; `cmake --build build --target DummyPacingTest -j4` EXIT=0
  (`build-7-reverted.log`); `ctest -R DummyPacingTest` EXIT=8 (`test-2-reverted.log`):
  `thePoolWorkersReallyRunFifo ... Actual (sched_getscheduler(tid)): 0  Expected (expected): 1`
  (Loc DummyPacingTest.cpp:232), the other six slots passed. `git apply fix.patch` EXIT=0;
  rebuild of the five targets EXIT=0 (`build-8-reapplied.log`); the four tests EXIT=0
  (`test-3-reapplied.log`).
- Socket regression: `python3 tests/control-cpu-diagnostics.py build/zene` EXIT=0
  (`control-cpu-diag.log`).

## Self-check

- Regression fails without the fix, passes with it? Yes: EXIT=8 reversed (`test-2-reverted.log`),
  EXIT=0 reapplied (`test-3-reapplied.log`); the failing assertion is kernel state.
- Deterministic (no wall-clock, sleeps, races)? The causes are tested with injected figures and
  pure arithmetic; the worker class is read from the kernel after a bounded state poll. The
  forced late period in the TrackSynthesisLoadTest slot reuses that file's existing `LateMaker`
  and asserts only keys and bounds, no timing.
- Cause fixed, siblings checked? The measured cause (workers in the timesharing class) is fixed
  for the whole pool, which every backend shares; the Dummy's own thread keeps its round-2 raise.
  Alsa/Oss/Pulse/Sndio device threads still only request a priority (follow-up).
- Collateral damage? No format or saved data touched. A thread that is not permitted a realtime
  class keeps its class. Risk of FIFO workers: they run only after a wake and return to a futex
  wait; priority is capped by RLIMIT_RTPRIO and the kernel's RT throttling still applies.
- Realtime? Nothing allocates, locks, waits or logs on the audio path: per period two
  `steady_clock` reads around the job-queue spin, one `clock_gettime` + `getrusage` at period
  start, the same at the end only when the period was late. The raise runs once at thread start.
  No control command added (only extra fields on `mixer.cpu_load`).
- Registration: `include/AudioDummy.h`, `include/AudioEngine.h`, `include/AudioEngineWorkerThread.h`,
  `src/core/AudioEngine.cpp`, `src/core/AudioEngineWorkerThread.cpp` have round-3 lines in
  `tests/upstream-modifications.txt`; `feature_check.py` 8/8 PASS.
- State-sequence for `src/core/AudioEngine*`: the changed engine code is diagnostics only;
  `aLateMarkClassifiesWhereTheRenderThreadSpentTheTime` drives stopped -> playing from tick 0 ->
  forced late period rendered -> stopped -> mark read through `mixer.cpu_load` (recorded in the
  proof manifest).
- GUI screenshot: not applicable; no `src/gui` file changed.
- Races: no TSan on this box (not run). Reasoning: the new per-slot atomics follow the existing
  sequence-number protocol (one writer, the render thread); `renderSpinNanos` is thread-local;
  `m_periodStartUsage` is written and read on the render thread only.
- Delegation: Haiku ran the first `zene` build (EXIT=2, reported the compile error) and the
  build-6/test-1 build-and-test run; everything else (measurement, design, edits, the 4b cycle) I
  did myself because it needed judgement or state-changing git steps.

## Other findings

- Late periods that remain in the A/B (4 of 80 plays) are `memory` (swap-in stalls) and
  `off-cpu` (render thread idle 6-10 ms with 2 involuntary switches). The `off-cpu` cause is not
  established; the new marks make it measurable (add voluntary switches / wait channel next).
- Alsa/Oss/Pulse/Sndio device threads share the "priority request does nothing on Linux" gap
  (`src/core/audio/AudioAlsa.cpp:308` and siblings): follow-up, reuse
  `raiseCurrentThreadToRealtime()` with a kernel read-back test.
- `JobQueue::wait()` is a pure busy-wait; with workers at one level above the render thread this
  is safe, but a bounded spin-then-yield would stop a host without realtime permission from
  burning a core for a whole stalled period. Not changed here.
