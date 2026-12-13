FIXED

# new-p16-341 - key high-pass designed above Nyquist

## Verdict: REAL
- `plugins/Compressor/CompressorKeyFilter.h` `designKeyFilter()`: `out.lpOn` was limited by `sampleRate * 0.45f`, `out.hpOn = hpHz > 20.5f` was not, so `design(hpHz, true)` ran with `w = 2*pi*hz/rate > pi`.
- The knob (`plugins/Compressor/CompressorControls.cpp:63`) goes to 2000 Hz, so the case needs a rate under 4000 Hz (the finding's 3.2 kHz). At 3.2 kHz / 2 kHz, w = 1.25 pi, sin(w) < 0, alpha = -0.5, a2 = (1-alpha)/(1+alpha) = 3: a pole outside the unit circle. The RED run confirms it.

## Fix
`designKeyFilter` holds a high-pass cutoff at `0.45 * sampleRate` (the fraction the low-pass already uses) instead of designing it above Nyquist. I clamped rather than disabled, so a very high cutoff still high-passes instead of silently passing everything. Every rate >= 4445 Hz has `0.45*rate >= 2000`, so the design there is bit-for-bit what it was (the test checks 2 kHz at 44.1 kHz). Header-only, no audio-thread change (pure function, no allocation); `<algorithm>` added for `std::min`.

## Tests (tests/src/plugins/CompressorVisualizerTest.cpp)
- `theKeyHighPassIsDesignedBelowNyquist`: 2 kHz at 3.2 kHz must have |a2| < 1, |a1| < 1+a2, and equal the design at 0.45*rate.
- `theKeyHighPassBelowTheLimitIsUnchanged`: 1 kHz at 3.2 kHz and 2 kHz at 44.1 kHz keep the plain RBJ a2.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-341.r1/logs)
| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target CompressorVisualizerTest -j4` (build-1.log) | 0 |
| RED run | `cd build/tests && ctest -R CompressorVisualizer --output-on-failure` (test-1-red.log): `FAIL! theKeyHighPassIsDesignedBelowNyquist 'std::abs(design.hp.a2) < 1.f' returned FALSE` | 8 |
| GREEN build / run | same (build-2.log, test-2-green.log) | 0 / 0 |
| 4b revert | `git diff -- plugins/Compressor/CompressorKeyFilter.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild / run without fix | build-3.log / test-3-red.log | 0 / 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild / run with fix | build-4.log / test-4-green.log | 0 / 0 |
| Other targets including the header | `cmake --build build --target compressor zene -j4` (build-5.log) | 0 |
| Gates | `feature_check.py <worktree>` (gates.log): all PASS, RESULT: PASS | 0 |

Only CompressorVisualizerTest includes the header (besides Compressor.h); it is the whole `ctest -R CompressorVisualizer` family. Races/TSan: none involved (pure function; TSan not run on this box).

## Self-check
- Regression test fails without the fix and passes with it: test-3-red.log (EXIT 8) vs test-4-green.log (EXIT 0); the red run fails on the behaviour assertion, not a missing helper.
- No skips added; new functions are small (CCN < 10).
- No control command added; no registration needed (the header and test file are already listed).

Delegation: none. Haiku was unavailable (limit) and the builds/tests were short, so I ran them myself; DeepSeek not used.
- Revert/apply exit codes: reverted fix -> test-3-red.log EXIT 8 (a2 assertion fails); fix applied -> test-4-green.log EXIT 0.
- Deterministic: the test calls the pure function `designKeyFilter(hp, lp, rate)` with fixed floats (2000/20000/3200, 1000/20000/3200, 2000/20000/44100); no clock, thread or sleep.
- Complete: the only caller is `plugins/Compressor/Compressor.cpp:256` (`calcKeyFilter`), which passes `m_sampleRate`; the sibling low-pass already had the 0.45 limit. Nothing else designs a key filter (searched `designKeyFilter`).
- No collateral: the high-pass knob maxes at 2000 Hz (`CompressorControls.cpp:63`), so `min(hp, 0.45*rate)` is the identity for every rate >= 4445 Hz; saved projects at normal rates design exactly as before (`theKeyHighPassBelowTheLimitIsUnchanged`, 2 kHz at 44.1 kHz). Only sub-4.4 kHz rates change, where the old design was unstable.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE reference is needed.
