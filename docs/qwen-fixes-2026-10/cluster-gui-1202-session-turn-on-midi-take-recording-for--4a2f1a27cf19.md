FALSE-POSITIVE

# cluster gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19: "MIDI take recording misses render deadlines"

gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19: FALSE-POSITIVE

## Verdict

The sweep counted 2 late periods while `b-record-midi-takes-on` ran (run m0-train-60, chunk-07).
Round 1 showed that the finding's suggested cause, a wait on `m_changeMutex`, cannot raise that
counter. The reviewer correctly pointed out that round 1 never showed what *did* raise it, and
that nothing it measured could tell render work apart from scheduling.

Round 2 measures that directly. A diagnostic probe drives the real render path
(`AudioEngine::renderNextPeriod()`, a real TripleOscillator track) through the recording workflow,
using the same control commands. For every period it records:

- wall time: the profiler's own `lastPeriodMicros`, which is what the late counter reads, plus the time around the call;
- render-thread CPU (`CLOCK_THREAD_CPUTIME_ID`) and **process** CPU (`CLOCK_PROCESS_CPUTIME_ID`). Process CPU is an upper bound on all render work, worker threads included;
- voluntary and involuntary context switches, and minor and major page faults (`getrusage(RUSAGE_THREAD)`);
- the late-counter delta.

Under contention a sampler also reads the render thread's kernel wait channel (`/proc/self/task/<tid>/wchan`), and a gdb run backtraces every futex wait the render thread makes.

Results:

1. **The workflow's render work cannot miss the deadline.** Quiet machine, 5 recording runs (3807
   periods; arm, record, two notes, stop, commit): **0 late periods**, and 0 periods over budget
   even when the mutex wait is included. The most render work in any period, from any phase, was
   **1918 µs of process CPU against the 5804 µs budget**. The render thread made **0 allocations and 0 frees**.
2. **Every late period we could produce is time the process was not running, not render work.**
   Under forced CPU contention, 4 late periods appeared: 3 while recording and 1 in plain playback
   with no take armed. All 4 had process CPU of 1382 µs or less, against 41 to 80 ms of wall time,
   and all 4 had voluntary context switches (12 to 31). The wait-channel sampler shows the render thread
   asleep in `folio_wait_bit_common` on instruction fetch (not in a syscall). That is a **major page fault**:
   code pages of `lmms::Mixer::mixToChannel` and libm's `cosf` being read back from disk. It is not a lock and not DSP.
   The 3 late periods counted with per-period page faults all have `majflt` ≥ 1. The 4th was measured before the fault counters were added.
3. **Nothing specific to recording sleeps inside the counted window.** gdb caught only one futex
   wait inside `renderNextPeriod`: the `m_changeMutex` lock at render entry, during Stop, behind
   `MidiTakeRecorder::commitTrack`. That wait is before `m_profiler.startPeriod()`, so it is never
   counted as late. Under contention plain `transport.stop` causes the same kind of wait in play mode
   (61 ms and 42 ms). On the quiet machine it was about 3 µs.
4. **The machine was under heavy memory pressure.** `free -m` during this session showed **24.7 GB of a
   31 GB zram swap in use** and 2.6 GB of page cache, with several sessions sharing RAM. The render
   threads run at normal priority: `QThread::TimeCriticalPriority` (`src/core/AudioEngine.cpp:558`) is
   ignored on Linux (Qt docs, `QThread::setPriority`). Both mechanisms seen above, preemption and page-in
   of evicted code, belong to this environment. Both also hit playback with recording off.
5. **The sweep's own timeline agrees** (round 1, kept below). The first late period came while
   recording with no note played and no input. 3 of the chunk's 7 late periods were counted with
   the transport stopped.

The two late periods from the original sweep can no longer be measured; the trace kept only the counter. What
this evidence does exclude is a product defect in MIDI take recording.

