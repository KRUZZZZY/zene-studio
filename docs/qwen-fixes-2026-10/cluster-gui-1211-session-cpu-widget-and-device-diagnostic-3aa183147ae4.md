FIXED

# gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4: "Dummy playback missed two render deadlines" (round 2)

## Verdict

REAL, and fixed at the effective-scheduling layer. Round 1's fix (start the thread at
`QThread::HighPriority`) was correctly sent back: on Linux that request changes neither the
kernel scheduling class nor the nice value of an unprivileged thread, so it cannot have
addressed the reported misses. This round (a) re-attributed the stalls by measurement,
(b) makes the Dummy render thread actually run at a realtime class where the OS permits it,
and (c) replaces the proves-nothing assertion with a kernel-state assertion, while keeping
round 1's assertions intact.

## What round 1 got wrong (evidence)

Scratch probe `sched_probe.cpp`/`sched_probe.log` (r2 log folder), run as this unprivileged
user with no `chrt` wrapper (`RLIMIT_RTPRIO=99`, `RLIMIT_NICE=31`): threads started at Qt
Normal, High and TimeCritical all reported effective policy `SCHED_OTHER` and nice `-4`
(the process nice) at thread start, while direct `sched_setscheduler(SCHED_FIFO/SCHED_RR)`
and `setpriority(-5)` from inside a thread all succeeded (errno 0). So Qt's stored request
(`priority()`, 7 vs 4) differs while the effective Linux scheduling is identical - exactly
the reviewer's `chrt -o 0` probe result. `QThread::HighPriority` is kept at start (it is the
right request on macOS/Windows and matches the sibling backends), but it is no longer the fix.

## Attribution this session (which stall class is which)

Temporary in-process probe (added to DummyPacingTest, run, then removed; output in
`probe-run4.log`, r2 log folder) drove the real Dummy render thread of the test engine,
reading `LatePeriodLog` deltas and the render thread's `majflt` (`/proc/<tid>/stat` field 12)
over 3-8 s phases, stopped transport:

| phase | late delta | render-thread majflt delta | worst late mark |
|---|---|---|---|
| baseline idle 3 s, TS | 0 | +1 | - |
| 40 busy threads 8 s, TS | 0 | 0 | - |
| 40 busy threads 8 s, FIFO (set externally) | 0 | 0 | - |
| MADV_PAGEOUT of own process, TS, 4 s | 1 | +192 | took 35572 us vs 5804 us period |
| MADV_PAGEOUT, FIFO, 4 s | 1 | +229 | took 22501 us |
| MADV_PAGEOUT, TS again, 4 s | 1 | +232 | took 7605 us |

Two stall classes, separated by measurement:

