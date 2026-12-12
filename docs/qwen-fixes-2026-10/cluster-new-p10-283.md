FIXED

# Cluster new-p10-283: invalid sample rates and passbands in oversampling filters

## Verdict and evidence

REAL. `include/OversamplingHelpers.h` (before the fix, `reset()` at lines 54 and 160) computed `0.5f - m_passband / m_sampleRate` with no checks and passed it to `hiir::PolyphaseIir2Designer::compute_coefs_spec_order_tbw`. The designer documents the transition as `]0 ; 1/2[` and asserts it (`src/3rdparty/hiir/hiir/PolyphaseIir2Designer.h:336,346-348`). A zero rate gives an infinite or NaN bandwidth. A NaN passband gives NaN. The default 19600 Hz passband at 22050 Hz gives `0.5 - 0.889 < 0`. `setSampleRate()` and `setPassband()` stored the value unchecked.

## Fix (`include/OversamplingHelpers.h`)

- New `oversampling_detail` helpers: `validSampleRate`, `validPassband` (finite and > 0), and `firstStageTransition`, which clamps the first-stage bandwidth to `[0.001, 0.499]`. The later stages `(bw+0.5)/2` stay inside `]0;0.5[`.
- `setup()`, `setSampleRate()` and `setPassband()` of both `Upsampler` and `Downsampler` reject invalid values and leave state unchanged. This matches the existing stage-range guards from new-p10-282.
- Valid inputs whose bandwidth is already in range are unchanged. Only an out-of-range bandwidth (passband within 0.1% of the rate of Nyquist, or above it) is clamped, which was previously invalid.
- No audio-thread change: `reset()` is a setup-time call and the per-sample code is untouched. `setPassband` had no other caller.

## Regression tests (`tests/src/core/DeviceDspTest.cpp`, `DeviceDspTestParts3.h`)

- `oversamplerRejectsInvalidRatesAndPassbands`: 0, -1, NaN and inf rate or passband leave a configured sampler untouched, for both classes and all three entry points.
- `oversamplerClampsPassbandAtOrAboveNyquist`: 19600 Hz at 22050 Hz, 22050 Hz at 44100 Hz, and 40000 Hz at 44100 Hz all give finite impulse responses. The 44100/19600 default is a control.

## Commands

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-283.r1/logs`.

| Step | Command | Result |
| --- | --- | --- |
| Product patch reversed | `git diff -- include/OversamplingHelpers.h > .../fix.patch && git apply -R .../fix.patch` | EXIT=0 |
| RED build | `cmake --build build --target DeviceDspTest -- -j4 > build-1.log 2>&1` | EXIT=0 |
| RED test (from build/tests) | `ctest -R DeviceDspTest --output-on-failure > test-1.log 2>&1` | EXIT=8: both new tests FAIL (`DeviceDspTestParts3.h(337)` and `(345)`) |
| Fix reapplied | `git apply .../fix.patch` | EXIT=0 |
| GREEN build | `cmake --build build --target zene DeviceDspTest AudioResamplerRatioTest slewdistortion partc_ref_slewdistortion -- -j4 > build-2.log 2>&1` | EXIT=0 |
| GREEN test (from build/tests) | `ctest -R 'DeviceDspTest\|AudioResamplerRatioTest\|SlewDistortion\|slewdistortion' --output-on-failure > test-2.log 2>&1` | EXIT=0, 2/2 passed (DeviceDspTest, AudioResamplerRatioTest) |
| Gates | `python3 .../qwen/feature_check.py <worktree> > gate-1.log 2>&1` | EXIT=0, RESULT: PASS (all 8 rows PASS) |

The `slewdistortion` and `partc_ref_slewdistortion` targets build with the header (EXIT=0); no ctest matches those names. The 9 skips in `test-1.log` are in tests I did not touch.

## Self-check

- Fails without the fix, passes with it: RED `ctest -R DeviceDspTest` EXIT=8 (test-1.log, both new tests failed); GREEN EXIT=0 (test-2.log).
- Deterministic: fixed impulse input and fixed numeric rates and passbands (0, -1, NaN, inf, 22050/19600, 44100/22050, 44100/40000). No clock, sleep, thread or random input.
- Complete: both `Upsampler` and `Downsampler` get the same change in `setup`, `setSampleRate`, `setPassband` and `reset`. `setStages` already guards the stage count and calls the clamped `reset()`. Other users of the header are `tests/reference/SlewDistortion/SlewDistortion.h` and `AudioResamplerRatioTest`, which use valid rates; the AudioResamplerRatioTest passed (test-2.log). `setPassband` has no other caller.
- No collateral damage: no save format is involved. Bandwidths already in `[0.001, 0.499]` give identical coefficients. Previously-invalid inputs are now rejected or clamped, and no valid caller is rejected.
- Verdict is FIXED, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.
- No skip, QEXPECT_FAIL or function over CCN 10 was added (complexity gate PASS).

Delegation: Haiku ran the RED build and test and the GREEN build and test, and reported exit codes and failures. I checked its results against `test-1.log` and `test-2.log`.

## Other findings

None.