- **Render cost.** The workflow costs at most about a third of the budget in every phase.
- **Recording adds no blocking point inside the counted window.** It makes no allocation or free and takes no lock there.
- **What does produce late periods on this machine:** the render thread stops running, either preempted or
  waiting for an evicted code page. That affects playback without recording too.

No product code is changed and no regression test is added, because there is no defect to fix.

## Evidence

### Code

- `src/core/AudioEngine.cpp:1226` takes `m_changeMutex`. `:1236` then calls `m_profiler.startPeriod()`.
  `:1311-1312` calls `finishPeriod` and then `noteLatePeriod()`. `:1145-1146` counts a late period
  only from `m_profiler.lastPeriodMicros()`. So time spent waiting for the lock is never counted as late.
- `src/tracks/InstrumentTrack.cpp:563`: on the delivering thread, the take capture is one lock-free
  `m_midiTakeCapture.capture(event)`. `:566-570` is the monitoring gate. With Off it drops a live note-on, which
  is consistent with the probe's play mode rendering no voice at note-on (contended note-on thread CPU p99 32 µs, against 664 µs while recording).
- `src/core/MidiTakeRecorder.cpp:317`: `commitTrack` holds `requestChangesGuard()` while `commitPlain` /
  `commitLoopTakes` create the take's clip on the main thread. This is the only recording-specific
  `m_changeMutex` holder gdb saw (Stop phase), and it sits outside the counted window (point 3 above).
- `src/core/AudioEngineWorkerThread.cpp:328-331`: `JobQueue::wait()` is a pure spin. So the
  voluntary switches in the late periods are not worker synchronisation; the wait channel shows them to be page-in sleeps.
- `plugins/TripleOscillator/TripleOscillator.cpp:348-351`: note state is built in place in the note
  handle's storage, so starting a note does not allocate.

### The probe

All files are in the log folder `L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19.r2/logs`.

- Final source: `$L/MidiTakeRecordingPeriodProbe-final.cpp`, sha256 `bb88f130…dfc18`.
- Its temporary CMake registration: `$L/probe-cmake-final.diff`, sha256 `30d1916e…f23bd`.

The probe was a temporary QtTest target that measures wall-clock timing, so it is **not**
committed. It was removed from the tree afterwards, and `git status` was clean.

How it works:

- It stops the `AudioDummy` device thread. Every run checks that the engine's rendered-period count equals the probe's own count (0 mismatches), so exactly one thread rendered.
- It paces a render thread at the period rate (256 frames, 44100 Hz, budget 5804 µs).
- The main thread runs the workflow:
  1. `track.set_midi_arm` on
  2. `transport.record`
  3. note-on, note-off, note-on, note-off, through `InstrumentTrack::processInEvent`
  4. `transport.stop`, which commits the take. Every recording run produced 1 clip.
- Mode `record` is that workflow. Mode `play` uses `transport.play` with no take armed. There are 5 runs per mode.

Contended recipe (`$L/run-contended-nice.sh`, sha256 `81a1c0dc…1a41`): two busy-loop processes are
pinned to CPU 3, and the probe runs as `nice -n 10 taskset -c 3`. The script kills exactly its own two PIDs on exit.

| Run | Command | EXIT | Log |
|---|---|---|---|
| build | `cmake --build build --target MidiTakeRecordingPeriodProbe -j4` | 0 | `20-build.log`, `22-build.log`, `30-build.log`, `33-build.log`, `35-build.log` |
| quiet | `cd build/tests && ./MidiTakeRecordingPeriodProbe > $L/24-probe-quiet.log 2>&1` | 0 | `24-probe-quiet.log` (sha256 `6b710ebe…ab621e`) |
| 2 hogs, same nice | `taskset -c 3 ./MidiTakeRecordingPeriodProbe > $L/25-probe-contended.log 2>&1` | 0 | `25-probe-contended.log` |
| contended | `bash $L/run-contended-nice.sh` | 0 | `26-probe-contended-nice10.log` (sha256 `fd50f388…ccd4`) |
| contended + faults | `bash $L/run-contended-nice-2.sh` | 0 | `31-probe-contended-faults.log` |
| contended + faults ×3 | `bash $L/run-contended-nice-3.sh` (log name varied) | 0 | `34-probe-faults-1/2/3.log` |
| contended + wchan sampler ×4 | `bash $L/run-contended-nice-4.sh` (log name varied) | 0 | `36-probe-blocked-1..4.log` |
| gdb futex trace | `bash $L/run-gdb-futex.sh` (`gdb-futex.py`) | 0 | `32-gdb-futex.log` (sha256 `647134e3…aa0a58`) |
| classify slow periods | `awk -f $L/classify-slow.awk $L/24-probe-quiet.log > $L/27-classify-quiet.log` | 0 | `27-classify-quiet.log` |

