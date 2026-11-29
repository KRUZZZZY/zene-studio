FIXED

# cluster new-p14-280: the sample editor's zoom span arithmetic overflowed near the largest source

Verdict: **REAL** (fixed). The zoom spans were narrowed to `int` before the clamp, and `zoomToSelection()`'s
padding was summed in `int`, so a source near `INT_MAX` frames made both wrap. Fixed at the cause: the arithmetic
now lives in `sampleeditor::detail` helpers that work in `qint64`, and `setView` clamps in `qint64` before storing.

## Evidence that the bug was real

The finding's line numbers are exactly the pre-fix code at the branch base `34b5e30a2`
(`git show 34b5e30a2:src/gui/SampleSelectionView.cpp`):

```
115: void SampleSelectionView::setView(int first, int span)
117: 	const int least = std::min(m_frames, std::max(1, width()));
118: 	span = std::clamp(span, least, std::max(least, m_frames));
120: 	m_viewFrom = std::clamp(first, 0, std::max(0, m_frames - viewFrames()));
124: void SampleSelectionView::zoomBy(double factor, int anchorX)
127: 	const int anchor = frameAt(anchorX);
128: 	const int span = static_cast<int>(std::lround(viewFrames() / factor));
129: 	setView(anchor - static_cast<int>(std::lround(static_cast<double>(anchorX) / std::max(1, width()) * span)), span);
132: void SampleSelectionView::zoomToSelection()
```

- `zoomToSelection()` (line 133-137 at the base): `const int pad = (to() - from()) / 20;` then
  `setView(from() - pad, to() - from() + 2 * pad)` - signed `int` addition that overflows when the selection is
  longer than about `INT_MAX / 1.1` frames.
- `zoomBy()` line 128: `viewFrames() / factor` is a `double` well past `INT_MAX` for a zoom out near the largest
  source, and `static_cast<int>` narrows it. `setView`'s clamp then sees a negative span and clamps it up to
  `least` (a frame a pixel), i.e. the maximum zoom-in: "the view can jump to a tiny span".
- Reachable frame counts: `m_frames` is `sampleeditor::detail::representableFrameCount(clip->sample().sampleSize())`
  (`src/gui/SampleSelectionView.cpp:61-63`), and `INT_MAX` frames is representable by contract - the existing test
  `SampleEditorDialogTest::sampleFrameCountsBeyondIntAreRejected` asserts `representableFrameCount(INT_MAX)` is
  `INT_MAX` and only `INT_MAX + 1` is refused.
- Every zoom entry point funnels through those two functions: Ctrl+wheel and Ctrl+Plus/Minus
  (`src/gui/SampleSelectionView.cpp` `wheelEvent`, `zoomKey`), the dialog's Zoom In / Zoom Out / Zoom to Selection /
  Show All buttons (`src/gui/SampleEditorDialog.cpp` `buildZoom`), and `window.sample_editor`'s `zoom` argument
  (`src/gui/ControlCommandsSampleEditor.cpp:46-56 applyZoom`).

RED, observed this session with the regression test against the pre-fix arithmetic (log
`test-2-red.log`, EXIT=8; reproduced again in `test-4b-red.log` with the fix reversed):

```
FAIL!  : SampleEditorDialogTest::zoomSpansOfTheLargestSourceStayInsideIt() Compared values are not the same
   Actual   (sampleeditor::detail::zoomedSpan(frames, 0.8)): -1610612737
FAIL!  : SampleEditorDialogTest::zoomingOutPastTheSourceKeepsTheWholeView() Compared values are not the same
   Actual   (view->viewFrom()): 43238
FAIL!  : SampleEditorDialogTest::zoomToSelectionPadsInAWiderType() Compared values are not the same
   Actual   (span)                                 : -1932735285
```

Notably `viewFrom` 43238 on a 44100-frame clip: the zoom-out wrapped to a negative span and the view jumped to a
frame-a-pixel window, exactly the reported symptom. `selectionViewSpan(0, INT_MAX)` should be 2361238011 and came
back as -1932735285.

## The fix

- `include/SampleEditorDialog.h:72-99` - `sampleeditor::detail` gained the zoom arithmetic as pure functions next to
  the existing `representableFrameCount`:
  - `zoomedSpan(viewFrames, factor)` returns `qint64`; it computes in `double`, clamps to
    `std::numeric_limits<int>::max()` *before* any integer conversion (so an absurd factor cannot narrow), and
    otherwise rounds in the wide type. `!(raw < max)` also sends NaN/infinity to the clamp.
  - `selectionPad(from, to)` and `selectionViewSpan(from, to)` return `qint64`; the pad is the same twentieth either
    side and the padded span is summed in `qint64`.
  - `setView(qint64 first, qint64 span)` (declaration `include/SampleEditorDialog.h:153`) clamps both in `qint64` and
    only converts to `int` after the clamp, so the stores cannot truncate.
