FIXED

# cluster new-p15-241 - AAF builder placement arithmetic can overflow

## Verdict: REAL
- `src/core/AafImportBuild.cpp` (before): `at()` computed `frames - options.shiftFrames` unchecked, and `buildClip` tested
  `start + length > MaxSongLength` unchecked and narrowed `start` to `tick_t`.
- A second source of the same defect: `aafTicksFromFrames` (`src/core/AafImportModel.cpp`) called `std::llround` on a
  value int64 cannot hold. That result is unspecified (INT64_MIN on x86), so an enormous length at a low sample rate became a
  one-tick clip (`std::max(1, span)`) and was accepted. `include/AafImport.h` takes the model from parsed AAF files, so
  positions, lengths and the sample rate are untrusted.

## Fix
- `src/core/AafImportBuild.cpp` `Placement::at`: `qSubOverflow`; on overflow the shifted value saturates to the side
  the true result lies on, so the range check refuses it. Markers use the same `at()`, so they are fixed too.
- `buildClip`: `start < 0 || start > MaxSongLength` first, then `qAddOverflow(start, length, &end)`, then `end > MaxSongLength`.
- `src/core/AafImportModel.cpp` `aafTicksFromFrames`: saturates to INT64_MAX / INT64_MIN instead of calling llround on an
  out-of-range value. In-range results are unchanged (`std::round` is what `llround` computes).
- Callers/siblings: `span` and `at` are used by `editsFor`, `placeSource`, `buildClip` and `buildMarkers`; fades are clamped
  by `lengthTicks` (`std::min`) and a saturated span only produces a `beyondSongLength` clip, so those stay unreachable.
  `aafTicksFromFrames` has no other product caller (`AafImportTest.cpp` only).
- Behaviour for ordinary imports is unchanged (`aSmallAafStillLands`, and the 19 existing AafImportTest cases pass).
- Realtime: import code, never on the audio thread. No control command added. No Song/Undo/Transport file touched.

## Regression test
`tests/src/core/AafImportOverflowTest.cpp` (new file: AafImportTest.cpp's counted length would have passed the 500-line cap;
registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`).
- `aShiftThatWrapsIsRefusedNotPlaced`: position INT64_MIN, shift INT64_MAX (wraps to 1 -> tick 0): clip and marker refused.
- `aLengthInt64CannotHoldIsRefused`: 1 frame/s, length INT64_MAX/2: refused, not a one-tick clip.
- `aSmallAafStillLands`: ordinary clip still lands.
Deterministic: no timing, no threads.

## Commands (EXIT codes from the logs in the run's log folder)
| step | command | EXIT |
|---|---|---|
| RED (fix reverted) build | `cmake --build build --target AafImportOverflowTest -j4` (build-6-mutant.log) | 0 |
| RED run | `cd build/tests && ctest -R AafImportOverflowTest --output-on-failure` (test-6-mutant.log) | 8 (2 tests FAIL, small-AAF case passes) |
| 4b revert | `git diff -- src/core/AafImportBuild.cpp src/core/AafImportModel.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b reapply | `git apply fix.patch` | 0 |
| GREEN build | `cmake --build build --target AafImportOverflowTest AafImportTest -j4` (build-7.log) | 0 |
| GREEN run | `ctest -R 'AafImport(Overflow)?Test' --output-on-failure` (test-7.log) | 0 (2/2 passed) |
| gates | `python3 .../feature_check.py <worktree>` (gates-3.log) | 0, RESULT: PASS |

An earlier RED/GREEN with the test inside AafImportTest.cpp (test-1.log red, exit 8; test-3.log green, exit 0) was moved to the
new file because of the file-length gate; the 4b proof above is for the final test.
AafImportMenuTest shows "Not Run" under `ctest -R AafImport` because its executable is not built in this tree; I did not build it.

## Self-check
- Fails without / passes with the fix: RED exit 8 (aShiftThatWrapsIsRefusedNotPlaced and aLengthInt64CannotHoldIsRefused FAIL, test-6-mutant.log); GREEN exit 0 (test-7.log); revert/reapply via fix.patch both exit 0.
- Deterministic: fixed int64 constants (INT64_MIN/MAX, sample rate 1 and 48000) fed to buildAafSession; no timing, sleeps or threads.
- Cause and completeness: the three unchecked operations (`AafImportBuild.cpp` at(), buildClip end test, `aafTicksFromFrames` llround) are all fixed; markers share `at()`; other `span` users clamp by the clip length or are reached only after the range check.
- No collateral damage: in-range results are identical (std::round on the same long double); the new refusals only trigger for values beyond MaxSongLength or int64, which were already refused or wrapped. Nothing saved or loaded is touched (builder only). The 19 existing AafImportTest cases pass.
- Not an ALREADY-FIXED / FALSE-POSITIVE verdict.

Delegation: none. Haiku was unavailable this session and the work was small enough to do directly; I ran the builds and tests myself.

## Other findings
- None.
