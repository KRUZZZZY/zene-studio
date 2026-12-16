FIXED

# Cluster 5109: LRA percentile targets select the wrong windows

## Verdict and cause

REAL, fixed. `shortTermSpreadAbove()` floored both percentile targets
(`static_cast<std::uint64_t>(0.10 * surviving)` and `0.95 * surviving`), and the
low scan used a strictly-greater comparison. With 10 surviving short-term
windows the targets were 1 and 9, so the scans returned the 2nd window for the
10th percentile and the 9th for the 95th (found at
`src/core/LufsMeter.cpp:423-432` before the fix, historical finding lines
399-402 in the patrol copy). A programme whose spread lives in the extreme
windows therefore under-reported its loudness range.

## Fix

- `src/core/LufsMeter.cpp:430-431`: nearest-rank targets in integer arithmetic,
  `lowTarget = (surviving + 9) / 10` (ceil of 10%) and
  `highTarget = (19 * surviving + 19) / 20` (ceil of 95%). Integer form avoids
  a mathematically exact multiple (e.g. 95 of 100) drifting to the next rank
  through floating-point rounding. Both ranks are at least 1, so a single
  surviving window gives a range of 0.
- `src/core/LufsMeter.cpp:442-455` and `include/LufsMeter.h:251-253`:
  `shortTermBinAtCount()` now uses one comparison, `seen >= target`, for both
  percentiles (the `strictly` parameter is removed; header and definition
  changed together). Both callers are the two in `shortTermSpreadAbove()`
  (`src/core/LufsMeter.cpp:435,437`); there are no other callers.
- No other percentile calculation exists in the meter path: `LoudnessReport`
  only delegates to `loudnessRangeLu()` (`include/LoudnessReport.h:144`).

## Regression test

`tests/src/core/LufsMeterTest.cpp:341`
`loudnessRangePercentileRanksUseCeilForTenWindows`: feeds 3.0 s at -40 dBFS
then 0.9 s at -20 dBFS. That is exactly ten surviving 3 s short-term windows:
the first pure-quiet near -40 LUFS, the ninth near -25.6 LUFS, the tenth near
-25.1 LUFS; all remain above the -20 LU relative gate. The correct
nearest-rank range is roughly 15 LU; the floored code measures 8.05 LU. The
test asserts `12 < range < 18`, so it fails on the old ranks at the assertion
about the reported behaviour (not a build failure) and passes with the fix.

## Commands run this session (logs in the 5109.r1 log folder)

| Command | EXIT | Result |
|---|---:|---|
| `cmake --build build --target LufsMeterTest -j4 > .../build-1.log 2>&1` | 0 | built (RED build, test only) |
| `ctest -R LufsMeterTest --output-on-failure > .../test-1.log 2>&1` (from `build/tests`) | 8 | FAIL: `ten-window LRA 8.05 LU` at `LufsMeterTest.cpp:353`; other 16 checks passed |
| `cmake --build build --target LufsMeterTest -j4 > .../build-2.log 2>&1` | 0 | built with fix |
| `ctest -R LufsMeterTest --output-on-failure > .../test-2.log 2>&1` | 0 | `100% tests passed out of 1` |
| `cmake --build build --target zene -j4 > .../build-3.log 2>&1` | 0 | `zene` rebuilt after the header change |
| `git diff -- src/core/LufsMeter.cpp include/LufsMeter.h > .../fix.patch` | 0 | patch saved |
| `git apply -R .../fix.patch` | 0 | product fix reversed, test kept |
| `cmake --build build --target LufsMeterTest -j4 > .../build-4-reversed.log 2>&1` | 0 | built without fix |
| `ctest -R LufsMeterTest --output-on-failure > .../test-4-reversed.log 2>&1` | 8 | FAIL again: `ten-window LRA 8.05 LU` (16 passed, 1 failed) |
| `git apply .../fix.patch` | 0 | product fix restored |
| `cmake --build build --target LufsMeterTest zene -j4 > .../build-5-restored.log 2>&1` | 0 | built with fix |
| `ctest -R LufsMeterTest --output-on-failure > .../test-5-restored.log 2>&1` | 0 | `100% tests passed out of 1` |
| `cmake --build build --target LoudnessReportTest MeterTapTest -j4 > .../build-6-related.log 2>&1` | 0 | related targets built |
| `ctest -R 'LoudnessReportTest\|MeterTapTest' --output-on-failure > .../test-6-related.log 2>&1` | 0 | related tests passed |
| `python3 .../feature_check.py <worktree> > .../feature-check-1.log 2>&1` | 0 | `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

## Self-check

- Red/green proof: the new test fails without the product change (EXIT=8,
  assertion `ten-window LRA 8.05 LU` in `test-1.log` and again in
  `test-4-reversed.log` with only the product patch reversed via
  `git apply -R`) and passes with it (EXIT=0 in `test-2.log` and
  `test-5-restored.log` after `git apply`). No skip or expectation-failure
  macro is used.
- Deterministic: the test feeds generated 1 kHz sine buffers at a fixed
  48000 Hz through the public API. No wall clock, sleep, randomness or thread
  is involved; the window count follows from the fixed sub-block arithmetic
  (3.0 s = 30 sub-blocks makes the first short-term window, +0.9 s adds nine).
- Complete, siblings checked: both percentile targets and both scans are
  changed consistently (`seen >= rank` for the 10th and 95th). The only
  callers of `shortTermBinAtCount()` are the two calls in
  `shortTermSpreadAbove()`; `LoudnessReport` has no percentile of its own and
  delegates to `loudnessRangeLu()`. Exhaustion paths are unchanged: no
  surviving window still returns `MinusInfinity` before the targets are
  computed (`src/core/LufsMeter.cpp:419`), and one surviving window now maps
  both ranks to 1.
- No collateral damage: only the two rank formulas and the scan comparison
  changed. Gating, binning, integrated/momentary/short-term loudness and PLR
  are untouched; `LoudnessReportTest` and `MeterTapTest` still pass
  (EXIT=0). No saved data holds the histogram, and nothing is serialized, so
  old projects load exactly as before.
- Realtime/undo/commands: the change is in the `loudnessRangeLu()` query path
  (already a scan over the fixed bins), not in `processBlock()`; it adds no
  allocation, lock, log or control command, so the audio thread and undo are
  unaffected. Local TSan does not run on this box; the change adds no shared
  state and no cross-thread access (plain integer arithmetic on a local
  count), so there is nothing new to race on.
- Registration: no new product files; the three changed files were already
  registered, and `feature_check.py` passes (EXIT=0, `RESULT: PASS`).
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable - the verdict is
  FIXED, and the defect was reproduced on this branch before the change
  (8.05 LU in `test-1.log`).

## Other findings

None noticed in this area.
