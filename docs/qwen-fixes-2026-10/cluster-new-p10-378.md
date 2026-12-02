FIXED

# cluster new-p10-378 — Slice detection normalizes by a raw maximum (divide by zero on silence or a negative-only sample)

## Verdict

**FIXED** — REAL. `SlicerT::findSlices()` tracked the greatest *raw* sample value and then divided
the whole sample by it. For an all-silent sample, and for a negative-only sample containing a
silent frame, that maximum is exactly 0: the division produces inf/NaN, the spectral flux built
from those frames is NaN, every onset comparison is false, and the single remaining slice point
(the end of the sample) is forced to 0 and then to 1. Detection then reports zero slices and a
first slice point at 1.0.

## Code evidence

Pre-fix (reverted in this session, printed in `logs/step-4b.log`):

- `plugins/SlicerT/SlicerT.cpp:436` — `float maxMag = -1;`
- `plugins/SlicerT/SlicerT.cpp:441` — `maxMag = std::max(maxMag, singleChannel[i]);`
  (raw maximum; a silent frame is 0, and 0 is the maximum of any all-negative signal that has one)
- `plugins/SlicerT/SlicerT.cpp:449` — `singleChannel[i] /= maxMag;` (0/0 = NaN, negative/0 = inf)

What the NaN flux then does, also read in this session:

- `plugins/SlicerT/SlicerT.cpp:499` — `if (spectralFlux / prevFlux > 1.0f + m_noteThreshold.value() ...)`
  is false for NaN, so no onset is ever pushed;
- `plugins/SlicerT/SlicerT.cpp:510` — `m_slicePoints.push_back(m_originalSample.sampleSize());`
  leaves one point; `:537-538` then set `[0] = 0` and `[size-1] = 1` on that same element, so the
  vector ends as `{1.0}` and `sliceCount()` (`:364-367`, which needs two points) answers 0.

