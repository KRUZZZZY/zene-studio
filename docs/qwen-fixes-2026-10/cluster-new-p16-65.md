FIXED

# new-p16-65: zero sample rate produced invalid filter coefficients

Verdict: REAL. `plugins/Eq/EqFilter.h`: `clampFrequency()` (line 164) returns 0 Hz for a
non-positive or non-finite sample rate, but `EqHp12Filter`, `EqLp12Filter`,
`EqLowShelfFilter` and `EqHighShelfFilter` `calcCoefficents()` then compute
`w0 = 2*pi*m_freq / m_sampleRate` (0/0 = NaN at rate 0). Only `EqPeakFilter::calcCoefficents`
(line ~306) had a guard. The base constructor starts with `m_sampleRate = 0`, so the
first `calcCoefficents()` before any rate is set was also NaN.

Scope: per the diagnostic checkpoint, `EqPeakFilter` and `clampFrequency` are untouched; the
Nyquist cluster (new-p15-61) and the UI issue (new-p14-100) are dropped from this unit.

## Fix
- New protected `EqFilter::hasValidSampleRate()` (true when `m_sampleRate` is finite and > 0).
- The four non-peak `calcCoefficents()` start with
  `if (!hasValidSampleRate()) { setCoeffs(0,0,1,0,0); return; }` (pass-through, the same
  coefficients `EqPeakFilter` already uses), before any division.
- Audio thread: only a float compare and five stores; no allocation, lock or logging.
  No control command added. Valid-rate behaviour is byte-for-byte unchanged.

## Regression test
`tests/src/plugins/EqFilterTest.cpp` (existing, registered in tests/CMakeLists.txt and
tests/fork-sources.txt): `invalidSampleRateBypassesNonPeakFilters` (rates 0, negative, NaN,
+/-inf, both fresh and after valid settings, for HP12/LP12/LowShelf/HighShelf and the peak
sibling; output must be finite and equal the input) and
`zeroIntegerSampleRateBypassesNonPeakFilters` (`setSampleRate(0)` after valid settings, then
recovery to 48000 restores real filtering). Deterministic, no timing.
`tests/upstream-modifications.txt` gained an `EqFilter.h` line for this cluster.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-65.r4/logs)
| Step | Command | EXIT |
|---|---|---|
| RED: product change reversed (`git diff -- plugins/Eq/EqFilter.h > fix.patch && git apply -R fix.patch`) | exit of apply -R: 0 | 0 |
| RED build | `cmake --build build --target EqFilterTest -j4` (red-build.log) | 0 |
| RED test | `cd build/tests && ctest -R EqFilterTest --output-on-failure` (red-test.log) | **8**: both new slots FAIL (`invalidSampleRateBypassesNonPeakFilters` Actual 1.995262, Expected 1; `zeroIntegerSampleRateBypassesNonPeakFilters` isfinite failures); Totals 18 passed, 2 failed |
| Re-apply | `git apply fix.patch` | 0 |
| GREEN build | `cmake --build build --target EqFilterTest EqPeakHandoffTest -j4` (green-build.log); `--target eq` (green-build-eq.log); `--target EqCurveTest SfzFilterEqDescriptionTest` (green-build-2.log) | 0, 0, 0 |
| GREEN test | `ctest -R "^EqFilterTest$" --output-on-failure` (green-test-eqfilter.log) | 0; binary Totals: 20 passed, 0 failed |
| Eq family | `ctest -R Eq --output-on-failure` (green-test-2.log) | 0: EqFilterTest, EqCurveTest, SfzFilterEqDescriptionTest, EqPeakHandoffTest all Passed |
| Gates | `feature_check.py <worktree>` (feature-check.log) | 0, RESULT: PASS (8/8) |

(An earlier `ctest -R Eq` in green-test.log exited 8 only because EqCurveTest and
SfzFilterEqDescriptionTest had never been built: "Not Run". After building them they pass.)

## Self-check
- Verdict evidence: code cited above; red run shows the bug on the pre-fix base.
- Test fails without fix / passes with: red exit 8, green exit 0 (table above).
- Siblings checked: all four non-peak calcCoefficents guarded; `EqPeakFilter` already guarded
  (covered by the test as a consistency check); `EqLinkwitzRiley` is a different class
  (StereoLinkwitzRiley) outside this finding.
- Deterministic: the test injects fixed sample rates (0, -48000, NaN, +/-inf, setSampleRate(0)) and fixed impulse input; no clocks, sleeps or threads.
- No collateral damage: valid-rate paths are unchanged (the existing 18 EqFilterTest slots and EqPeakHandoffTest still pass); only a previously NaN case (rate <= 0 / non-finite) changes, to pass-through. Saved projects store knob values, not these coefficients, so loading is unaffected.
- Verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE code-reference is needed.
- No skips (QSKIP/QEXPECT_FAIL) added; new helpers/slots are small (CCN <= 10, complexity gate PASS).
- Header changed: rebuilt `eq` plugin, EqFilterTest, EqPeakHandoffTest, EqCurveTest,
  SfzFilterEqDescriptionTest. The `zene` binary was not rebuilt (only the plugin .so includes the header).
- TSan not available locally; no shared state or threading changed.

## Other findings
None.

Delegation: Haiku built and ran EqFilterTest (red), the Eq tests and eq plugin (green), and
EqCurveTest/SfzFilterEqDescriptionTest; I wrote the fix, test, registration and report myself.
