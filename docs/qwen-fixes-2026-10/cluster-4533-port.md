FIXED

# Cluster 4533 (port): VST3 state-restore failures are ignored

## Decision

**REAL**, in the remaining half of the finding.

The finding has two parts:

1. *"`loadSettings()` ignores the `bool` returned by `loadState()`"* — no longer true on this
   branch. Both VST3 load paths already keep the result, log a `qWarning` and fall back to the
   host's saved parameter values: `plugins/Vst3Effect/Vst3EffectControls.cpp:146-162` and
   `plugins/Vst3Instrument/Vst3Instrument.cpp:506-522`; the shared restore is
   `plugins/Vst3Effect/Vst3Parameter.cpp:60-79` and `HostedPlugin::loadState()` returns `false` on a
   refused state (`plugins/Vst3Effect/Vst3Host.cpp:409-449`).
2. *"The user gets no indication that the saved state was rejected"* — true before this fix. The
   only report was `qWarning` to the process log, not the project's load report, which is the
   channel this codebase uses for load losses: `Song::collectError()` (`include/Song.h:191-194`),
   shown to the user and returned by headless `project.open`. The siblings already report there:

   - LV2: `src/core/lv2/Lv2ControlBase.cpp:241-264` (`reportStateRestoreFailure()`) reports a
     refused `<lv2state>` payload, naming the plug-in.
   - Convolution reverb: `plugins/ConvolutionReverb/ConvolutionReverb.cpp:188-192` reports a saved
     impulse response it cannot load through `Song::collectError()` from its `loadSettings()`.

   A refused VST3 chunk loses everything it carried outside the writable parameter values (loaded
   sample, filter mode, preset index), and only a log line said so.

`HostedPlugin::loadState()` has exactly two product callers: `Vst3EffectControls::loadSettings()`
and `Vst3Instrument::loadSettings()`. Both are fixed here with the same message.

## Fix

- `plugins/Vst3Effect/Vst3EffectControls.cpp:147-158` — when `loadState()` returns `false` (the
  same condition the existing `qWarning` uses, so absent/empty chunks stay quiet), report
  `"VST3 plug-in %1: its saved state could not be restored, so only the saved parameter values
  were applied."` through `Song::collectError()`, naming `HostedPlugin::className()`. Includes
  `Engine.h` and `Song.h` added at `:30-31`.
- `plugins/Vst3Instrument/Vst3Instrument.cpp:507-518` — the same report from the instrument
  sibling path, naming `m_plugin.className()`.

No header changed, no new file, no new command, no undo change. `loadSettings()` runs on the
GUI/control thread during project/device-state load; no render path was touched.

## Test matrix