The quiet run is the no-late-period check (`24-probe-quiet.log`, lines verbatim with the QtTest prefix dropped):

```
PROBE config instrument=tripleoscillator frames_per_period=256 output_sample_rate=44100 budget_us=5804 runs=5
PROBE phase_summary mode=record phase=note-on count=177 profiler_us_max=1721 profiler_us_p99=1033 thread_cpu_us_max=643 thread_cpu_us_p99=566 process_cpu_us_max=785 process_cpu_us_p99=778
PROBE phase_summary mode=record phase=stop count=100 profiler_us_max=1894 profiler_us_p99=1894 thread_cpu_us_max=1758 thread_cpu_us_p99=1758 process_cpu_us_max=1918 process_cpu_us_p99=1918
PROBE mode_total mode=record runs=5 periods=3807 late_periods=0 late_with_process_cpu_below_budget=0 late_with_nivcsw_gt0=0 late_with_nvcsw_gt0=0 outer_over_budget=0 max_thread_cpu_us=1758 max_process_cpu_us=1918 render_count_mismatches=0 take_clips_total=5
PROBE alloc mode=record render_thread_allocations=0 render_thread_frees=0
PROBE mode_total mode=play runs=5 periods=3808 late_periods=0 late_with_process_cpu_below_budget=0 late_with_nivcsw_gt0=0 late_with_nvcsw_gt0=0 outer_over_budget=0 max_thread_cpu_us=1809 max_process_cpu_us=1974 render_count_mismatches=0 take_clips_total=0
```

The slow periods of the quiet run (`27-classify-quiet.log`; a period counts as slow above 1 ms and as off-CPU when more than half its time is):

```
mode=record slow_periods=42 mostly_off_cpu=33 (nivcsw>0: 33, only nvcsw>0: 0) mostly_cpu=9 max_profiler_us=1978 max_process_cpu_us=1918
mode=play slow_periods=60 mostly_off_cpu=52 (nivcsw>0: 52, only nvcsw>0: 0) mostly_cpu=8 max_profiler_us=3060 max_process_cpu_us=1974
```

So even on a quiet machine most slow periods are preemption (involuntary switches with little CPU), and plain playback has more of them than recording.

Every late period produced under contention, verbatim:

```
26: mode=record run=1 idx=223 phase=note-on outer_us=41058 profiler_us=41057 thread_cpu_us=1007 process_cpu_us=1008 nvcsw=12 nivcsw=0 late_delta=1 wake_late_us=51
34-1: mode=record run=3 idx=265 phase=note-on outer_us=51015 profiler_us=51015 thread_cpu_us=1382 process_cpu_us=1382 nvcsw=17 nivcsw=0 minflt=5 majflt=1 late_delta=1 wake_late_us=53
34-1: mode=record run=4 idx=258 phase=note-on outer_us=66027 profiler_us=66026 thread_cpu_us=1114 process_cpu_us=1115 nvcsw=23 nivcsw=0 minflt=4 majflt=1 late_delta=1 wake_late_us=1535
34-2: mode=play run=1 idx=232 phase=note-on outer_us=80030 profiler_us=80030 thread_cpu_us=1217 process_cpu_us=1217 nvcsw=31 nivcsw=0 minflt=0 majflt=2 late_delta=1 wake_late_us=51
```

