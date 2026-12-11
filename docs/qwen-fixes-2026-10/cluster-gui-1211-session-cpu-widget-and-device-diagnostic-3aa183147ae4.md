FIXED

# gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4: "Dummy playback missed two render deadlines"

## Verdict

REAL, and fixed. The Dummy backend was the only QThread-based audio backend that started its
render thread at the host's inherited/default priority. On a loaded host that starved the
sleeping render thread past its period, and the engine recorded a late period for a render
whose actual work was a small fraction of the period.

## Evidence

- The sweep's `perf.jsonl` (`m0-train-63/chunk-13`) records the engine's `late` counter
  (the `LatePeriodLog`, `include/RenderDiagnostics.h:102-137`) stepping 0->1 and 1->2 during
  `c-cpu-overload-diagnostics` playback at engine_cpu 9% and 2%. A late period is recorded by
  `AudioEngine::noteLatePeriod()` (`src/core/AudioEngine.cpp:1140-1149`) only when the measured
  period duration exceeds the period length (`m_profiler.lastPeriodMicros()` vs
  `1000000 * framesPerPeriod / rate`). The finding's 12.19 ms and 6.20 ms against a 5.80 ms
  period therefore measure wall time of one render period, which includes any scheduling
  delay that hit the render thread while it ran or while it woke from `sleep_until`.
- Every other QThread audio backend starts at high priority:
  `src/core/audio/AudioAlsa.cpp:308` `start(QThread::HighPriority)`,
  `src/core/audio/AudioOss.cpp:214`, `src/core/audio/AudioPulseAudio.cpp:83`,
  `src/core/audio/AudioSndio.cpp:123`, all `start(QThread::HighPriority)`.
  The offline `ProjectRenderer` does the same (`src/core/ProjectRenderer.cpp:275-279`).
- `include/AudioDummy.h:94-97` (before this fix) was the outlier: plain `start();`, i.e.
  `QThread::InheritPriority` on Qt 6 (verified by a scratch probe this session:
  default-priority thread reported `priority()=7`, a `HighPriority` thread reported `4`;
  logs `prio_probe_build.log`, program `prio_probe.cpp` in the run log folder).
- The Dummy pacing loop itself (`include/AudioDummy.h:104-126`) already paces against an
  absolute deadline and pays overshoot back; the missing piece was that the thread doing the
  sleeping was scheduled like any ordinary thread, so on a busy host its wakeup/render could
  be delayed past the deadline. (`lockCurrentThreadStack()` at `include/AudioDummy.h:107`,
  from gui-1203, already covers the page-fault side; this fix covers the scheduling side.)

## Fix

`include/AudioDummy.h`, `AudioDummy::startProcessingImpl()`: `start();` ->
`start( QThread::HighPriority );`, with a comment naming the gui-1211 evidence. One line of
behaviour, no new allocation/lock/log on the audio thread (the priority is chosen when the
thread is created, off the render loop), no control command added, no other behaviour changed.
Registered in `tests/upstream-modifications.txt` (same commit).

Siblings checked: AudioAlsa/AudioOss/AudioPulseAudio/AudioSndio already use HighPriority;
AudioJack/AudioPortAudio/AudioSdl/AudioSoundIo run on their library's callback thread, not a
QThread started here; `AudioEngineWorkerThread` threads are backend-independent and unchanged
(they inherit whatever the main thread runs at, for every backend). `ProjectRenderer` already
starts high. No other caller of `AudioDummy::startProcessingImpl` exists beyond
`AudioDevice::startProcessing()` (`src/core/audio/AudioDevice.cpp:127-135`), so every start and
restart (device reconfiguration goes through the same path) gets the priority.

## Regression test

`tests/src/core/DummyPacingTest.cpp::theRenderThreadStartsAtHighPriority` (existing test file
for this area; `DummyPacingTest` was already registered in `tests/CMakeLists.txt:1017`).
Deterministic, no wall-clock racing: `QThread::priority()` reports the requested scheduling
priority of the started thread. The test stops the engine's own device (two render threads
must never drive the engine), starts a standalone `AudioDummy`, asserts
`priority() == QThread::HighPriority`, stops and restarts it (reconfiguration path) and
asserts again, then restarts the engine device.

Test matrix: normal start (asserted), restart/reconfiguration (asserted), engine-device
interaction (engine device stopped during the check, restarted after; the other two tests in
the file still pass), audio-thread constraints (fix touches only thread creation; nothing
added to `run()`), platforms (`QThread::HighPriority` is portable Qt 5/6 API, the same call
the four sibling backends make unconditionally).