| Path | Coverage / result |
| --- | --- |
| Normal: valid chunk restore, no loss | Existing `Vst3EffectIntegrationTest::testStateRoundTripThroughMmp` and `Vst3InstrumentIntegrationTest::testStateSurvivesTheProjectFile` pass in the `Vst3` family run (`test-5-family.log`). |
| Failure: plug-in refuses saved state | New `testARefusedStateIsReportedOnProjectLoad` in both files: effect gets a 1-byte `<componentstate>` (shorter than the `uint32` the SDK sample's `setState()` reads first); instrument gets bytes that are not its magic (`readState()` returns `kResultFalse`). Asserts `Song::hasErrors()`, summary names the plug-in, parameter fallback still applied (effect Gain 0.3; instrument Level 0.75). |
| Absent chunks not misreported | Second half of both new tests removes `<componentstate>`/`<controllerstate>` after save, clears errors, loads, asserts `!Song::hasErrors()`. |
| Exhaustion / reconfiguration | No limit added; failed-load reporting is on the project-load path only. `prepare()`/`reprepare()` and retry budget are untouched. |
| Audio thread | No audio-path change; `collectError()` allocates on the control thread only, like the existing LV2 and convolution-reverb load paths. |
| Platforms / build | Only existing Qt 5/6-compatible APIs (`QString`, `tr`, `Song::collectError`) and existing headers; built and tested on Linux/Qt6 here; MSVC/Qt5/macOS not run. |

## Commands and exit codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4533-port.r2/logs`.
`build/` is the configured build tree; ctest runs from `build/tests`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (tests only, product unchanged) | `cmake --build build --target Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest -j4` | `build-1-red.log` | 0 |
| RED test | `ctest -R '^(Vst3EffectIntegrationTest\|Vst3InstrumentIntegrationTest)$' --output-on-failure` | `test-1-red.log` | **8** (2/2 targets fail; both new cases fail `song->hasErrors()` false) |
| GREEN build | `cmake --build build --target zene vst3effect vst3instrument Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest -j4` | `build-2-green.log` | 0 |
| GREEN test | `ctest -R '^(Vst3EffectIntegrationTest\|Vst3InstrumentIntegrationTest)$' --output-on-failure` | `test-2-green.log` | 0 (2/2 pass) |
| 4b patch | `git diff -- plugins/Vst3Effect/Vst3EffectControls.cpp plugins/Vst3Instrument/Vst3Instrument.cpp > .../logs/fix.patch` | `fix.patch` | 0 |
| 4b reverse | `git apply -R .../logs/fix.patch` | — | 0 |
| 4b build reverted | same build as GREEN | `build-3-reverted.log` | 0 |
| 4b test reverted | same ctest as GREEN | `test-3-reverted.log` | **8** (2/2 fail) |
| 4b restore | `git apply .../logs/fix.patch` | — | 0 |
| 4b build restored | same build as GREEN | `build-4-restored.log` | 0 |
| 4b test restored | same ctest as GREEN | `test-4-restored.log` | 0 (2/2 pass) |
| Family build | `cmake --build build --target Vst3BusMapTest Vst3HostTest Vst3ChunkProbeTest Vst3EditorTest Vst3InstrumentTest Vst3InstrumentFixtureProbe -j4` | `build-5-family.log` | 0 |
| Family test | `ctest -R 'Vst3' --output-on-failure` | `test-5-family.log` | 0 (8/8 pass) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4533-port` | `gates-1.log` | 0 (`RESULT: PASS`, 8/8 gates) |

The RED run proves the test reaches the reported behaviour: in `test-1-red.log`,
`Vst3InstrumentIntegrationTest::testARefusedStateIsReportedOnProjectLoad` logs the existing
`VST3: instrument state chunks could not be restored; applying parameter fallback` warning and
fails `FAIL! ... 'song->hasErrors()' returned FALSE. (a state the plug-in refused loaded with no
report to the user (cluster 4533))`; the effect case fails the same assertion, and the reverted
run fails both again (`test-3-reverted.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `git apply -R .../fix.patch` EXIT=0, rebuild `build-3-reverted.log` EXIT=0, ctest
  `test-3-reverted.log` EXIT=8 (`0% tests passed, 2 tests failed out of 2`). `git apply
  .../logs/fix.patch` EXIT=0, rebuild `build-4-restored.log` EXIT=0, ctest `test-4-restored.log`
  EXIT=0 (`100% tests passed out of 2`). Initial RED before the product edit was also EXIT=8
  (`test-1-red.log`), initial GREEN EXIT=0 (`test-2-green.log`).
- **Deterministic: no wall-clock timing, sleeps or races.** The failure is injected through the
  saved document only: one byte in the effect's `<componentstate>` (the SDK `again` sample's
  `setState()` reads a `uint32` first and returns `kResultFalse`) and a non-magic byte string for
  the instrument fixture (`readState()`/`setState()`). No `qWait`, timer, event-loop spin or
  thread: the load path is called directly and its effect on `Song::errors()` read immediately.
- **Fix at the cause and complete: every caller and sibling checked.** `HostedPlugin::loadState()`
  has exactly two product callers — `plugins/Vst3Effect/Vst3EffectControls.cpp:146` and
  `plugins/Vst3Instrument/Vst3Instrument.cpp:506` — and both now report through the same channel
  with the same message. Siblings checked: LV2 `Lv2ControlBase.cpp:241-264` and convolution reverb
  `ConvolutionReverb.cpp:188-192` already use `Song::collectError()`; VST2 reports through its own
  path. The `bool` was the only output of `loadState()`; parameter fallback and `qWarning` are
  unchanged.
- **No collateral damage: old projects and saved data still load as before; no limit added.** The
  report is gated on exactly `!stateRestored`, the same condition as the existing warning, so a
  successful load, an empty `<componentstate>`, and a project saved with no chunks stay quiet —
  asserted in the second half of both new tests and consistent with the existing fallback and
  round-trip tests. Old `.mmp` files with chunks and `<parameters>` load identically plus a
  diagnostic only when the plug-in refuses a chunk. The parameter values restored are unchanged
  (Gain 0.3 and Level 0.75 asserted). No new limit or rejection check was added. The whole `Vst3`
  ctest family passes 8/8 (`test-5-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — verdict is FIXED. The half that
  was already fixed is cited above at `Vst3EffectControls.cpp:146-162` and
  `Vst3Instrument.cpp:506-522`; the missing user-visible report before this change was the
  absence of any `Song::collectError()` call under `if (!stateRestored)`, while the intended
  contract is shown by `src/core/lv2/Lv2ControlBase.cpp:241-264`.

## Other findings

- `Song::collectError()` is the only project-load report channel; a report raised outside a
  project load (device-state or preset load over control) remains until the next load clears it.
  The LV2 and convolution-reverb paths already behave that way; not changed here.
- `Vst3Instrument.cpp` and `Vst3EffectControls.cpp` duplicate their save/load code; a shared
  helper would be a refactor outside this fix.
