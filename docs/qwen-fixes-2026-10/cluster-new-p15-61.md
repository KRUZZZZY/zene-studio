FIXED

# new-p15-61: EQ filter cutoff clamp reached Nyquist (and 0 Hz), leaving cookbook biquads degenerate

## Verdict: REAL

Before the fix `EqFilter::clampFrequency` (`plugins/Eq/EqFilter.h`) clamped the cutoff to `[0, 0.5 * fs]`. Both ends are degenerate for the cookbook biquads that `EqLp12Filter`, `EqHp12Filter`, `EqLowShelfFilter` and `EqHighShelfFilter` use (`calcCoefficents()` at `plugins/Eq/EqFilter.h:200-445`):

- At Nyquist `w0 = 2*pi_f*f/fs` is `pi_f` (float pi is slightly above pi). `cos(w0) = -1` and `sin(w0)` can be negative, so `alpha < 0` and the low-pass denominator is `a2/a0 = (1-alpha)/(1+alpha) > 1`: a pole outside the unit circle. I measured `sin(w0)` in float with a scratch program (`logs/scratch/t.cpp`): negative (-8.7e-08) at fs = 8000, 48000, 96000, 192000 Hz when the cutoff is exactly Nyquist.
- `std::nextafter(nyquist, 0)` alone (the finding's suggested fix) is not enough: `w0` becomes `3.1415925`, `sin = +1.5e-07`, but `cos(w0)` is still exactly `-1.0f`, so `a1 = 2/a0` and the poles are `-1` and `-(1-alpha)/(1+alpha)`: one pole stays exactly on the unit circle. A real margin is needed.
- At 0 Hz (NaN and negative values clamped to 0) `c = 1`, `s = 0`: a double pole on `z = 1`.

## Fix

`plugins/Eq/EqFilter.h`: `clampFrequency` is the one shared helper used by `EqFilter::setSampleRate`, `setFrequency`, `setParameters` and the `EqPeakFilter::setParameters` override, so LP/HP/shelves/peak are covered in one place. It now returns:

- `0` for a non-positive or non-finite sample rate (guard);
- otherwise the cutoff clamped to `[min(1 Hz, max), 0.499 * fs]` (`EqFilter::MinFrequency`, `EqFilter::MaxFrequencyRatio`); NaN maps to the floor (previously 0 Hz, cluster new-p15-62).

The clamp is applied to the stored `m_freq`. Round 2 (reviewer: change detection used the raw request): `setFrequency` (`plugins/Eq/EqFilter.h:75`), `setParameters` (`:113`) and the `EqPeakFilter::setParameters` override (`:~360`) now always store the raw request in `m_requestedFreq` (so a later sample-rate change re-clamps it) but recalculate coefficients only when the effective clamped cutoff, the sample rate, Q/bandwidth or gain changes. Distinct requests that clamp to the same cutoff therefore no longer recompute (tests `clampedFrequencyDoesNotRecalculateEveryFrame`, `distinctRequestsClampingToSameCutoffDoNotRecalculate`, and `requestedFrequencyIsRetainedForLaterSampleRateChange` guards the retention). Nothing allocates, locks or logs; it is the same arithmetic as before.

Behaviour change outside the bug: cutoffs below 1 Hz or above 0.499*fs are now limited (the Eq plugin UI range is far inside that). Peak filters at exactly Nyquist used to be bypassed by the `m_freq >= nyquist` branch; they now get a real peak at 0.499*fs.

Old tests that asserted the previous clamp contract (cutoff exactly Nyquist / 0 Hz) were updated to the new limits (`bulkFrequencyAboveNyquistUsesNyquist`, `liveFrequencyAboveNyquistUsesNyquist`, `sampleRateChangeReclampsRequestedFrequency`, `peakFilterBulkFrequencyIsClamped`, `peakFilterSampleRateChangeReclampsFrequency`; `nonFiniteFrequencyFallsBackToZeroHertz` renamed `...ToFloor`). The assertions keep their strength: they still compare exact frequencies / bit-identical impulse responses, only the expected limit changed.

## Regression test

`tests/src/plugins/EqFilterTest.cpp`, new slots (deterministic, no timing): `cutoffAboveNyquistStaysBelowNyquistForEveryFilter`, `cutoffAtNyquistStaysBelowNyquistForEveryFilter`, `cutoffBelowFloorIsRaisedForEveryFilter` (LP, HP, low/high shelf, peak; bulk, live and sample-rate-change paths; fs 8k-192k; +inf, NaN, negatives), `invalidSampleRateClampsToZeroHertz`, `clampedFrequencyDoesNotRecalculateEveryFrame`. Note: the filter output cannot show the defect (the LP zero at -1 cancels the pole, and growth is ~1e-7 per sample), so the test asserts the cutoff and `sin(w0)` stay clear of the degenerate values.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-61.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (new tests only, old fix absent) | `cmake --build build --target EqFilterTest -j4 > build-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R EqFilterTest --output-on-failure > test-red.log 2>&1` | 8 (`Totals: 13 passed, 3 failed`) |
| 4b revert | `git diff -- plugins/Eq/EqFilter.h > fix.patch && git apply -R fix.patch` | 0 |
| 4b RED build | `cmake --build build --target EqFilterTest -j4 > build-4b-red.log 2>&1` | 0 |
| 4b RED run | `ctest -R EqFilterTest --output-on-failure > test-4b-red.log 2>&1` | 8 (`Totals: 7 passed, 9 failed`) |
| 4b re-apply | `git apply fix.patch` | 0 |
| GREEN build | `cmake --build build --target EqFilterTest EqPeakHandoffTest EqCurveTest eq -j4 > build-4b-green.log 2>&1` | 0 |
| GREEN run | `ctest -R "EqFilterTest\|EqPeakHandoffTest\|EqCurveTest" --output-on-failure > test-4b-green.log 2>&1` | 0 (3/3 passed) |
| Earlier family run `ctest -R Eq` (`test-green2.log`) | EqFilterTest, EqCurveTest, EqPeakHandoffTest passed; `SfzFilterEqDescriptionTest` Not Run (executable not built; an SFZ test that does not include `EqFilter.h`, not rebuilt) | 8 |
| Gate | `python3 .../feature_check.py <worktree> > feature-check.log 2>&1` | 1: **BLOCKED by environment**, see below |

Gate: `feature_check.py` could not produce its table. It aborts with `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed` (`logs/feature-check.log`), a `CalledProcessError` from `feature_check.py:60`. I did not work around the guard. The gate's checks were therefore not seen this session. By hand: new/changed functions in `EqFilter.h` and the test are small (`clampFrequency` has 4 decision points); `EqFilterTest.cpp` is about 320 lines; no new product file; `tests/upstream-modifications.txt` has a new `plugins/Eq/EqFilter.h` line (file ends with a newline); no new control commands.

## Other findings

- `EqLp12/Hp12/LowShelf/HighShelf::calcCoefficents` divide by `m_sampleRate` without a guard, so they compute NaN coefficients while the sample rate is still 0 (before `setSampleRate`). Not changed here; the clamp now returns 0 Hz for that case so the NaN is only `0/0`.
- `EqPeakFilter::calcCoefficents` still has an unreachable-in-practice `m_freq >= nyquist` bypass branch.

Delegation: Haiku built and ran EqFilterTest/EqPeakHandoffTest/EqCurveTest for RED, GREEN and the 4b revert/re-apply sequence; I verified the logs and the `git diff --stat` myself. I wrote the fix and tests.

## Round 2 commands (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-61.r2/logs`)

New slots: `distinctRequestsClampingToSameCutoffDoNotRecalculate` (LP + peak; out-of-range and below-floor/NaN requests clamping to one cutoff, setters called in both forms; a Q/gain change still recalculates by exactly one) and `requestedFrequencyIsRetainedForLaterSampleRateChange`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (new test, round-1 product code) | `cmake --build build --target EqFilterTest -j4 > build-red.log 2>&1` | 0 |
| RED run | `ctest -R EqFilterTest --output-on-failure > test-red.log 2>&1` | 8 (`Totals: 17 passed, 1 failed`; `distinctRequests...` `lowPass.recalculations` 8, expected 1) |
| GREEN build | `cmake --build build --target EqFilterTest EqPeakHandoffTest EqCurveTest eq -j4 > build-green.log 2>&1` | 0 |
| GREEN run | `ctest -R "EqFilterTest\|EqPeakHandoffTest\|EqCurveTest" > test-green.log 2>&1` | 0 (3/3 passed) |
| 4b revert | `git apply -R fix.patch` | 0 |
| 4b RED build / run | `cmake --build build --target EqFilterTest -j4 > build-4b-red.log 2>&1` / `ctest -R EqFilterTest ... > test-4b-red.log 2>&1` | 0 / 8 (`Totals: 17 passed, 1 failed`) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b GREEN build / run | `cmake --build build --target EqFilterTest EqPeakHandoffTest EqCurveTest eq -j4 > build-4b-green.log 2>&1` / `ctest -R "EqFilterTest\|EqPeakHandoffTest\|EqCurveTest" ... > test-4b-green.log 2>&1` | 0 / 0 (3/3 passed) |
| Gate | `python3 .../feature_check.py <worktree> > feature-check.log 2>&1` | 1: same bunny-guard refusal of its baseline `git checkout --detach` (`feature-check.log`); no table produced, guard not bypassed |

The round-1 red/green evidence above (whole-clamp regression, 9 failing slots without the clamp) is unchanged and still valid: the clamp code is untouched.

## Self-check

`submit_check.py` (`logs/submit-check.log`, EXIT=1 before this section was added): commits, clean tree, report and test-scope rows PASS. The remaining FAIL is `gates (feature_check.py)`, which cannot run here: it aborts in its own baseline checkout with `bunny-guard: ... git checkout -q --detach ... is not allowed` (`logs/feature-check.log`, EXIT=1). I did not work around the guard, so no gate table was produced.

- **Regression test fails with the change reverted and passes with it:** yes. (Round 2: reverting only the change-detection edit fails `distinctRequestsClampingToSameCutoffDoNotRecalculate`, `Totals: 17 passed, 1 failed`; re-applied, all pass.) With `plugins/Eq/EqFilter.h` reverted entirely (`git apply -R fix.patch`) EqFilterTest EXIT=8, `Totals: 7 passed, 9 failed` (`logs/test-4b-red.log`); with the fix re-applied EqFilterTest, EqPeakHandoffTest and EqCurveTest EXIT=0, 3/3 passed (`logs/test-4b-green.log`). An earlier run with only the new slots (old tests unchanged) gave `Totals: 13 passed, 3 failed` (`logs/test-red.log`).
- **Deterministic:** yes. No clock, sleep, thread or random input. It uses fixed sample rates (8000-192000 Hz), fixed requested cutoffs (1e6, +/-inf, NaN, 0, -50) and a `CountingFilter` test subclass that counts `calcCoefficents()` calls and exposes `m_freq`.
- **Fix at the cause and complete:** the cause is the shared `EqFilter::clampFrequency` (`plugins/Eq/EqFilter.h:158-171`). Every path that stores `m_freq` goes through it: `setSampleRate`, `setFrequency`, `setParameters` (base) and the `EqPeakFilter::setParameters` override; the only filters are LP12, HP12, low shelf, high shelf and peak, all in this header, and the tests cover all five. `EqEffect.cpp` only calls these setters. `EqLinkwitzRiley` uses `StereoLinkwitzRiley::setCoeffs`, which already clamps with `nextafter` (`include/BasicFilters.h:78-83`) and is untouched.
- **No collateral damage:** no saved-data or project format change; `m_requestedFreq` still stores the unclamped request. Only cutoffs below 1 Hz or above 0.499*fs change (outside the Eq plugin's control range). The clamp is the same cost per call and does not allocate, lock or log, so the audio thread is unaffected; the "changed" checks still prevent per-frame recomputation (`clampedFrequencyDoesNotRecalculateEveryFrame`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED.
