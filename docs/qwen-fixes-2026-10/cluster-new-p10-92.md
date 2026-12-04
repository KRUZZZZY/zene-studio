ALREADY-FIXED

# Cluster new-p10-92: Crossover EQ crossover frequencies above Nyquist

The finding's own condition is "if the filter setters do not clamp internally". They do.

## Evidence (code)
- `include/BasicFilters.h:75-83` (`LinkwitzRiley::setCoeffs`, called by `setLowpass` :110 and `setHighpass` :118): the cutoff is clamped to `[minFreq, nextafter(sampleRate/2, 0)]` (NaN goes to `minFreq`). It uses the filter's own `m_sampleRate`, so tan() and the coefficients are always finite.
- `plugins/CrossoverEQ/CrossoverEQ.cpp:79-89` (`sampleRateChanged`): sets the new rate on all six filters and sets `m_needsUpdate`. The next `processImpl` (:118-132) recomputes every coefficient from the model values through those clamping setters. The bound therefore follows the rate with no change to the controls.
- `CrossoverEQ.cpp:59-64`: the constructor gives the filters the engine rate.
- `plugins/CrossoverEQ/CrossoverEQControls.cpp:37-39` still allows up to 20 kHz. That is the saved-parameter range. Narrowing it would change saved projects and automation, and the filter already handles it. No change made (requirement 4).

## Evidence (behaviour)
No product change was needed. I added a lock-in test to the existing `tests/src/core/BasicFiltersSampleRateTest.cpp`: `aboveNyquistLowpassIsClamped` and `aboveNyquistHighpassIsClamped`. At 8 kHz, the 5 kHz default and the 20 kHz model maximum must each give a finite, bounded output (impulse, DC, then Nyquist-rate input) that is identical for both cutoffs.

| Step | Command (logs in the run log folder) | EXIT |
|---|---|---|
| build | `cmake --build build --target BasicFiltersSampleRateTest -j4 > build-1.log 2>&1` | 0 |
| test (with the existing clamp) | `ctest -R BasicFiltersSampleRateTest --output-on-failure > test-1.log 2>&1` (build/tests) | 0 (10 pass) |
| mutation: `sed` turns the clamp at BasicFilters.h:83 into `std::max(requestedFreq, minFreq)`; build | `build-mut-1.log` | 0 |
| mutation test | `test-mut-1.log` | 8: `FAIL! aboveNyquistLowpassIsClamped() 'std::isfinite( peakA )' returned FALSE` (BasicFiltersSampleRateTest.cpp:213), same for Highpass |
| restore `git checkout -- include/BasicFilters.h`; build / test | `build-restored-1.log` / `test-restored-1.log` | 0 / 0 |
| gates | `feature_check.py <worktree> > gates-1.log` | 0, RESULT: PASS |

`include/BasicFilters.h` is unchanged in the commit (the mutation was reverted before committing). The test guards the existing clamp. It fails when the clamp is removed.

## Self-check
- Test fails with the product behaviour removed and passes with it: no product change was needed. With the clamp at `BasicFilters.h:83` removed, `test-mut-1.log` gives EXIT 8. With it present, `test-1.log` and `test-restored-1.log` give EXIT 0.
- Deterministic: fixed input sequence at a fixed 8000 Hz rate and fixed cutoffs (5000 and 20000 Hz). There are no clocks, sleeps or threads, and the test compares two filter runs.
- Cause and siblings: both `setLowpass` and `setHighpass` go through `setCoeffs` (`BasicFilters.h:110,118`). All three crossovers in `CrossoverEQ.cpp:118-132` use those setters. The rate-change path is `CrossoverEQ.cpp:79-89`.
- No collateral damage: nothing in the product changed, so saved projects and the 50-20000 Hz model ranges are untouched.
- ALREADY-FIXED evidence: `include/BasicFilters.h:75-83`, `plugins/CrossoverEQ/CrossoverEQ.cpp:79-89`.
- No audio-thread change, no new commands, no undo change. Only a test file changed. `BasicFiltersSampleRateTest.cpp` is already registered, and the gates pass.

## Other findings
- The delegated worker reported the log folder as read-only for it and wrote logs to `/tmp`. I re-ran everything myself into the log folder and relied only on those runs.

Delegation: Haiku was unavailable. DeepSeek ran one build and test pass; I repeated the runs myself because its logs were not in the log folder.
