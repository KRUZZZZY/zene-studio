FIXED

# Cluster new-p8-78 — hardware input state reports the stereo bus available for every backend

## Verdict: REAL, fixed

## Evidence

- `src/core/ControlHardwareIoSupport.cpp:47-54` (before): `inputStatus()` returned
  `stereo_bus` for **every** destination when no capture device was open, and
  `destinationJson()` (`:88`) marked that status `available: true`. Its own comment
  (`:51-52`) said only a backend that feeds the bus (the Dummy's loopback, say) fills it.
- `include/ControlHardwareIoSupport.h:83-84` (before) already documented a `"no_capture"`
  status for inputs ("when nothing captures") that the code never produced.
- Which backends feed the engine's stereo input bus, by grep of `publishCaptured` /
  `pushInputFrames` callers:
  - ALSA (`AudioAlsa.cpp:371,532,802`), JACK (`AudioJack.cpp:344-346,502`), PortAudio
    (`AudioPortAudio.cpp:105,262`) publish an open capture (`AudioInputPath::publishOpen`)
    when they deliver frames — `device.capture` is true, status was `ok`.
  - SDL feeds the bus through `publishCaptured` (`AudioSdl.cpp:197`) but never publishes
    capture state (cluster-5463's "Other findings"); with no published capture it was
    reported `stereo_bus` — correct outcome, accidental mechanism.
  - Dummy with `LMMS_DUMMY_LOOPBACK` feeds via `feedBack()` → `pushInputFrames`
    (`AudioEngine.cpp:2542,2587`); with the loopback off it never pushes — yet was
    reported `stereo_bus` / available.
  - PulseAudio, OSS, sndio, SoundIO never call `publishCaptured`/`pushInputFrames` at
    all, so their stereo bus is permanently silent — yet were reported `stereo_bus` /
    available. That is the bug: an input route (hardware-insert return) reported
    available that receives no signal.
- The truthful, backend-agnostic fact "the bus has been fed since the device start"
  already exists: `AudioEngine::inputStreamStarted()` (`include/AudioEngine.h:561`),
  set when a render drains input frames (`AudioEngine.cpp:952`), reset by every device
  start (`AudioDevice.cpp:130` → `resetInputStream()`). `render.realtime`'s refusal
  already reads exactly this predicate (`ControlCommandsRenderRealtime.cpp:121`).

## Fix

- `include/ControlHardwareIoSupport.h`: `DeviceChannels` gains `stereoBus` (default
  false) — no capture open, but frames were drained since the device start. The
  `destinationJson` contract comment now states the three input statuses.
- `src/core/ControlHardwareIoSupport.cpp`:
  - `deviceChannels()` sets `stereoBus = engine != nullptr && engine->inputStreamStarted()`.
  - `inputStatus()`: capture open → `ok`; no capture but bus fed → `stereo_bus`
    (available, as before); no capture and bus never fed → `no_capture` (available
    false). No backend name is consulted — whichever backend pushed the frames has
    fed the bus, and one that never pushes has not. SDL and the Dummy loopback keep
    their `stereo_bus`/available answer the moment frames flow; closed-capture
    ALSA/JACK/PortAudio keep `ok`.
- Siblings checked: every `destinationJson`/`deviceChannels()` caller
  (`ControlCommandsHardwareIo.cpp`, `ControlCommandsCueMix.cpp`,
  `ControlCommandsHardwareInsert.cpp`, `ControlCommandsRenderRealtime.cpp`) gets the
  same struct; no other constructor exists. `offlineHardwareInsertsJson()` does not use
  `destinationJson`. `render.realtime`'s pre-check makes its message consistent:
  a never-fed bus now refuses with the return's `no_capture` status named instead of
  passing the per-insert check. No new control command; no audio-thread change
  (the flag is one relaxed atomic load on the control thread).

## Regression test

`HardwareIoTest::anInputReturnIsAvailableOnlyWhenTheStereoBusIsFed`
(`tests/src/core/HardwareIoTest.cpp` declaration, body in the new
`tests/src/core/HardwareIoTestParts3.h`). The parts file was split out because
`HardwareIoTestParts2.h` reached 504 lines with the case appended (file-length gate);
`Parts3.h` is registered in `tests/fork-sources.txt` and `tests/all-sources.txt`.

States driven, in order (deterministic, no clock/sleep/thread):
1. `resetInputStream()` (what a device start does) → `mixer.hardware_insert` return
   1/2 must be `no_capture`, `available == false`.
2. `pushInputFrames()` + `renderNextPeriod()` (the Dummy loopback's path) →
   `inputStreamStarted()` true → return must be `stereo_bus`, `available == true`.
Each half undoes its insert, leaving the mixer as found.

## Commands (EXIT codes copied from this session's logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target HardwareIoTest -j4 > logs/build-1-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^HardwareIoTest$' --output-on-failure > logs/test-1-red.log` | 8 (44 passed, 1 failed: actual `stereo_bus`, expected `no_capture`, `HardwareIoTestParts2.h(576)`) |
| GREEN build | `cmake --build build --target zene HardwareIoTest -j4 > logs/build-2-green.log` | 0 |
| GREEN run | `ctest -R '^HardwareIoTest$' ... > logs/test-2-green.log` | 0 |
| Family (built) | `cmake --build build --target RecordingInputPathTest CapturePublisherTest AudioAlsaCaptureErrorTest AudioPortAudioInputPathTest -j4 > logs/build-3-family.log`; `ctest -R '...' > logs/test-3-family2.log` | 0 (4/4 passed) |
| Family (socket) | `ctest -R 'HardwareIo\|CapturePublisher\|...' > logs/test-2-family.log` | 8 — 4 `Not Run` (binaries not yet built in this tree; built and passed above), `HardwareIoTest`, `ControlHardwareIo`, `ControlRealtimeExport` passed |
| 4b make patch | `git diff -- src/core/ControlHardwareIoSupport.cpp include/ControlHardwareIoSupport.h > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild + run (no fix) | `cmake --build build --target HardwareIoTest -j4 > logs/build-4-revert.log`; `ctest -R '^HardwareIoTest$' > logs/test-4-revert.log` | build 0, test 8 (same single failure) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild + run (fix) | `cmake --build build --target zene HardwareIoTest -j4 > logs/build-5-reapply.log`; `ctest ... > logs/test-5-reapply.log` | build 0, test 0 |
| Parts3 split rebuild + run | `cmake --build build --target HardwareIoTest -j4 > logs/build-6-parts3.log`; `ctest ... > logs/test-6-parts3.log` | build 0, test 0 |
| Gates 1 | `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT` | 1 (file-length FAIL: `HardwareIoTestParts2.h` 504 lines — the case moved to `Parts3.h`) |
| Gates 2 | same, `logs/gates-2.log` | 1 (fork-sources/all-sources-reproduce FAIL: `all-sources.txt` derives from `git ls-files`, so the new file was `git add`ed and re-derived) |
| Gates 3 | same, `logs/gates-3.log` | 0, RESULT: PASS (8 PASS) |

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-78.r1/logs/`.

## Self-check

- **Fails without the fix, passes with it**: RED `logs/test-1-red.log` EXIT=8 and the
  4b revert `logs/test-4-revert.log` EXIT=8 — both with the single failure
  `Actual "stereo_bus", Expected "no_capture"` at the new case, all 44 other cases
  passing. GREEN `logs/test-5-reapply.log` EXIT=0 after `git apply logs/fix.patch`
  (apply EXIT=0; revert was `git apply -R` EXIT=0).
- **Deterministic**: no wall-clock, sleep or thread. The seam is
  `AudioEngine::resetInputStream()` (what every device start calls,
  `AudioDevice.cpp:130`) plus one `pushInputFrames()` + `renderNextPeriod()` — the
  exact loopback path `AudioDummy::feedBack()` takes — with injected frames.
- **Cause and siblings**: the cause is `inputStatus()` treating "no capture open" as
  "the stereo bus feeds this". Checked every caller of `destinationJson` /
  `deviceChannels()` (hardware I/O, cue mix, hardware insert, render.realtime) and
  every backend's capture behaviour (see Evidence). `render.realtime`'s refusal now
  names the same `no_capture` the replies report. SDL's un-published capture keeps
  working: once its callback pushes frames and a period renders them, `stereoBus`
  is true (this is also already SDL's behaviour today via the unconditional branch).
- **No collateral damage**: no saved format, config key or project state changes;
  `DeviceChannels` is a reply-side struct. Old projects load identically; routing a
  return that receives nothing is still accepted (only its reported status/available
  changes, which is the bug). Output-side statuses (`ok`/`none`/`beyond_device`/
  `stereo_backend`) are untouched. The Dummy loopback e2e drivers
  (`ControlHardwareIo`, `ControlRealtimeExport`) still pass.
- **ALREADY-FIXED / FALSE-POSITIVE**: n/a — verdict is FIXED on a REAL defect.
- **Gates**: `logs/gates-3.log` EXIT=0, RESULT: PASS (8 PASS) — fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length. Two intermediate FAILs (gates-1/2) were the
  Parts2 length and the un-tracked new path; both fixed by the Parts3 split and
  `git add` + re-derivation, not by any gate edit.
- **Realtime/undo**: no new control command; no allocation/lock/log on any
  audio-thread path (one relaxed atomic read on the control thread). The test's
  insert changes undo in one step each, as before.
- Local TSan does not run on this box; the design adds no shared state — it reads an
  existing atomic (`m_inputStreamStarted`) whose writer/reader pairing already exists.

## Other findings

- `AudioSdl` still does not publish its capture state to `AudioInputPath`
  (`AudioSdl.cpp:111` sets `m_supportsCapture`; no `publishOpen`/`publishUnavailable` —
  already noted in `docs/qwen-fixes-2026-10/cluster-5463.md`). Out of scope here; SDL's
  fed-bus answer is correct after this fix, but `record.*` still cannot see its capture
  width. Noted, not fixed.