Commands (all output in the run log folder
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-cpu-widget-and-device-diagnostic-3aa183147ae4.r1/logs`):

- RED (test added, no fix): `cmake --build build --target DummyPacingTest -j4` EXIT=0
  (`build-1.log`); `ctest -R DummyPacingTest --output-on-failure` from `build/tests` EXIT=8
  (`test-1.log`): `FAIL! theRenderThreadStartsAtHighPriority Actual (firstRun): 7 Expected
  (QThread::HighPriority): 4`.
- GREEN: `cmake --build build --target DummyPacingTest zene -j4` EXIT=0 (`build-2.log`);
  `ctest -R DummyPacingTest --output-on-failure` EXIT=0 (`test-2.log`).
- Siblings: `cmake --build build --target RecordingLatencyTest TrackSynthesisLoadTest
  CpuDiagnosticsDialogTest -j4` EXIT=0 (`build-3.log`); `ctest -R
  'RecordingLatencyTest|TrackSynthesisLoadTest|CpuDiagnosticsDialogTest'
  --output-on-failure` EXIT=0, 3/3 passed (`test-3.log`).
- Revert proof (4b): `git diff -- include/AudioDummy.h > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-4-reverted.log`);
  `ctest -R DummyPacingTest` EXIT=8 (`test-4-reverted.log`, same Actual 7 vs Expected 4);
  `git apply .../logs/fix.patch` EXIT=0; rebuild `DummyPacingTest zene` EXIT=0
  (`build-5-reapplied.log`); `ctest -R DummyPacingTest` EXIT=0 (`test-5-reapplied.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
  <worktree>` EXIT=0 (`feature-check-1.log`): all 8 gates PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length).

Not claimed: that this eliminates every possible late period on a loaded host. A render thread
at `QThread::HighPriority` is favoured but still preemptible (it is not SCHED_FIFO realtime);
if the render work itself or a major page fault exceeds the period, a late period is still
recorded - correctly. The claim is the narrower one the code supports: the Dummy thread no
longer runs at the same priority as every background thread, matching all sibling backends.

## Self-check

- "Is the verdict backed by code evidence?" Yes: `include/AudioDummy.h:94-97` (plain `start()`)
  vs `src/core/audio/AudioAlsa.cpp:308`, `AudioOss.cpp:214`, `AudioPulseAudio.cpp:83`,
  `AudioSndio.cpp:123` (all `start(QThread::HighPriority)`); late-period definition at
  `src/core/AudioEngine.cpp:1140-1149` and `include/RenderDiagnostics.h:95-101`.
- "Does the test fail without the fix and pass with it?" Yes, proven twice: initial RED
  EXIT=8 (`test-1.log`), and the 4b revert/reapply cycle (EXIT=8 in `test-4-reverted.log`,
  EXIT=0 in `test-5-reapplied.log`). No sleeps or wall-clock thresholds in the new test; it
  reads `QThread::priority()` of the running thread.
- "Any caller/sibling missed?" All QThread audio backends checked (see Fix above); library
  callback backends (JACK/PortAudio/SDL/SoundIo) have no QThread start to change; restart path
  asserted in the test.
- "Collateral damage?" No project/data format touched; no new limits or checks; pacing loop,
  loopback fixture and stack locking in `run()` untouched. `zene` rebuilt (EXIT=0) and
  `RecordingLatencyTest`, `TrackSynthesisLoadTest`, `CpuDiagnosticsDialogTest` pass.
- "Realtime/undo/commands?" Nothing new on the audio thread: the change is a thread-creation
  argument. No allocation, lock, wait or log added anywhere in `run()`. No control command
  added; undo untouched.
- "Gates?" `feature_check.py` EXIT=0, 8/8 PASS (`feature-check-1.log`).
- "GUI screenshot?" Not applicable: no `src/gui` file changed. The CPU diagnostics window was
  the reporting surface, not the changed entry point; nothing in it changed.
- "State-sequence (AudioEngine* files)?" Not applicable: `src/core/AudioEngine*` was not
  changed; `include/AudioDummy.h` and one test file were. The test does drive
  stop/start/stop/start of a device thread, recorded in `test-2.log` output.
- "Races?" The test stops the engine device before starting its own Dummy and restarts it
  after, so exactly one render thread drives the engine at a time; `stopProcessing()` joins the
  thread (`src/core/audio/AudioDevice.cpp:158-169`) before the next start. No new shared state.

## Other findings

None.