Where the render thread sleeps inside `renderNextPeriod` (`36-probe-blocked-*.log`, counts are sampler polls):

```
blocked_sample mode=record run=0 phase=note-on count=431 wchan=folio_wait_bit_common syscall=-1 pc=build/tests/MidiTakeRecordingPeriodProbe+0xbc8e70   (lmms::Mixer::mixToChannel, first instruction)
blocked_sample mode=record run=0 phase=note-on count=72  wchan=folio_wait_bit_common syscall=-1 pc=/usr/lib/libm.so.6+0x85940                          (cosf)
blocked_sample mode=record run=0 phase=stop    count=53866 wchan=futex_wait syscall=202 pc=/usr/lib/libc.so.6+0xa925e                                  (m_changeMutex at render entry; not counted as late)
```

gdb (`32-gdb-futex.log`). The only futex wait inside `renderNextPeriod` was `pthread_mutex_lock`
called from `lmms::AudioEngine::renderNextPeriod()`, in the Stop phase (4 backtraces in the log, all the same stack). The owner was the
main thread, in `MidiTakeRecorder::commitPending → commitTrack → commitPlain →
InstrumentTrack::createClip → MidiClip::MidiClip`. The trace found no futex wait at note-on, and none on a
worker thread. The render thread made no `mmap`, `munmap`, `brk`, `mprotect`, `nanosleep` or `sched_yield` inside
the window.

### The sweep's timeline (round 1, unchanged)

`$R1=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19.r1/logs`

`cd $R1 && python3 -I late-timeline.py evidence-chunk-07 > 01-late-timeline.log 2>&1` gave EXIT=0. Excerpt (sha256 `b779a4fb…0ed7b7`):

```
idx=417 t=1796217790.791 use=b-record-midi-takes-on playing=True engine_cpu=16 late 0->1
idx=419 t=1796217792.799 use=b-record-midi-takes-on playing=True engine_cpu=15 late 1->2
idx=556 t=1796217930.375 use=b-panel-scoped-shortcuts playing=False engine_cpu=2 late 2->3
idx=688 t=1796218062.533 use=b-modular-synth-instrument playing=False engine_cpu=3 late 3->4
idx=893 t=1796218268.356 use=b-piano-roll-draw-preview playing=False engine_cpu=9 late 4->5
```

- Recording started at about t 784.7. Late period 1 fell in 789.79–790.79, before note 1 (shot-49 at 793.393).
- Late period 2 fell around note 1.
- Note 2 and Stop did not move the counter.
- `perf.jsonl` has only the `late` counter and `engine_cpu`; it has no device-xrun field. So the sweep's "late periods / xruns" are this counter alone.

## Commands and exit codes

| Command | EXIT |
|---|---|
| probe builds and runs (table above) | 0 each |
| `awk -f classify-slow.awk 24-probe-quiet.log > 27-classify-quiet.log` / `26-probe-contended-nice10.log > 28-classify-contended-nice10.log` | 0 / 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/40-feature-check.log 2>&1` | see Self-check |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19 > $L/41-submit-check.log 2>&1` | see Self-check |

Delegation:
- Sonnet (start 1) wrote, built and ran the period-attribution probe, in a quiet run and two hogs on one core.
- Haiku ran the nice-10 contention run.
- Sonnet (start 2) added fault counters, a page-residency check and a wait-channel sampler, ran the gdb futex trace, and resolved the stall addresses.
- I designed both investigations, re-read every summary and late-period line from the logs, checked the cited code, removed the temporary probe, and wrote this report.
- DeepSeek was not used.

## Other findings

Not fixed here, because neither changes the counted late periods:

- **No memory locking.** The render path's code and data are never locked in memory (no `mlockall`). Under memory pressure, the first note after an idle stretch can therefore sleep on page-ins of evicted code (above: up to 80 ms with the process idle). That is an engine-wide realtime hardening question, not specific to recording.
- **Take commit holds the model lock.** `MidiTakeRecorder::commitTrack` (`src/core/MidiTakeRecorder.cpp:317`) holds `m_changeMutex` while building the take clip on the main thread. If the main thread is preempted while holding it, the device callback is delayed: about 19 to 71 ms under the forced contention, 3 µs quiet. Plain `transport.stop` shows the same under contention. A device-side xrun metric would be needed to judge it.

