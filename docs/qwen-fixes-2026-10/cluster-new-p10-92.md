FIXED

# Cluster new-p10-92: Crossover EQ crossover frequencies above Nyquist

Round 1 called this ALREADY-FIXED. That was wrong. The clamp existed, but it clamped to the next double below Nyquist, which still gives an unstable low-pass over a long input. Round 2 changes the clamp and adds long-run regressions.

## Cause
`include/BasicFilters.h` `LinkwitzRiley::setCoeffs` (called by `setLowpass` and `setHighpass`) clamped the cutoff to `std::nextafter(sampleRate/2, 0)`. As the cutoff approaches Nyquist, `tan(pi*f/fs)` goes to infinity and `k = wc/tan(..)` goes to 0. The denominator then tends to `(1 + z^-1)^4`, a four-fold pole on the unit circle at z = -1. At 8 kHz with a 5 kHz request, the low-pass peak exceeded 4.0 within 80,000 samples of DC then Nyquist-rate input (test-red.log, EXIT 8). The 256-sample round-1 test could not see this.

## Fix (product)
`include/BasicFilters.h:75-83`: the upper bound is now `0.49 * sampleRate`. This keeps the poles well inside the unit circle. It is above the 20 kHz model maximum (`CrossoverEQControls.cpp:37-39`) at every rate from 44.1 kHz up, so no legal setting at normal rates changes. NaN still goes to `minFreq`, and the lower bound is unchanged.
- Both `setLowpass` and `setHighpass` go through `setCoeffs`, so both are covered. All three crossovers in `plugins/CrossoverEQ/CrossoverEQ.cpp:118-132` use those setters.
- Rate change: `CrossoverEQ.cpp:79-89` (`sampleRateChanged`) sets the new rate on all six filters and sets `m_needsUpdate`, so the next `processImpl` recomputes every coefficient through the clamp with the new rate. `CrossoverEQControls.cpp` is unchanged: narrowing the saved model range would change saved projects.
- Realtime: arithmetic only. No allocation, lock or log was added. `BasicFilters.h` is already in `tests/upstream-modifications.txt`.

## Regression tests (`tests/src/core/BasicFiltersSampleRateTest.cpp`)
Kept the two round-1 256-sample tests. Added four, all deterministic (fixed inputs, no timing):
- `aboveNyquistLowpassStaysStableLong`, `aboveNyquistHighpassStaysStableLong`: 8 kHz, 5 kHz and 20 kHz requests, 80,000 samples of impulse, DC, then Nyquist-rate input. Output is finite, peak < 4, and the two requests give identical output.
- `rateChangeLowpassStaysStableLong`, `rateChangeHighpassStaysStableLong`: a filter built at 44.1 kHz with a 5 kHz cutoff and run, then `setSampleRate(8000)` and re-set to 5 kHz, then 80,000 samples. Finite, peak < 4.

The high-pass variants pass with and without the fix (no growth in the high-pass); they are kept as guards for the sibling path. The low-pass variants are the ones that detect the bug.

## Commands and EXIT codes (logs in the run log folder)
| Step | Command | EXIT |
|---|---|---|
| RED build (new tests, old clamp) | `cmake --build build --target BasicFiltersSampleRateTest -j4 > build-red.log 2>&1` | 0 |
| RED test | `ctest -R '^BasicFiltersSampleRateTest$' --output-on-failure > test-red.log 2>&1` (build/tests) | 8: `aboveNyquistLowpassStaysStableLong 'peakA < 4.0f' returned FALSE` (cpp:227); `rateChangeLowpassStaysStableLong 'peak < 4.0f' returned FALSE` (cpp:252) |
| GREEN build (fix) | same target, `build-green.log` | 0 |
| GREEN test | `test-green.log` | 0 |
| 4b save and reverse | `git diff -- include/BasicFilters.h > fix.patch && git apply -R fix.patch` | 0 |
| reverted build / test | `build-revert.log` / `test-revert.log` | 0 / 8 (same two FAIL lines, 12 passed 2 failed) |
| re-apply | `git apply fix.patch` | 0 |
| restored build / test | `build-restored.log` / `test-restored.log` | 0 / 0 |
| header consumers | `cmake --build build --target zene -j4 > build-zene.log 2>&1` | 0 |
| family build | `cmake --build build --target CrossoverEQMuteHistoryTest EqFilterTest FilterPoolTest Lb302FilterMailboxTest -j4 > build-family.log 2>&1` | 0 |
| family test | `ctest -R 'CrossoverEQMuteHistoryTest\|EqFilterTest\|FilterPoolTest\|Lb302FilterMailboxTest\|BasicFiltersSampleRateTest' > test-family2.log 2>&1` | 0 (5 of 5 passed) |
| gates | `feature_check.py <worktree> > gates.log 2>&1` | 0, RESULT: PASS |

## Self-check
- Fails without the fix, passes with it: `test-revert.log` EXIT 8 (two low-pass slots fail), `test-green.log` and `test-restored.log` EXIT 0.
- The red run builds and fails on a behaviour assertion; the tests use only `LinkwitzRiley` API that exists on the base.
- Deterministic: fixed 8000 Hz / 44100 Hz rates, fixed cutoffs, fixed input; no clocks, sleeps or threads.
- Cause and siblings: `setCoeffs` serves both `setLowpass` and `setHighpass`; the rate-change path re-derives coefficients through it (`CrossoverEQ.cpp:79-89`).
- No collateral damage: the new bound (0.49 x rate) exceeds the 20 kHz maximum for rates of 44.1 kHz and above, so saved projects and normal-rate audio are unchanged. Only cutoffs between 0.49 x rate and Nyquist behave differently, and that range was the unstable one. Not verified: output at rates between 8 kHz and 44.1 kHz with a saved cutoff above 0.49 x rate would now be clamped; that is the intended effect.
- Audio thread: no allocation, lock, wait or log added. No control command added, no undo change.
- Not run: TSan (does not run on this box; no shared state touched).

## Other findings
- None.

Delegation: Haiku ran every build and ctest run (RED, GREEN, revert-proof, restore, zene build, test family) and I checked its results against the logs and the patch. I wrote the test and the fix myself.
