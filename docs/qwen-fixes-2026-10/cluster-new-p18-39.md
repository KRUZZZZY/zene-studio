FIXED

# Cluster new-p18-39: layer mute, solo and level did not reach routed extra outputs

## Verdict: REAL

`InstrumentLayers::publishMix` (`src/core/InstrumentLayers.cpp:398-409`) writes a layer's mute/solo/level as `AudioBusHandle::setGain` on that layer's track. Only the track's main audio bus reads that gain (`AudioBusHandle::applyVolumeAndPanning`). The routed extra output buses are delivered by the instrument hosts straight to the mixer through `InstrumentOutputBuses::deliver` -> `send` -> `Mixer::mixToChannel` (`src/core/InstrumentOutputBuses.cpp`). At the base the hosts passed only `track->isMuted()` (`plugins/Vst3Instrument/Vst3Instrument.cpp:433`, `plugins/ClapInstrument/ClapInstrument.cpp:354`, `plugins/Lv2Instrument/Lv2Instrument.cpp:261,270`). A layer silenced by mute, or by another layer's solo, therefore kept sounding on its routed aux buses, and its level was ignored.

## Fix (commit 59c06894)

- `include/InstrumentOutputBuses.h`, `src/core/InstrumentOutputBuses.cpp`: `deliver` and `send` take `float gain` in place of `bool muted`. A gain of 0 or less (or NaN) is silent: nothing is mixed and the delay line advances with silence, exactly as the old muted path. Otherwise the block is scaled after the delay line, just before `mixToChannel`; gain 1 skips the scaling, so tracks without layers stay bit-identical. New `static trackGain(InstrumentTrack*)`: 0 when the track is muted, else `audioBusHandle()->gain()` (the value `publishMix` stores); 1 for no track.
- The three hosts (VST3, CLAP, LV2) pass `InstrumentOutputBuses::trackGain(instrumentTrack())`.
- Audio thread: `trackGain` is two loads, the scale is a loop over the prepared block; no allocation, lock, wait or logging. No control command was added, and saved data is unchanged (the mix is still stored by `InstrumentLayers`).

## Regression test (round 2: drives the real host)

Round 1's test called `deliver` directly and failed on the reversed Boolean conversion. It is kept as a unit check of the gain parameter (`InstrumentRoutingTest::outputBusesFollowTheLayerMix`), but it is not the regression.

The regression is `LayerRoutedBusMixTest::routedOutputBusFollowsTheLayerMix` (new file `tests/src/core/LayerRoutedBusMixTest.cpp`, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`; it is a new file because `InstrumentLatencyPdcTest.cpp` would have gone over the file-length ratchet). It uses the CLAP fixture's multi-output class (`tests/data/clap-test-plugin/clap-test-instrument.c`: main port plus an Aux port at half level, one voice = 0.25), loaded through the real `ClapInstrument`. A track and one layer (added with `rack.layer_add`) each have their Aux bus routed to a mixer channel of their own. The layer mix is set only through `InstrumentLayers::setMix` (the call the control commands and the GUI make), the bar-long note is played through the song, and `AudioEngine::renderNextPeriod` runs the hosts' `processImpl` -> `deliver`. The channel's pre-fader peak (`m_livePeakLeft`, set by `MixerStrip::updateMeters` each period, exactly 0 for a silent channel) is the measurement. Cases, in order:

1. unity: both Aux channels read 0.125 (proves the fixture and the harness work);
2. layer 1 muted: layer 1's Aux 0, the track's Aux still 0.125;
3. layer 1 level 0.5: layer 1's Aux 0.0625;
4. layer 1 solo: the track's (layer 0's) Aux 0, layer 1's 0.125;
5. layer 0 muted (no solo): layer 0's Aux 0, layer 1's 0.125.

No timing, sleeps or threads: it renders a fixed number of periods. It is written against the call surface that exists at the base (`setMix`, `rack.layer_add`, `route`, the song), so with the product change reversed it still builds and fails on its value assertions, not on a missing symbol and not through any Boolean/float conversion.

Also fixed in `InstrumentLatencyPdcTest.cpp`: `theAlignmentPassAndTheRoutedBusAllocateNothing` called `buses->send(1, fpp, false)` (unmuted); with the float parameter that must be `1.0f` (unity), or the allocation probe would have measured the muted path. The four old `deliver` calls in `InstrumentRoutingTestParts1.h` were converted the same way (`true`->`0.0f`, `false`->`1.0f`).

| Step | Command | EXIT |
| --- | --- | --- |
| Patch of the 5 product files (base `e7d694fc0` to HEAD), then reversed | `git diff e7d694fc0 HEAD -- <5 product files> > logs/fix.patch && git apply -R logs/fix.patch` | 0 / 0 |
| RED build (product reversed) | `cmake --build build --target zene LayerRoutedBusMixTest InstrumentLatencyPdcTest clapinstrument vst3instrument lv2instrument -j4 > logs/build-red-2.log` | 0 |
| RED run | `cd build/tests && ./LayerRoutedBusMixTest > logs/test-red-2.log` | 1: `LayerRoutedBusMixTest.cpp(180)` heard.second Actual 0.125 / Expected 0 (muted layer's Aux still sounds); a second failure for the solo-excluded layer 0 (`(192)`) |
| RED ctest | `cd build/tests && ctest -R LayerRoutedBusMixTest --output-on-failure > logs/test-red-2-ctest.log` | 8 |
| Patch re-applied | `git apply logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene LayerRoutedBusMixTest InstrumentLatencyPdcTest InstrumentRoutingTest clapinstrument vst3instrument lv2instrument InstrumentLayersCommandsTest ControlPluginBusesTest InstrumentSetupUiTest -j4 > logs/build-green-5.log` | 0 |
| GREEN run | `cd build/tests && ./LayerRoutedBusMixTest > logs/test-green-5.log` | 0 (PASS, 3 passed, 0 skipped) |
| GREEN family | `cd build/tests && ctest -R "LayerRoutedBusMix\|InstrumentLatencyPdc\|InstrumentRouting\|InstrumentLayers\|ControlPluginBuses\|InstrumentSetupUi\|Vst3Instrument\|ClapInstrument" --output-on-failure > logs/test-green-5-ctest.log` | 0 (100% passed, 10 of 10) |
| Gates | `feature_check.py <worktree>` (final run, `logs/gates-2.log`) | 0, RESULT: PASS (all eight rows; an earlier run failed fork-sources/all-sources-reproduce only because the new file was not yet staged and not in sorted position; fixed, not a gate change) |

(`logs` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-39.r2/logs`. The product change was already committed (59c06894), so the patch is taken against the base commit; the first red build in this round, with the test still inside `InstrumentLatencyPdcTest.cpp`, failed the same way at the same assertions.)