- `src/gui/SampleSelectionView.cpp:115-138` - `setView`, `zoomBy` and `zoomToSelection` call the helpers; the wheel
  scroll's `static_cast<int>` mid-expression (`wheelEvent`) is gone as well, since `setView` now takes `qint64`.
- Ordinary frame counts are untouched: a zoom out of a 44.1 kHz source still asks for 88200 frames and is clamped by
  `setView` to the source exactly as before, and a 1-second selection still pads by a twentieth either side
  (asserted in the new test).

## Regression test

`tests/src/gui/SampleEditorDialogTest.cpp` (the existing test file for this area), three new slots:

- `zoomSpansOfTheLargestSourceStayInsideIt` (line 503) - `zoomedSpan` at `INT_MAX` frames: a 0.8 notch out and a
  1e-9 zoom out both stay the whole source; `2.0` halves it; `44100, 0.5` still yields 88200 (unchanged behaviour);
  zero frames and a zero factor yield 0.
- `zoomingOutPastTheSourceKeepsTheWholeView` (line 517) - drives the widget itself: `zoomBy` with a factor that asks
  for one frame more than an `int` holds leaves `viewFrom() == 0` and `viewFrames() == frames()`, and an ordinary
  `zoomBy(2.0)`/`zoomBy(0.5)` pair still halves and restores the view.
- `zoomToSelectionPadsInAWiderType` (line 533) - `selectionPad(0, INT_MAX)` and `selectionViewSpan(0, INT_MAX)` are
  the wide values (the span exceeds `INT_MAX`), while `100..300` still pads by 10 and an empty selection yields 0.

The seam commit (`6589d92e43`) moved the arithmetic into the helpers *unchanged* first, so reversing only the fix
leaves a compiling RED build (the same shape cluster new-p10-343 used for `SampleBuffer::base64SourceBytes`).
Neither helper allocates, so the test needs no two-billion-frame buffer.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-280.r1/logs)

- Seam build: `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest -j4` -> `build-1-seam.log`, EXIT=0.
- Baseline with the seam, old test file: `cd build/tests && ctest -R 'SampleEditor' --output-on-failure` ->
  `test-1-baseline.log`, EXIT=0 (2/2 passed: SampleEditorDialogTest, SampleEditorDocsTest) - the extraction changed
  no behaviour.
- RED: `cmake --build build --target zene SampleEditorDialogTest -j4` -> `build-2-red.log` BUILD_EXIT=0;
  `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` -> `test-2-red.log` TEST_EXIT=8
  (the three failures quoted above).
- GREEN: `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest -j4` -> `build-3-green.log`
  BUILD_EXIT=0; `ctest -R 'SampleEditor'` -> `test-3-green.log` TEST_EXIT=0 (2/2 passed).
- 4b (unpiped, `4b.log`):
  - `git diff -- include/SampleEditorDialog.h src/gui/SampleSelectionView.cpp > .../fix.patch` (33 lines)
  - `git apply -R .../fix.patch` -> REVERT_EXIT=0
  - `cmake --build build --target zene SampleEditorDialogTest -j4` -> `build-4b-reverted.log` BUILD_RED_EXIT=0
  - `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` -> `test-4b-red.log` TEST_RED_EXIT=8
  - `git apply .../fix.patch` -> APPLY_EXIT=0
  - `cmake --build build --target zene SampleEditorDialogTest -j4` -> `build-4b-restored.log` BUILD_GREEN_EXIT=0
  - `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` -> `test-4b-green.log` TEST_GREEN_EXIT=0
    (1/1 passed)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `gates.log`,
  GATES_EXIT=0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

