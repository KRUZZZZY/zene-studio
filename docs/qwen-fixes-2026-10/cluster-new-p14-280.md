FIXED

# cluster new-p14-280: the sample editor's zoom span arithmetic overflowed near the largest source

Verdict: **REAL** (fixed). The zoom spans were narrowed to `int` before the clamp, and `zoomToSelection()`'s
padding was summed in `int`, so a source near `INT_MAX` frames made both wrap. Fixed at the cause: the arithmetic
now lives in `sampleeditor::detail` helpers that work in `qint64`, and `setView` clamps in `qint64` before storing.
Round 2 (below) adds the GUI proof the reviewer asked for: the waveform's own zoom controls driven on the largest
source, with the before/after screenshots.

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
133: {
134: 	if (to() <= from()) { return; }
135: 	const int pad = (to() - from()) / 20;
136: 	setView(from() - pad, to() - from() + 2 * pad);
```

- `zoomToSelection()` (line 135-136): signed `int` addition that overflows when the selection is longer than about
  `INT_MAX / 1.1` frames.
- `zoomBy()` line 128: `viewFrames() / factor` is a `double` well past `INT_MAX` for a zoom out near the largest
  source, and `static_cast<int>` narrows it. `setView`'s clamp then sees a negative span and clamps it up to
  `least` (a frame a pixel), i.e. the maximum zoom-in: "the view can jump to a tiny span".
- Reachable frame counts: `m_frames` is `sampleeditor::detail::representableFrameCount(clip->sample().sampleSize())`
  (`src/gui/SampleSelectionView.cpp:61-63`), and `INT_MAX` frames is representable by contract - the existing test
  `SampleEditorDialogTest::sampleFrameCountsBeyondIntAreRejected` asserts `representableFrameCount(INT_MAX)` is
  `INT_MAX` and only `INT_MAX + 1` is refused.
- Every zoom entry point funnels through those two functions: Ctrl+wheel and Ctrl+Plus/Minus
  (`wheelEvent`, `zoomKey`), the dialog's Zoom In / Zoom Out / Zoom to Selection / Show All buttons
  (`src/gui/SampleEditorDialog.cpp` `buildZoom`), and `window.sample_editor`'s `zoom` argument
  (`src/gui/ControlCommandsSampleEditor.cpp:46-56 applyZoom`).

RED, observed with the regression tests against the pre-fix arithmetic (round 1: `test-2-red.log` EXIT=8; round 2,
fix reversed: `test-2-red.log` EXIT=8):

```
FAIL!  : SampleEditorDialogTest::zoomSpansOfTheLargestSourceStayInsideIt() Compared values are not the same
   Actual   (sampleeditor::detail::zoomedSpan(frames, 0.8)): -1610612737
FAIL!  : SampleEditorDialogTest::zoomingOutPastTheSourceKeepsTheWholeView()
   Actual   (view->viewFrom()): 43238
FAIL!  : SampleEditorDialogTest::zoomToSelectionPadsInAWiderType()
   Actual   (span)                                 : -1932735285
FAIL!  : SampleEditorDialogTest::zoomingOutTheLargestSourceWithTheKeyboardKeepsAllOfItVisible()
   Actual   (view->viewFrom()): 1073741824
FAIL!  : SampleEditorDialogTest::zoomingOutTheLargestSourceWithTheButtonKeepsAllOfItVisible()
   Actual   (view->viewFrom()): 1073741824
```

`viewFrom` 43238 on a 44100-frame clip and 1073741824 on the largest source: the zoom-out wrapped to a negative
span and the view jumped to a frame-a-pixel window. `selectionViewSpan(0, INT_MAX)` should be 2361238011 and came
back as -1932735285.

## The fix

- `include/SampleEditorDialog.h:72-99` - `sampleeditor::detail` gained the zoom arithmetic as pure functions next to
  the existing `representableFrameCount`:
  - `zoomedSpan(viewFrames, factor)` returns `qint64`; it computes in `double`, clamps to
    `std::numeric_limits<int>::max()` *before* any integer conversion (so an absurd factor cannot narrow), and
    otherwise rounds in the wide type. `!(raw < max)` also sends NaN/infinity to the clamp.
  - `selectionPad(from, to)` and `selectionViewSpan(from, to)` return `qint64`; the pad is the same twentieth either
    side and the padded span is summed in `qint64`.
  - `setView(qint64 first, qint64 span)` (declaration `include/SampleEditorDialog.h:158`) clamps both in `qint64` and
    only converts to `int` after the clamp, so the stores cannot truncate.
- `src/gui/SampleSelectionView.cpp:127-150` - `setView`, `zoomBy` and `zoomToSelection` call the helpers; the wheel
  scroll's `static_cast<int>` mid-expression (`wheelEvent`) is gone as well, since `setView` now takes `qint64`.
- Ordinary frame counts are untouched: a zoom out of a 44.1 kHz source still asks for 88200 frames and is clamped by
  `setView` to the source exactly as before, and a 1-second selection still pads by a twentieth either side.

## Round 2: the GUI proof the reviewer asked for

Send-back: *"the screenshots show ordinary-size zoom states reached through the control command, not the changed
near-INT_MAX behavior driven through the zoom widgets ... provide GUI proof that drives the relevant zoom control
itself and visibly demonstrates the corrected behavior at the overflow boundary, with a reproducible fixture or
suitable test seam."*

- **Reproducible fixture seam** - `SampleSelectionView::setSourceFrames(int)`
  (`include/SampleEditorDialog.h:121`, `src/gui/SampleSelectionView.cpp:91-100`): the largest source the editor
  accepts cannot exist as a buffer (`INT_MAX` stereo frames is 16 GB), so the view states the frame count it draws
  (clamped to `representableFrameCount()`'s limit) and resets the selection and the view exactly as a new clip
  length does. A later `setClip()` behaves as before; nothing changes for a clip set through `setClip()`.
- **The controls themselves**, three new slots in `tests/src/gui/SampleEditorDialogTest.cpp`, each on a source of
  `INT_MAX` frames with the last tenth selected:
  - `zoomingOutTheLargestSourceWithTheKeyboardKeepsAllOfItVisible` (line 571): `QTest::keyClick(view, Qt::Key_Minus,
    Qt::ControlModifier)` - the waveform's own Ctrl+Minus (`keyPressEvent` -> `zoomBy(0.5, ...)`). Asserts the whole
    source still shows (`viewFrom() == 0`, `viewFrames() == INT_MAX`), the accessible readout says
    "showing 2147483647 frames from 0", and - reading the pixels the person sees - the selection's tint is not over
    the view's left quarter.
  - `zoomingOutTheLargestSourceWithTheButtonKeepsAllOfItVisible` (line 587): the editor's own **Zoom Out**
    `QPushButton` (`buildZoom`) clicked at the same boundary.
  - `zoomingToTheWholeLargestSelectionKeepsAllOfItVisible` (line 601): Ctrl+A then the **Zoom to Selection** button,
    so `zoomToSelection()`'s padded span is wider than `int`.
- **Screenshots of the state each control leaves**, saved by the tests themselves (`m_dialog->grab()`, ctest runs in
  `build/tests`, the copies below are in this run's log folder):

| Control | With the fix | With the fix reversed |
| --- | --- | --- |
| Ctrl+Minus | `ui-green/sample-editor-boundary-keyboard.png` sha256 `89c3610d...` - the whole 2147483647-frame source, selection band and both handles at the right tenth | `ui-red/sample-editor-boundary-keyboard.png` sha256 `93124ec6...` - an empty waveform: the view jumped to a 780-frame window in the middle of the source, so neither the selection nor a handle is in view |
| Zoom Out button | `ui-green/sample-editor-boundary-button.png` sha256 `89c3610d...` | `ui-red/sample-editor-boundary-button.png` sha256 `93124ec6...` |
| Zoom to Selection | `ui-green/sample-editor-boundary-selection.png` sha256 `16a8d461...` | same image (`16a8d461...`), see the note below |

The two images differ, and the difference is exactly the reported symptom: with the pre-fix arithmetic the view
shows a sliver of an empty waveform, with the fix it shows the whole source. The Start/End fields read
730:26.197 / 811:35.774, i.e. the 13.5 hours that `INT_MAX` frames at 44.1 kHz is.

Honest limitation, measured: the **Zoom to Selection** screenshot is identical in both states on this build. The
pre-fix padding sum is signed overflow (undefined behaviour); with compile-time constant `from`/`to` the compiler
folds it to the wrapped value (that is `zoomToSelectionPadsInAWiderType`'s RED `span: -1932735285`), but on this
runtime path at `-O2` GCC keeps the 64-bit intermediate and the picture comes out right. That slot is therefore
behaviour coverage of a third control, not a regression discriminator; the deterministic catch for that site stays
the constant-folded helper test. It would catch a wrapping compiler.

The round-1 control-socket driver (`gui-drive.py`, `window.sample_editor` + `window.screenshot`) is kept as an
app-level smoke of the same functions on a real clip (EXIT=0, log `gui-drive.log`), not as the boundary proof.

## Regression tests

`tests/src/gui/SampleEditorDialogTest.cpp` (the existing test file for this area):

- `zoomSpansOfTheLargestSourceStayInsideIt` (line 524) - `zoomedSpan` at `INT_MAX` frames: a 0.8 notch out and a
  1e-9 zoom out both stay the whole source; `2.0` halves it; `44100, 0.5` still yields 88200 (unchanged behaviour);
  zero frames and a zero factor yield 0.
- `zoomingOutPastTheSourceKeepsTheWholeView` (line 538) - `zoomBy` with a factor that asks for one frame more than an
  `int` holds leaves `viewFrom() == 0` and `viewFrames() == frames()`; an ordinary `zoomBy(2.0)`/`zoomBy(0.5)` pair
  still halves and restores the view.
- `zoomToSelectionPadsInAWiderType` (line 554) - `selectionPad(0, INT_MAX)` and `selectionViewSpan(0, INT_MAX)` are
  the wide values (the span exceeds `INT_MAX`), while `100..300` still pads by 10 and an empty selection yields 0.
- The three round-2 GUI slots above.

The seam commits (`6589d92e43` the helper extraction with the old arithmetic, `4661cdcb63` `setSourceFrames`) come
before the fix, so reversing only the fix leaves a compiling RED build with every test in place.

## Commands and EXIT codes (round 2 logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-280.r2/logs)

- `cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest -j4` -> `build-1-seam-tests.log`,
  BUILD_EXIT=0.
- GREEN with the seam and all tests: `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` ->
  `test-1-green-with-seam.log`, TEST_EXIT=0, 1/1 passed (the three boundary PNGs written).
- Seam commit: `git add include/SampleEditorDialog.h src/gui/SampleSelectionView.cpp && git commit` ->
  `commits.log` SEAM_COMMIT_EXIT=0, `4661cdcb63`.
- 4b (`4b.log`, unpiped):
  - `git diff fc23260d4c^ fc23260d4c -- include/SampleEditorDialog.h src/gui/SampleSelectionView.cpp > fix.patch`
    -> DIFF_EXIT=0, 32 lines
  - `git apply -R fix.patch` -> REVERT_EXIT=0
  - `cmake --build build --target zene SampleEditorDialogTest -j4` -> `build-2-red.log` BUILD_RED_EXIT=0
  - `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` -> `test-2-red.log` TEST_RED_EXIT=8
    (the five failures quoted above)
  - `git apply fix.patch` -> APPLY_EXIT=0
  - `cmake --build build --target zene SampleEditorDialogTest -j4` -> `build-3-green.log` BUILD_GREEN_EXIT=0
  - `cd build/tests && ctest -R 'SampleEditorDialogTest' --output-on-failure` -> `test-3-green.log`
    TEST_GREEN_EXIT=0, 1/1 passed
- Family after the fix: `ctest -R 'SampleEditor'` -> `test-4-family.log`, EXIT=0, 2/2 passed
  (SampleEditorDialogTest, SampleEditorDocsTest).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `gates.log`,
  GATES_EXIT=0 (table in the log: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures all PASS; complexity and file-length "no new item in your files").
- Round-1 4b rehearse (still valid for the helper assertions): `4b.log` in
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-280.r1/logs - REVERT_EXIT=0, BUILD_RED_EXIT=0,
  TEST_RED_EXIT=8, APPLY_EXIT=0, BUILD_GREEN_EXIT=0, TEST_GREEN_EXIT=0.
- Round-1 app smoke: `QT_QPA_PLATFORM=offscreen python3 gui-drive.py build/zene logs/ui` -> `gui-drive.log`,
  GUI_DRIVE_EXIT=0.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | zoom in/out and zoom to a 1 s selection, view halves/doubles/pads by a twentieth | `zoomingOutPastTheSourceKeepsTheWholeView`, `zoomToSelectionPadsInAWiderType`, existing `theWaveformZoomsAndItsEdgesDrag`, `theWaveformTakesKeysForCursorRangeZoomAndEdit` |
| failure | a zoom factor that asks for more than an `int` holds, and more than the source | `zoomedSpan(44100, ...)` cases, `zoomBy(pastIntMax)` |
| exhaustion / limits | `INT_MAX` frames, driven through Ctrl+Minus, the Zoom Out button and Zoom to Selection | `zoomSpansOfTheLargestSourceStayInsideIt`, `zoomToSelectionPadsInAWiderType`, the three `zooming*TheLargestSource*` slots |
| reconfiguration | a new clip or a new length resets the selection and the view; `setSourceFrames` does the same | existing `setClip` behaviour, unchanged |
| audio thread | none: the change is GUI-only, the helpers are pure, nothing new is called from a render path | diff touches `src/gui/` and one header only |
| platform | `qint64`, `double`, `<cmath>`, `<limits>`, `std::max`/`std::clamp`; no Qt-6-only API | builds with the Qt 6 tree here; no new Qt API used |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, with exit codes: reverse
  patch REVERT_EXIT=0, rebuild BUILD_RED_EXIT=0, `ctest` TEST_RED_EXIT=8 (five named failures with the pre-fix
  values); apply APPLY_EXIT=0, rebuild BUILD_GREEN_EXIT=0, `ctest` TEST_GREEN_EXIT=0. Logs `4b.log`,
  `test-2-red.log`, `test-3-green.log`.
- **The test is deterministic.** No wall clock, no sleeps, no threads: the seam is the pure
  `sampleeditor::detail::zoomedSpan/selectionPad/selectionViewSpan` pair plus `setSourceFrames`, a stated frame count;
  the GUI slots drive one key or one button click and read the widget's own state, its accessible readout and its
  rendered pixels.
- **The fix is at the cause and complete.** Every caller was checked: `zoomBy` (`wheelEvent` 1.25/0.8, `zoomKey`
  2.0/0.5, `buildZoom` buttons, `window.sample_editor` zoom in/out) and `zoomToSelection` (button and command) go
  through the one helper pair, and `showAll`/the wheel scroll pass `qint64` into the same `setView`, which now clamps
  in `qint64` before any store. The header declaration and the definition changed together and every target that
  includes `SampleEditorDialog.h` was rebuilt and run: `zene`, `SampleEditorDialogTest`, `SampleEditorDocsTest`.
- **No collateral damage.** No serialisation, save format, command schema or undo path changed; only the two zoom
  functions' intermediate types, plus the fixture seam which is inert unless called. Ordinary spans are identical
  (88200 for a half zoom out of 44.1 kHz, and the `theWaveformZoomsAndItsEdgesDrag` /
  `theWaveformTakesKeysForCursorRangeZoomAndEdit` / `SampleEditorDocsTest` assertions still pass). No new limit
  rejects a caller: the clamp is exactly the `INT_MAX`-frame ceiling `representableFrameCount` already enforces.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, with the pre-fix code and the
  RED values quoted above.
- **Round-2 send-back (GUI proof).** Answered above: `setSourceFrames` is the reproducible fixture seam, and the
  three new slots drive Ctrl+Minus, the Zoom Out button and the Zoom to Selection button on a `INT_MAX`-frame source,
  with the before/after screenshots and their sha256 in the table. One honest limitation: the Zoom to Selection image
  does not differ between the two builds on this compiler (undefined-behaviour codegen), so the regression
  discriminators are the keyboard and button slots plus the constant-folded helper test.

## Other findings

- Not fixed here: `paintEvent` computes the thumbnail's whole-source rectangle as
  `std::lround(m_frames * scale)` (`src/gui/SampleSelectionView.cpp:169`). With `m_frames` at `INT_MAX` and a
  zoomed-in view that rectangle's width also exceeds `int`; it is only used for painting (it clipped away, which is
  why the pre-fix screenshot shows an empty waveform) and stayed out of this finding's scope.
- Not fixed here: `SampleThumbnail`'s cache is built from the clip's whole buffer (`setClip`), so opening the editor
  on a source near `INT_MAX` frames allocates proportionally - a memory cost, not this arithmetic bug.
- Not mine, left untouched: the reviewer's note about an untracked `Testing/` directory - `git status` shows only the
  files this job changes, and `build/tests/Testing/` is ctest's own ignored output.
