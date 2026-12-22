FALSE-POSITIVE

# new-p18-82: crossover frequencies are not bounded by Nyquist

## Verdict
`RackSplitFilter::configure` does pass crossovers up to 20 kHz to `designBiquad`, but `designBiquad` itself bounds the design frequency below Nyquist. The finding says the outcome depends on `designBiquad`'s handling of above-Nyquist frequencies; that handling is a clamp. It is the same finding as cluster new-p12-194 (`docs/qwen-fixes-2026-10/cluster-new-p12-194.md`, also FALSE-POSITIVE), reported again against a 22.05 kHz rate.

## Evidence
- `src/core/RackSplit.cpp:102`: every split stage (low-pass, high-pass, all-pass) is built by `designBiquad(shape, hz, 1/sqrt(2), sampleRate)`; this is the only design call in the file.
- `include/BiquadDesign.h:63`: `w0 = 2*pi*std::clamp(hz, 1.0, 0.45 * sampleRate) / sampleRate`. At 22.05 kHz the cutoff is limited to 9922.5 Hz, below Nyquist (11025 Hz). A 20 kHz crossover is therefore designed at 9922.5 Hz, a valid, stable biquad.
- `src/core/Rack.cpp:142,149`: the rate passed to `configure` is `engine->outputSampleRate()`, the output rate the finding names. `configure` has one product caller.
- All stages of one crossover (low-pass, high-pass, all-pass) clamp to the same frequency, so the bands still sum to an all-pass. A zero-width middle band is possible when two crossovers both clamp; the sum stays flat.
- Rejecting or clamping at load/set time would be wrong: the stored crossover is a project value (`RackSplit.cpp:91` clamps to 20..20000 Hz, the command validator `ControlCommandsDeviceTools.cpp:121` accepts the same range), and it must survive a change of output rate. The project saved at 48 kHz and opened at 22.05 kHz keeps its crossover and is limited only when designing the filter. Changing it would alter saved data.
- Existing guard test on this branch: `DeviceToolsTest::crossoversAboveNyquistStillSumFlatAtLowOutputRate` (`tests/src/core/DeviceToolsTestParts1.h:431`) builds a 3-band split with crossovers 15000 and 20000 Hz (`RackSplit::MaxCrossoverHz`) at 32 kHz (above Nyquist 16 kHz) and checks that all samples are finite and the summed RMS is within 2% of the input. It passes on the unchanged product. I did not add a second test: there is no product change for it to fail against.
- Not tested directly: the exact 22.05 kHz rate. The 32 kHz test exercises the same clamp line (`BiquadDesign.h:63`); the clamp is the same expression at any rate.

## Commands (from logs)
- `cmake --build build --target DeviceToolsTest -j4 > logs/build-1.log 2>&1` : EXIT=0
- `cd build/tests && ctest -R DeviceToolsTest --output-on-failure > logs/test-1.log 2>&1` : EXIT=0 (1/1 passed)
- `./build/tests/DeviceToolsTest crossoversAboveNyquistStillSumFlatAtLowOutputRate > logs/test-2.log 2>&1` : EXIT=0

## Other findings
- The 0.45 x sampleRate clamp is silent: the stored and saved crossover remains the requested value. That is intended, as above.

## Self-check
- Regression test fails without the fix and passes with it: not applicable, since the verdict is FALSE-POSITIVE and no product file changed. The existing guard test passes on the unchanged product (`logs/test-1.log`, `logs/test-2.log`).
- Deterministic: the guard test uses computed sines, a fixed rate and frame count, with no clock, sleeps or threads.
- Fix at the cause / complete: no fix made; the cause named does not exist (`BiquadDesign.h:63`). Siblings: other `designBiquad` callers (plugins) use the same clamp.
- Collateral damage: none; no product code changed.
- Realtime / undo / commands: nothing changed; no control command added.
- Delegation: Haiku ran the DeviceToolsTest build and ctest run (build-1.log, test-1.log); I checked the exit codes and test summary in the log myself and ran test-2 directly.