1. **Scheduling/preemption** (Luna's stated cause for this cluster): at idle render sizes no
   late period reproduced in 8 s under 2x-core oversubscription at either policy, so this
   probe neither proves nor refutes preemption lates at playing render sizes. What is proven
   is the mechanism gap: the thread ran in SCHED_OTHER at default priority, fully exposed to
   every other session on a loaded sweep host; a realtime class removes it from that
   competition. That is the class this fix addresses.
2. **Major page faults** (the class gui-1203 measured and owns): every pageout phase produced
   exactly one late period regardless of scheduling policy, coinciding with ~200 render-thread
   major faults (swap-in of the evicted working set). No scheduling policy shortens swap-in
   latency, and under this host's `RLIMIT_MEMLOCK` of 8 MB (`ulimit -l` = 8192, same here)
   those pages cannot be pinned - gui-1203's report caveat stands verbatim. **Stated plainly:
   if the sweep host evicts the render thread's pages again, this symptom can still fire via
   class 2.** No claim is made that the sweep symptom is eliminated; the claim is that the
   scheduling-margin defect Luna named is actually fixed, measurably, in kernel state.

## Fix

`include/AudioDummy.h`:

- `startProcessingImpl()` keeps `start( QThread::HighPriority )` (round 1), comment updated.
- New `AudioDummy::raiseRenderThreadScheduling()`, called once from `run()` right after
  `lockCurrentThreadStack()` and before the paced loop (thread start only, never per period):
  on Linux it requests `SCHED_FIFO` at the middle of the realtime range
  (`sched_get_priority_min/max`), capped by `RLIMIT_RTPRIO` when finite; on refusal it tries
  `SCHED_RR` at the same priority; on refusal it leaves the timesharing class untouched.
  Non-Linux: no-op. No allocation, lock, wait or log added anywhere; the paced loop,
  absolute-deadline logic, loopback fixture and stack locking are unchanged.
- Registered in `tests/upstream-modifications.txt` (round-2 line, same commit).

Siblings checked: AudioAlsa (`src/core/audio/AudioAlsa.cpp:308`), AudioOss (`:214`),
AudioPulseAudio (`:83`) and AudioSndio (`:123`) start their QThreads at
`QThread::HighPriority` only, so the same round-1 ineffectiveness applies to them on Linux.
They are deliberately unchanged here: this finding is scoped to `include/AudioDummy.h:96`,
their threads block on hardware-clocked device IO rather than pacing by `sleep_until`, and a
per-backend realtime change needs its own validation. Follow-up proposal (evidence-backed,
not done): apply the same one-shot raise in those backends' `run()` entry points; the
`theRenderThreadReallyRunsFifo` pattern (kernel read-back) is the regression shape to copy.
`AudioEngineWorkerThread` threads are backend-independent (every backend shares them) and are
also unchanged; they inherit the main thread's class.

## Regression test

`tests/src/core/DummyPacingTest.cpp`:

- Round 1's `theRenderThreadStartsAtHighPriority` is preserved verbatim (assertions included).
- New Linux slot `theRenderThreadReallyRunsFifo`: stops the engine's device (never two render
  threads), starts a standalone `AudioDummy`, finds its tid by thread name in
  `/proc/self/task`, and polls `sched_getscheduler(tid)` - the kernel's effective policy,
  not any stored request - until it equals the expected class (bounded 400 x 5 ms
  synchronisation poll; the thread applies its policy as the first thing `run()` does).
  Expected class is branched on permission (`getrlimit(RLIMIT_RTPRIO)`): `SCHED_FIFO` where
  realtime priorities are permitted (this box: cur=99), `SCHED_OTHER` where they are not, so
  the test is honest on unprivileged CI and strict on the affected configuration. Asserted
  on first start and on a restart (device reconfiguration takes the same `run()` path), then
  the engine device is restarted.

Commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4.r2/logs`):

- Scheduling probe: `g++ ... sched_probe.cpp ... -lQt6Core` EXIT=0; `./sched_probe` EXIT=0
  (`sched_probe.log`): all Qt priorities TS/nice -4, direct FIFO/RR/setpriority errno 0.
- Attribution probe: temporary slot run via `./DummyPacingTest probeSchedulingAndFaults`
  EXIT=0 (`probe-run4.log`, table above); slot removed afterwards.
- RED (new test, round-1 product code): `cmake --build build --target DummyPacingTest -j4`
  EXIT=0 (`build-6.log`); `ctest -R DummyPacingTest --output-on-failure` from `build/tests`
  EXIT=8 (`test-1.log`): `theRenderThreadReallyRunsFifo Actual (seenFirst): 0 (SCHED_OTHER)
  Expected (expected): 1 (SCHED_FIFO)` - while the round-1 enum assertion passed, which is
  precisely the defect.
- GREEN: `cmake --build build --target DummyPacingTest zene -j4` EXIT=0 (`build-8.log`;
  `build-7.log` was a compile error in the first attempt, `rlimit` vs `rlim_t`, fixed);
  `ctest -R DummyPacingTest --output-on-failure` EXIT=0 (`test-2.log`).
- Siblings: build of RecordingLatencyTest/TrackSynthesisLoadTest/CpuDiagnosticsDialogTest
  EXIT=0 (`build-9.log`); `ctest -R 'RecordingLatencyTest|TrackSynthesisLoadTest|
  CpuDiagnosticsDialogTest'` EXIT=0, 3/3 (`test-3.log`).
