FIXED

# new-p14-318: slice edits can create zero-length slices

## Verdict: REAL

Before the fix, `plugins/SlicerT/SlicerTWaveform.cpp` (`mouseMoveEvent`, `UIObjects::SlicePoint` case) clamped a dragged
interior slice point only to `[0, 1]`. Dragging it onto an endpoint or past a neighbour therefore gave two equal (or
crossed) points. `mouseDoubleClickEvent` inserted at the clicked position without looking for an existing point, so a
double click on a marker duplicated it. A duplicate leaves a zero-width interval that a note selects but that has no audio.

## Fix

All in `plugins/SlicerT/SlicerTWaveform.cpp`:
- `minSliceGap()` is one sample frame in normalised units (floor 1e-6).
- `clampBetweenNeighbours()` keeps the dragged point strictly between its neighbours. If the neighbours are already
  closer than two gaps (for example a project loaded that way), the point stays put.
- `isTooCloseToAPoint()` makes `mouseDoubleClickEvent` ignore a double click within one frame of an existing point.
  A double click elsewhere inserts and splits as before.
- Nothing runs on the audio thread: this is GUI event code only. The save format, undo and commands are untouched, and no
  control command was added. `publishPlaybackSnapshot()` and `dataChanged()` are called exactly as before.
- Registered in `tests/upstream-modifications.txt`.

## Regression tests (`tests/src/plugins/SlicerTWaveformTest.cpp`)
- `draggingOntoAnEndpointKeepsSlicesNonEmpty` drags the middle marker past the last endpoint (and past the first).
  It asserts that 3 slice points remain and that they are strictly increasing.
- `doubleClickingOnAMarkerDoesNotDuplicateIt` double-clicks exactly on `slice_1` (0.5) and asserts that `sliceCount()` is still 2.

Both drive real `QMouseEvent`s through the existing widget and use no timers.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-318.r1/logs)
- RED, fix absent (before editing): `cmake --build build --target SlicerTWaveformTest -j4` gave EXIT=0 (build-red.log).
  `cd build/tests && ctest -R SlicerTWaveformTest --output-on-failure` gave EXIT=8 (test-red.log). 2 tests failed:
  `draggingOntoAnEndpointKeepsSlicesNonEmpty` ('s1 < s2' returned FALSE, SlicerTWaveformTest.cpp:238) and
  `doubleClickingOnAMarkerDoesNotDuplicateIt` (sliceCount 3, expected 2, :257).
- GREEN, fix present: same build gave EXIT=0 (build-green.log). `ctest -R SlicerT --output-on-failure` gave EXIT=0, 6/6
  passed (test-green.log). The sibling targets SlicerTPlayheadTest, SlicerTSliceControlsTest,
  SlicerTSampleSwapGuiTest, SlicerTSliceDetectionTest and SlicerTZoomTest had to be built first; all builds were EXIT=0.
- 4b: `git diff -- plugins/SlicerT/SlicerTWaveform.cpp > logs/fix.patch && git apply -R logs/fix.patch` gave EXIT=0.
  Rebuild gave EXIT=0 (build-4b-red.log). `ctest -R SlicerTWaveformTest` gave EXIT=8 (test-4b-red.log), with the same two
  tests failing. `git apply logs/fix.patch` gave EXIT=0. Rebuild gave EXIT=0 (build-4b-green.log). `ctest -R SlicerT`
  gave EXIT=0 with 6/6 passed (test-4b-green.log).
- Gates: `feature_check.py <worktree>` gave EXIT=0, RESULT: PASS (all eight rows PASS; gates-1.log).

## Self-check
- Regression test fails without the fix and passes with it: shown above (EXIT=8, then EXIT=0).
- The test does not depend on helpers that the fix adds: it uses only the widget's mouse events and the `SlicerT` API
  already on the branch.
- Siblings checked: the right-click deletion path, endpoint immobility and `mouseReleaseEvent` (sorting) are unchanged.
  Sorting on release is now a no-op for drags because the drag can no longer cross a neighbour.
- Old projects load as before: only the GUI editing paths changed, not `loadSettings` or `saveSettings`.
- Files with no sample loaded (`sampleSize` <= 1): `minSliceGap` clamps the denominator to 1, so there is no division by zero.
- No new test skips. Test functions are small, with CCN at most 3.

## Other findings
- Slice points that were already coincident in a loaded project are not repaired, only prevented from being created. That
  is outside this bug.

Delegation: Haiku ran every build and ctest run (RED, GREEN, 4b red, 4b green and the sibling target builds). I read the
logs and the failing assertions, wrote the test and the fix, ran the gates, and wrote the report myself.