Consumers checked: `sliceCount()`/`slicePoint()` (`:364-374`, the agent read-back and the panel),
`playNoteImpl` (`:192-201`, `noteIndex > 0 && noteIndex < m_slicePoints.size()`, so `{0,1}` is one
slice over the whole sample), `getMidi()` (`:569-595`, its loop at `:580`), `saveSettings` (`:618-630`). The callers of
`findSlices()` are `updateFile()` (`:602`, reached by `loadFile`, i.e. loading a sample) and
`updateSlices()` (`:614`, the view's "Reset slices" button, `plugins/SlicerT/SlicerTView.cpp:125`).
`loadSettings()` never calls it, so saved projects keep their saved slice points.

## Fix

`plugins/SlicerT/SlicerT.cpp` only, inside `findSlices()`:

- `:440` `float maxMag = 0;`
- `:445` `maxMag = std::max(maxMag, std::abs(singleChannel[i]));` — the peak magnitude is the
  amplitude the normalization wants; it keeps the sign of the sample and can never be negative;
- `:448-454` — an all-silent sample has nothing to normalize by and no onsets to find, so it is one
  slice: `m_slicePoints = {0.f, 1.f};` then `emit dataChanged()` and return. `resetSliceControls()`
  has already run at `:428`, so the one slice starts neutral.

Nothing else changed: the FFT window, the flux ratio, the minimum distance, the 128-point cap, the
zero-crossing snap, `findBPM()`, the audio-thread code (`playNoteImpl`, `acquirePlaybackSlot`,
`deleteNotePluginData`), and all models and commands are untouched. `findSlices()` is a
control/GUI-thread entry point (it emits `dataChanged`), not an audio-path function
(`tests/rt-safety-scope.txt` lists the three render-path functions of this file; `findSlices` is
not one of them), so nothing new runs on the audio thread.

Behaviour outside the bug: for every sample with at least one non-zero frame the normalization
factor keeps its magnitude and sign, and the detector's criterion is a ratio of spectra, so the
detected indices are unchanged. That is asserted, not assumed: `loudSampleKeepsItsDetectedOnset`
passes on the reverted build and on the fixed build (see the RED/GREEN runs below).

## Regression test

New file `tests/src/plugins/SlicerTSliceDetectionTest.cpp`, registered in `tests/CMakeLists.txt`
(a `LMMS_TESTS` entry plus a target block that compiles the plug-in's own `SlicerT.cpp` into the
test, the `SlicerTWaveformTest` precedent) and in `tests/fork-sources.txt` /
`tests/all-sources.txt`. It drives the shipping `findSlices()` and reads the public
`sliceCount()`/`slicePoint()` pair, and installs the frames through `loadSettings`' `sampledata`
— the state a project without its sample file loads — so no private member is touched.

The sample is 16384 frames of 512-frame constant blocks (512 is `findSlices()`'s FFT window), so
each window's spectral flux is exactly its DC magnitude difference and the expected points follow
from the block levels rather than from a tuned signal. No timing, sleeps or threads.

Test matrix:

| Path | Test | Expectation |
|---|---|---|
| Failure — all-silent sample | `silentSampleIsOneSlice` | one slice, points `{0, 1}`, all finite (fails on the original code: `sliceCount()` 0) |
| Failure — negative-only sample with silent frames | `negativeSampleWithSilentFramesMatchesItsPositiveTwin` | the same three points as its positive twin (fails on the original code: 1 point, not 3) |
| Normal path | `loudSampleKeepsItsDetectedOnset` | two slices, onset at frame 8192 (fraction 0.50003), endpoints 0 and 1 — passes before and after, the collateral guard |
| Exhaustion / reconfiguration | — | `findSlices()` has no queue or resource to exhaust; its `sampleSize() <= 1` guard and the 128-point cap are unchanged, and the re-detection entry points (`updateFile`, `updateSlices`) call the same function the test drives |
| Audio thread | — | `findSlices()` is not on the render path; the diff adds no allocation, lock, wait or signal there |
| Platforms | — | only `<cmath>`/`std::abs`, `std::vector` and QtTest; no platform-specific API; the ctest env sets `QT_QPA_PLATFORM=offscreen` |

RED output (`logs/test-1-red.log`, and again `logs/test-3-red-reverted.log` with the fix reverted):

```
FAIL!  : SlicerTSliceDetectionTest::silentSampleIsOneSlice() Compared values are not the same
   Actual   (fixture.slicer.sliceCount()): 0
   Expected (1)                          : 1
FAIL!  : SlicerTSliceDetectionTest::negativeSampleWithSilentFramesMatchesItsPositiveTwin() Compared values are not the same
   Actual   (actual.size())  : 1
   Expected (expected.size()): 3
PASS   : SlicerTSliceDetectionTest::loudSampleKeepsItsDetectedOnset()
```

GREEN (`logs/test-4-green-restored.log`): `100% tests passed out of 5` — the new test and the four
existing SlicerT tests (`SlicerTPlayheadTest`, `SlicerTSliceControlsTest`, `SlicerTWaveformTest`,
`SlicerTZoomTest`).

## Commands and exit codes

`WT` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-378`,
`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-378.r1/logs`. Every command ran in
this session; the exit code is the one in the log's own `EXIT=` line.

| Step | Command | EXIT | Log |
|---|---|---|---|
| Configure the new target | `cmake --build $WT/build --target rebuild_cache -- -j4` | 0 | `build-0-regen.log` |
| RED build (original product code) | `cmake --build $WT/build --target SlicerTSliceDetectionTest -- -j4` | 0 | `build-1-red.log` |
| RED run (must FAIL) | `cd $WT/build/tests && ctest -R SlicerTSliceDetectionTest --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build (fix + family) | `cmake --build $WT/build --target zene slicert SlicerTSliceDetectionTest SlicerTZoomTest SlicerTWaveformTest SlicerTSliceControlsTest SlicerTPlayheadTest -- -j4` | 0 | `build-2-green.log` |
| GREEN run (must PASS) | `cd $WT/build/tests && ctest -R '^(SlicerTSliceDetectionTest\|SlicerTZoomTest\|SlicerTWaveformTest\|SlicerTSliceControlsTest\|SlicerTPlayheadTest)$' --output-on-failure` | 0 | `test-2-green.log` (5/5) |
| 4b: save product diff | `git -C $WT diff -- plugins/SlicerT/SlicerT.cpp > $LOGS/fix.patch` | 0 | `fix.patch`, `step-4b.log` |
| 4b: reverse-apply | `git -C $WT apply -R $LOGS/fix.patch` | 0 | `step-4b.log` |
| 4b: rebuild reverted | `cmake --build $WT/build --target SlicerTSliceDetectionTest -- -j4` | 0 | `build-3-reverted.log` |
| 4b: run reverted (must FAIL) | `cd $WT/build/tests && ctest -R SlicerTSliceDetectionTest --output-on-failure` | 8 | `test-3-red-reverted.log` |
| 4b: re-apply | `git -C $WT apply $LOGS/fix.patch` | 0 | `step-4b.log` |
| 4b: rebuild restored | `cmake --build $WT/build --target zene slicert SlicerTSliceDetectionTest SlicerTZoomTest SlicerTWaveformTest SlicerTSliceControlsTest SlicerTPlayheadTest -- -j4` | 0 | `build-4-restored.log` (recompiles `SlicerT.cpp` for `slicert`, `SlicerTSliceDetectionTest`, `SlicerTZoomTest`, `SlicerTWaveformTest`) |
| 4b: run restored (must PASS) | `cd $WT/build/tests && ctest -R '^(SlicerTSliceDetectionTest\|SlicerTZoomTest\|SlicerTWaveformTest\|SlicerTSliceControlsTest\|SlicerTPlayheadTest)$' --output-on-failure` | 0 | `test-4-green-restored.log` (5/5) |
| Gates | `FEATURE_CHECK_LOG_DIR=$LOGS/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py $WT` | 0 | `gate-1-feature-check.log` |

The gate table (`gate-1-feature-check.log`) is `PASS` on fork-sources, all-sources-reproduce,
no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and file-length
(`RESULT: PASS`, `EXIT=0`).

Note, stated rather than hidden: the very first build invocation (`--target SlicerTSliceDetectionTest`
before the tree had been configured for the new target) printed `make: *** No rule to make target
'SlicerTSliceDetectionTest'` because `--target` does not trigger CMake's regeneration; the
`rebuild_cache` step above fixed that and is what the table records.

## Committed files

- `plugins/SlicerT/SlicerT.cpp` — the fix
- `tests/src/plugins/SlicerTSliceDetectionTest.cpp` — the regression test
- `tests/CMakeLists.txt` — registers the test target
- `tests/fork-sources.txt`, `tests/all-sources.txt` — new test and this report registered
- `tests/upstream-modifications.txt` — reasons for `SlicerT.cpp` and `tests/CMakeLists.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p10-378.md` — this report

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `build-3-reverted.log` EXIT=0, `test-3-red-reverted.log` EXIT=8 (`sliceCount()` 0 vs 1; 1 slice
  point vs 3). Restored: `build-4-restored.log` EXIT=0 (it recompiles the patched `SlicerT.cpp` for
  all four targets that embed it), `test-4-green-restored.log` EXIT=0. The same pair was observed
  before the patch was ever produced (`build-1-red.log` EXIT=0 / `test-1-red.log` EXIT=8, then
  `build-2-green.log` EXIT=0 / `test-2-green.log` EXIT=0).
- **Deterministic.** No wall-clock timing, sleeps or threads. The input is 16384 frames of fixed
  512-frame constant blocks (mostly 0), the FFTW plan is `FFTW_ESTIMATE`, and the assertions are on
  the returned points. No seam or injected clock is needed because the test calls the public
  `findSlices()` and reads `sliceCount()`/`slicePoint()`.
- **Fix at the cause and complete.** The single consumer of `maxMag` is the normalization loop
  (`:461`); it now gets the peak magnitude. `findSlices()`'s callers (`updateFile`, `updateSlices`)
  and its consumers (`sliceCount`, `slicePoint`, `playNoteImpl`, `getMidi`, `saveSettings`) were all
  read and accept `{0,1}`: one slice, base key plays the whole sample, `getMidi` returns one note,
  the save format is unchanged (`totalSlices` 2, `slice_0` 0, `slice_1` 1).
- **No collateral damage.** `loadSettings()` does not call `findSlices()`, so old projects and saved
  slice points load exactly as before; only re-detection changes, and only where the old factor was
  non-positive. For any sample with one non-zero frame the factor keeps its sign and (positive)
  magnitude, and the onset criterion is a ratio of spectra, so the detected indices are identical —
  `loudSampleKeepsItsDetectedOnset` passes on both builds, and the four existing SlicerT tests pass.
  The new `maxMag <= 0.f` check cannot reject a legitimate sample: it fires only when every frame
  is exactly zero (or non-finite), which is exactly the case with no onset to find.
- **ALREADY-FIXED / FALSE-POSITIVE evidence item.** Not claimed: the verdict is FIXED, and the
  original lines are quoted above and recorded in `logs/step-4b.log` after the reverse-apply.
- **Undo and commands.** No command or undo path is touched; no `ControlCommands*` file changed, so
  the snapshot canary is unmoved. `findSlices()` writes no model and starts no transaction, exactly
  as before.
- **Realtime.** The diff is inside `findSlices()`, a control/GUI-thread function that already emits
  `dataChanged()` and allocates its vectors; the render path (`playNoteImpl`,
  `acquirePlaybackSlot`, `deleteNotePluginData`) is untouched. The one addition, `m_slicePoints =
  {0.f, 1.f}`, runs on that same control thread on the all-silent path only.
- **Qt 5.15 / MSVC / macOS.** No Qt API added at all (only `<cmath>`, `std::abs`, `std::vector`,
  and QtTest/QDomDocument in the test, all Qt 5-compatible).

## Other findings

- `SlicerT::getMidi()` (`plugins/SlicerT/SlicerT.cpp:569`) loops `i < m_slicePoints.size() - 1`
  without a size guard; an empty `m_slicePoints` (after `SlicerTView::clearSlices()` at
  `plugins/SlicerT/SlicerTView.cpp:230`, or the `sampleSize() <= 1` early return at
  `plugins/SlicerT/SlicerT.cpp:426`) would underflow the loop bound. Out of scope here; not changed.
- The same `sampleSize() <= 1` early return leaves the previous sample's slice points in place when
  a one-frame sample is loaded. Out of scope here; not changed.