- 4b revert proof (product files = `include/AudioDummy.h` only):
  `git diff -- include/AudioDummy.h > .../logs/fix.patch` EXIT=0;
  `git apply -R fix.patch` EXIT=0; rebuild EXIT=0 (`build-10-reverted.log`);
  `ctest -R DummyPacingTest` EXIT=8 (`test-4-reverted.log`, Actual 0 vs Expected 1);
  `git apply fix.patch` EXIT=0; rebuild `DummyPacingTest zene` EXIT=0
  (`build-11-reapplied.log`); `ctest -R DummyPacingTest` EXIT=0 (`test-5-reapplied.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` EXIT=0 (`feature-check-1.log`): 8/8 PASS.

## Self-check

- "The regression FAILS without the fix and PASSES with it (exit codes)?" Yes, twice over:
  initial RED EXIT=8 (`test-1.log`) and the 4b cycle EXIT=8 without / EXIT=0 with
  (`test-4-reverted.log`, `test-5-reapplied.log`). The failing assertion reads kernel state
  (`sched_getscheduler`), so it cannot pass on the strength of a stored request.
- "Deterministic - no wall-clock timing, sleeps or races (name the seam)?" The seam is the
  kernel state of one named thread (`/proc/self/task/*/comm` -> `sched_getscheduler(tid)`),
  reached by a bounded condition poll (the policy is applied as `run()`'s first action; the
  poll waits for a state, it does not assert a duration). No timing threshold is asserted.
  Permission is probed via `getrlimit(RLIMIT_RTPRIO)`, not assumed.
- "Fix at the cause, every caller/sibling checked?" The cause named by the finding is the
  render thread's scheduling margin; measured here that the Qt request leaves Linux
  scheduling unchanged, so the fix changes the effective class in the render thread itself.
  All QThread backends audited (see Siblings): Alsa/Oss/Pulse/Sndio share the ineffective
  request and are proposed as a follow-up, deliberately unchanged in this scoped fix;
  library-callback backends (JACK/PortAudio/SDL/SoundIo) have no such start; restart path
  asserted in the test. The pageout/fault stall class is measured, reported above, and
  belongs to gui-1203's memlock policy plus host configuration - not hidden.
- "No collateral damage?" No project/data format touched; no new limits (the FIFO attempt
  falls back silently where unpermitted, and is capped by the host's own RLIMIT_RTPRIO);
  pacing loop unchanged; `zene` rebuilt EXIT=0; RecordingLatency/TrackSynthesisLoad/
  CpuDiagnosticsDialog tests pass EXIT=0. Classic risk of a FIFO thread (starving the box if
  it ever spun) is bounded by the existing loop: it `sleep_until`s whenever it is ahead of
  its deadline and resets the deadline after a >250 ms stall.
- "ALREADY-FIXED/FALSE-POSITIVE code evidence?" Not applicable - verdict is FIXED (round 2).
  Round 1's overclaim is retracted above with probe evidence.
- "Realtime/undo/commands?" The raise runs once at thread creation, before the loop; nothing
  per-period was added (no allocation, lock, wait or log). No control command added; undo
  untouched.
- "Gates?" `feature_check.py` EXIT=0, 8/8 PASS (`feature-check-1.log`).
- "GUI screenshot?" Not applicable: no `src/gui` file changed; the diagnostics window was the
  reporting surface, not a changed entry point.
- "State-sequence for AudioEngine* files?" Not applicable: `src/core/AudioEngine*` was not
  changed (the changed product file is `include/AudioDummy.h`). The test does drive
  stop/start/stop/start of a device thread.
- "Races?" The test stops the engine device before starting its own Dummy and restarts it
  after; `stopProcessing()` joins the thread before any restart. The product change touches
  only the render thread's own scheduling attributes at its start; no shared state added.

## Other findings

- The four sibling QThread backends (Alsa/Oss/PulseAudio/Sndio) have the same
  effective-scheduling gap on Linux as round 1 demonstrated for Dummy. Proposed follow-up:
  reuse the raise-once pattern in their `run()` entry points with per-backend validation
  (not done here; see Siblings above).
- The pageout/fault stall class (1 late per forced pageout at any policy, ~200 major faults)
  remains reachable on hosts whose RLIMIT_MEMLOCK cannot pin the working set; raising the
  sweep user's memlock limit (as gui-1203's report already recommended) is the host-side fix.