- GUI harness in the real binary: `QT_QPA_PLATFORM=offscreen python3 .../logs/gui-drive.py <worktree>/build/zene
  .../logs/ui` -> `gui-drive.log`, GUI_DRIVE_EXIT=0. It lands a bounced audio clip (`bounce.land`), opens the Sample
  Editor through `window.sample_editor` and drives its view with `zoom: selection` -> `out` -> `out` -> `all`,
  then captures `window.screenshot {window: "active"}`. Replies (clip-14, 75600 frames):
  `selection` view 419..1212, `out` 23..1609, `out` 0..3172, `all` 0..75600 - `zoomBy`/`zoomToSelection`/`showAll`
  in the shipped binary, widening as they should.
  Screenshots `ui/sample-editor-zoom-selection.png` (sha256 b2e149b6...) and `ui/sample-editor-zoom-all.png`
  (sha256 e0081699...). The near-`INT_MAX` state itself is proven by the unit test: a 2-billion-frame clip cannot be
  loaded in a GUI session, and the keyboard/wheel driving of the widget is in
  `zoomingOutPastTheSourceKeepsTheWholeView`.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | zoom in/out and zoom to a 1 s selection, view halves/doubles/pads by a twentieth | `zoomingOutPastTheSourceKeepsTheWholeView`, `zoomToSelectionPadsInAWiderType`, existing `theWaveformZoomsAndItsEdgesDrag`, `theWaveformTakesKeysForCursorRangeZoomAndEdit` |
| failure | a zoom factor that asks for more than an `int` holds, and more than the source | `zoomedSpan(44100, ...)` cases, `zoomBy(pastIntMax)` |
| exhaustion / limits | `INT_MAX` frames: a notch out, 1e-9 out, a whole-source selection padded | `zoomSpansOfTheLargestSourceStayInsideIt`, `zoomToSelectionPadsInAWiderType` |
| reconfiguration | a new clip or a new length resets the selection and the view | existing `setClip` behaviour, unchanged |
| audio thread | none: the change is GUI-only, the helpers are pure, nothing new is called from a render path | diff touches `src/gui/` and one header only |
| platform | `qint64`, `double`, `<cmath>`, `<limits>` and `std::max`/`std::clamp`; no Qt-6-only API | builds with the Qt 6 tree here; no new Qt API used |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, with exit codes:
  reverse patch REVERT_EXIT=0, rebuild BUILD_RED_EXIT=0, `ctest` TEST_RED_EXIT=8 (three named failures with the
  pre-fix values); apply APPLY_EXIT=0, rebuild BUILD_GREEN_EXIT=0, `ctest` TEST_GREEN_EXIT=0. Logs
  `4b.log`, `test-4b-red.log`, `test-4b-green.log`.
- **The test is deterministic.** No wall clock, no sleeps, no threads: the seam is
  `sampleeditor::detail::zoomedSpan/selectionPad/selectionViewSpan`, pure functions of their arguments, and the
  widget test feeds `zoomBy` a factor computed from the clip's own frame count
  (`frames / (INT_MAX + 1)`), so it does not depend on the widget's pixel width for its failure.
- **The fix is at the cause and complete.** Every caller was checked: `zoomBy` (`wheelEvent` 1.25/0.8, `zoomKey`
  2.0/0.5, `buildZoom` buttons, `window.sample_editor` zoom in/out) and `zoomToSelection` (button and command) go
  through the one helper pair, and `showAll`/the wheel scroll pass `qint64` into the same `setView`, which now clamps
  in `qint64` before any store. The header declaration and the definition changed together and every target that
  includes `SampleEditorDialog.h` was rebuilt and run: `zene`, `SampleEditorDialogTest`, `SampleEditorDocsTest`.
- **No collateral damage.** No serialisation, save format, command schema or undo path changed; only the two zoom
  functions' intermediate types. Ordinary spans are identical (88200 for a half zoom out of 44.1 kHz, and the
  `theWaveformZoomsAndItsEdgesDrag` / `theWaveformTakesKeysForCursorRangeZoomAndEdit` / `SampleEditorDocsTest`
  assertions still pass). No new limit rejects a caller: the clamp is exactly the `INT_MAX`-frame ceiling
  `representableFrameCount` already enforces, so nothing that was accepted before is refused.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, with the pre-fix code and the
  RED values quoted above.

## Other findings

- Not fixed here: `paintEvent` computes the thumbnail's whole-source rectangle as
  `std::lround(m_frames * scale)` (`src/gui/SampleSelectionView.cpp:157`). With `m_frames` at `INT_MAX` and a
  zoomed-in view that rectangle's width also exceeds `int`; it is only used for painting and stayed out of this
  finding's scope, but it is the same class of narrowing.
- Not fixed here: `SampleThumbnail`'s cache is built from the clip's whole buffer (`setClip`), so opening the editor
  on a source near `INT_MAX` frames allocates proportionally - a memory cost, not this arithmetic bug.