## Self-check

The gates were run on the worktree with this report as the only change. Logs are in `L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19.r2/logs`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/40-feature-check.log 2>&1`: **EXIT=0**, `RESULT: PASS`. All 8 rows pass: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19 > $L/41-submit-check.log 2>&1`: **EXIT=0**, `RESULT: PASS - submit`. This ran on commit 4dbb4d888a, before this section was added.

ASK items:
- *The regression test fails without the fix and passes with it.* Not applicable. The verdict is FALSE-POSITIVE: no product code changed and no test was added, so there is no `fix.patch` and no red/green run. The diagnostic probe measured but did not gate. It was a temporary target, its source is saved as `$L/MidiTakeRecordingPeriodProbe-final.cpp`, and it was removed from the tree.
- *The test is deterministic.* Not applicable, because no committed test was added. The probe uses wall-clock pacing and real sleeps on purpose, since it measures scheduling. That is exactly why it is not committed as a test. Its one deterministic result is 0 allocations and 0 frees on the render thread across every recording run (`PROBE alloc mode=record render_thread_allocations=0 render_thread_frees=0` in `24-`, `25-`, `26-probe-*.log`). The existing AllocationProbe seam (`tests/src/core/AllocationProbe.h`) produced it.
- *The fix is at the cause and complete.* Not applicable: no product code changed. I checked every path the recording workflow takes into the render thread:
  - capture: `src/tracks/InstrumentTrack.cpp:563`, lock-free;
  - the monitoring gate: `:566-570`;
  - the take commit lock: `src/core/MidiTakeRecorder.cpp:317`, which is outside the counted window;
  - worker sync: `src/core/AudioEngineWorkerThread.cpp:328-331`, a spin;
  - note start: `plugins/TripleOscillator/TripleOscillator.cpp:348-351`, in place.
  The gdb trace found no other blocking call inside `renderNextPeriod`.
- *No collateral damage.* Nothing in the product changed (the only diff is this report). Project loading and saved data are untouched. No limit or check was added. The temporary probe and its `tests/CMakeLists.txt` registration were reverted before the commit (`git apply -R $L/probe-cmake-final.diff`, then `rm` of the probe file; EXIT=0, `git status` clean).
- *For ALREADY-FIXED or FALSE-POSITIVE, the code or contract that shows it:*
  - **Counted window.** `src/core/AudioEngine.cpp:1226` (lock) comes before `:1236` (`m_profiler.startPeriod()`), and `:1145-1146` counts late periods only from the profiler. So lock wait is never counted.
  - **The workflow does not miss the deadline.** `24-probe-quiet.log`: record mode had 3807 periods, `late_periods=0`, `outer_over_budget=0`, and `max_process_cpu_us=1918` against a budget of 5804 µs.
  - **What the late periods are.** `26-` and `34-probe-*.log` hold 4 late periods, 3 recording and 1 plain play. All of them have `process_cpu_us` of 1382 or less against 41,000 to 80,000 µs of wall time, and `nvcsw` from 12 to 31. The 3 with fault counters have `majflt` of 1 or more. In `36-probe-blocked-*.log` the render thread's wait channel at note-on is `folio_wait_bit_common` with syscall -1, meaning a page-in of evicted code (`Mixer::mixToChannel`, `cosf`).
  - **The environment.** `free -m` showed 24.7 GB of zram swap in use. `QThread::TimeCriticalPriority` (`src/core/AudioEngine.cpp:558`) is ignored on Linux (Qt docs, `QThread::setPriority`).
  - **Limit.** The two original sweep periods cannot be re-measured, because the sweep recorded only the counter. This evidence excludes render work, allocation and recording-specific locking as their cause.
