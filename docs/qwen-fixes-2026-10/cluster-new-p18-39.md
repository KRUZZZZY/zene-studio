FIXED

# Cluster new-p18-39: layer mute, solo and level did not reach routed extra outputs

## Verdict: REAL

`InstrumentLayers::publishMix` (`src/core/InstrumentLayers.cpp:398-409`) writes a layer's mute/solo/level as `AudioBusHandle::setGain` on that layer's track. Only the track's main audio bus reads that gain (`AudioBusHandle::applyVolumeAndPanning`). The routed extra output buses are delivered by the instrument hosts straight to the mixer through `InstrumentOutputBuses::deliver` -> `send` -> `Mixer::mixToChannel` (`src/core/InstrumentOutputBuses.cpp`). The hosts passed only `track->isMuted()` (`plugins/Vst3Instrument/Vst3Instrument.cpp:433`, `plugins/ClapInstrument/ClapInstrument.cpp:354`, `plugins/Lv2Instrument/Lv2Instrument.cpp:261,270`). A layer silenced by mute, or by another layer's solo, therefore kept sounding on its routed aux buses, and its level was ignored.

## Fix

- `include/InstrumentOutputBuses.h`, `src/core/InstrumentOutputBuses.cpp`: `deliver` and `send` take `float gain` in place of `bool muted`. A gain of 0 or less (or NaN) is silent: nothing is mixed and the delay line advances with silence, exactly as the old muted path. Otherwise the block is scaled after the delay line, just before `mixToChannel`; gain 1 is skipped, so unlayered tracks stay bit-identical. New `static trackGain(InstrumentTrack*)`: 0 when the track is muted, else `audioBusHandle()->gain()` (the value `publishMix` stores); 1 for no track.
- The three hosts (VST3, CLAP, LV2 - the LV2 one is a sibling caller of `send`) now pass `InstrumentOutputBuses::trackGain(instrumentTrack())`.
- Audio thread: `trackGain` is two loads, the scale is a loop over the prepared block; no allocation, lock, wait or logging. No control command was added, and saved data is unchanged (the mix is still stored by `InstrumentLayers`).

## Regression test

`InstrumentRoutingTest::outputBusesFollowTheLayerMix` (`tests/src/core/InstrumentRoutingTest.cpp`, defined there because `InstrumentRoutingTestParts1.h` is at the file-length ratchet). Through `InstrumentLayers::setMix(0, muted)` on a real instrument track it reads the track's bus gain, delivers a routed bus with it, and checks that nothing reaches the mixer channel while muted, the signal arrives unmuted, and half level halves it. The existing `outputBusesRouteAndDeliver`, `outputBusReroutedDelayLineStartsEmpty` calls were changed from `true/false` to `0.0f/1.0f` (the same meaning under the new parameter).

The test is written to compile against the pre-fix signature (a float converts to the old `bool`), so the red run fails on behaviour.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (product diff reversed) | `cmake --build build --target zene InstrumentRoutingTest -j4 > logs/build-red-final.log` | 0 |
| RED run | `build/tests/InstrumentRoutingTest outputBusesFollowTheLayerMix > logs/test-red-final.log` | 1 (`'!channel->m_hasInput' returned FALSE` at `InstrumentRoutingTest.cpp:349`) |
| RED ctest | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > logs/test-red-final-ctest.log` | 8 (24 passed, 2 failed: the new case, and `outputBusesRouteAndDeliver` whose argument edit means "not muted" on the old signature) |
| GREEN build (patch re-applied) | `cmake --build build --target zene InstrumentRoutingTest vst3instrument clapinstrument lv2instrument -j4 > logs/build-green-final.log` | 0 |
| GREEN run | `build/tests/InstrumentRoutingTest outputBusesFollowTheLayerMix > logs/test-green-final.log` | 0 |
| GREEN ctest | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure > logs/test-green-final-ctest.log` | 0 (100% passed) |
| Product patch | `git diff -- <5 product files> > logs/fix.patch && git apply -R logs/fix.patch`; later `git apply logs/fix.patch` | 0 / 0 |
| Family | `ctest -R "InstrumentRouting\|Vst3Instrument\|ClapInstrument\|Lv2Instrument\|InstrumentLayer\|InstrumentLatency\|ControlPluginBuses\|InstrumentSetupUi"` (`logs/test-green-3.log`, before the test moved files; code unchanged) | 0 (11 of 11 passed) |
| Gates | `feature_check.py <worktree> > logs/gates-2.log` | 0, RESULT: PASS (all eight rows PASS) |

(`logs` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-39.r1/logs`.)

## Not covered by a test

The one-line `trackGain(instrumentTrack())` glue in the VST3, CLAP and LV2 hosts is verified by build only (those three targets built, EXIT 0); a test of it would need the new helper and would not compile against the pre-fix code. The test drives the same `setMix` -> bus gain -> `deliver` chain. Solo and a nonzero level on an added layer are not driven through `setMix`: adding a layer needs a loadable instrument; level is checked as a gain of 0.5 on `deliver`. TSan does not run on this box: the gain is a relaxed `std::atomic<float>` read once per period, as the main bus already does, so there is no new shared state.

## Other findings

- `InstrumentRoutingTestParts1.h` is over the 500-line limit at the base (579 lines); not touched beyond four argument edits.

Delegation: Haiku ran the builds and test runs (green, red, final red, final green) and the plugin and family builds, and reported exit codes and failure lines; I checked the red/green results against the logs and wrote all product code, the test, and this report myself.