## Not covered

The CLAP host is the only hosted instrument with an extra-output fixture in the tree, so only `ClapInstrument` is driven end to end. The VST3 and LV2 hosts make the same one-line call, `InstrumentOutputBuses::trackGain(instrumentTrack())`, into the same `deliver` / `send`; they are verified by build and by the unchanged VST3 and LV2 tests passing, not by an audio test of their own. Layer 0's level is fixed at 1 by design (it is the track volume), so level is driven on layer 1. The case returns without running when the build has no `clapinstrument` module or CLAP fixture (the neighbouring cases skip in that situation); here the module and fixture exist and the case ran (PASS, 0 skipped). TSan does not run on this box: the gain is a relaxed `std::atomic<float>` read once per period, as the main bus already does, so no new shared state exists.

## Self-check

- **Red with the product change reverted, green with it:** red run EXIT=1 and red ctest EXIT=8 (value failures at `LayerRoutedBusMixTest.cpp:180` and `:192`); green run EXIT=0, green ctest EXIT=0 (table above). The red build was EXIT 0, so the test fails on behaviour, not on a missing symbol, and not through a Boolean conversion.
- **Deterministic:** no sleeps, timers or threads; it renders a fixed number of periods of a fixed note against fixture constants (0.25 voice, 0.5 Aux scale), and 0.125, 0.0625 and 0 are exact in binary.
- **Complete at the cause:** every caller of `deliver` and `send` was checked: VST3 (`Vst3Instrument.cpp:433`), CLAP (`ClapInstrument.cpp:354`), LV2 (`Lv2Instrument.cpp:261-270`), and the tests (`InstrumentRoutingTestParts1.h`, `InstrumentLatencyPdcTest.cpp:516`, whose `send(..., false)` I corrected to `1.0f`). All three hosts use the one `trackGain` helper. The gain is the same atomic `publishMix` writes, so mute, solo and level are all covered.
- **No collateral damage:** gain 1 skips scaling, so an unlayered track's buses are bit-identical; a muted track still yields silence and advances the delay line as before; no track yields 1 as before. Nothing is saved or loaded differently. No limit or check was added, and no control command. The VST3, CLAP, instrument-view, PDC, layer and bus command tests pass (10 of 10).
- **Verdict is FIXED**, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.

## Other findings

- `InstrumentRoutingTestParts1.h` is over the 500-line limit at the base (579 lines); not touched beyond four argument edits.

Delegation: Haiku ran the first builds and test runs (harness bring-up, first red, family green, new-file green) and reported exit codes and failure lines; DeepSeek ran one red build, whose logs landed in its own sandbox, so I reran the red build, run and ctest myself to put the logs in the log folder (Haiku's five starts were used up). I designed and wrote the test and the report, made the patch, reversal and restoration, and ran the gates and commits myself.
