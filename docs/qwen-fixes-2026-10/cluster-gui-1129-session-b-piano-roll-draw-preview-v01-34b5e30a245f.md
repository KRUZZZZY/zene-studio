FIXED

# Cluster gui-1129-session-b-piano-roll-draw-preview-v01-34b5e30a245f - Inspector readouts clipped their values

## Verdict: REAL

Base commit `34b5e30a2`, `src/gui/shell/TransportReadouts.cpp:151-152` (`ReadoutField::paintEvent`):

    p.drawText(QRect(inner.left(), inner.top() + kCaptionHeight, inner.width(), inner.height() - kCaptionHeight),
        Qt::AlignLeft | Qt::AlignVCenter, m_value);

The whole value goes into a rectangle as wide as the layout gave the field, with no elision and no wrapping,
so Qt cuts it at the rectangle's right edge, mid-glyph. The caption above it (`:147-148`) is drawn the same way.

The field does not choose its own width:

- `ReadoutField::sizeHint()` (`:119-126`) is `value advance + 2 * space::md` - a hint only;
- `InspectorPanel::notesSection` (`src/gui/shell/InspectorClipFields.cpp:305-350`) puts Key, Start, Length and
  Velocity in a grid inside the Inspector's scroll area, and `InspectorPanel.cpp:399` adds that section to the
  panel's grid, so the Inspector's width decides the field's;
- the Inspector is a resizable splitter region whose opening width is `tokens::size::inspectorWidth` = 240
  (`src/gui/shell/Shell.cpp:210`); dragged narrower, nothing reduces what the field has to show.

Measured on this tree (`logs/test-8-red-final-test.log`): the four notes fields say "no notes selected", 169 px in
the Display face; in a 180 px panel the field's text rectangle is 140 px. The patrol's own capture
(`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-56/chunk-07/shot-39.png`, verdict line
`flip|b-piano-roll-draw-preview V01`) shows the same sentence cut to "no notes selecte" at the field's right edge.

The intended contract for a value field is already written down in this tree, `src/gui/widgets/ComboBox.cpp:232`:
"A value too long for the field ends in an ellipsis (inside the clip), never a silent cut." `ReadoutField` - the
shell's other value field - broke it.

## Fix

`src/gui/shell/TransportReadouts.cpp` only (paint code, `:144-154` now):

    p.drawText(QRect(inner.left(), inner.top(), inner.width(), kCaptionHeight), Qt::AlignLeft | Qt::AlignVCenter,
        p.fontMetrics().elidedText(m_caption.toUpper(), Qt::ElideRight, inner.width()));
    ...
    p.drawText(QRect(inner.left(), inner.top() + kCaptionHeight, inner.width(), inner.height() - kCaptionHeight),
        Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(m_value, Qt::ElideRight, inner.width()));

`QFontMetrics::elidedText` returns the string unchanged when it fits, so a readout that has room paints exactly what
it painted before; one the layout squeezed ends in an ellipsis instead of a cut. The caption takes the same rule.
The whole value stays available to assistive technology: `refresh()` (`:108-117`) already puts it in
`setAccessibleDescription`. `sizeHint()`, the model binding, the drag/wheel/typed edit, its single journal step
(`mousePressEvent`/`mouseReleaseEvent`), the tooltips and the public accessors are untouched. No new command, no
allocation, lock, wait or log on the audio thread (ReadoutField is a GUI widget), no saved-data or undo change.

## Callers and siblings checked

`ReadoutField` is the one class changed, and every readout in the product draws through this one `paintEvent`:

- the transport header's ten readouts (`TransportReadouts.cpp:377-386`);
- the Inspector's clip fields and Gain (`InspectorClipFields.cpp:283-341`, `InspectorPanel.cpp:403`);
- the Device panel's parameter readouts (`DeviceCard.cpp:140`) and the modulator card's Rate (`ModulatorCard.cpp:83`).

Values that fit are returned unchanged by `elidedText`, so none of them changes unless it was being cut. The other
painted value field in the tree, `ComboBox::paintEvent` (`ComboBox.cpp:232-243`), already elides and is the model
for this fix; `LaneScale`, `ArrangerRulerLanes`, `PluginBrowser` and `MixerWindows` do the same. Nothing else in
`TransportReadouts.cpp` paints text.

## Regression test

`tests/src/gui/DevicePanelTest.cpp`, slot `theInspectorElidesAValueTooLongForItsField` (with the helpers
`notesField` and `whyNotElided`; `selectedNoteLength` now shares `notesField`). It builds the real Inspector over a
MIDI clip with one note selected by nobody - the reported state - resizes the panel to `inspectorWidth - 60`, and for
each of Key, Start, Length and Velocity:

1. computes the room the paint uses, `rect().adjusted(space::md, space::xs, -space::md, -space::xs).width()`, and
   the value `QFontMetrics(font(Display)).elidedText(value, Qt::ElideRight, room)`; it fails if the value would
   fit, so the test never passes vacuously;
2. grabs the field (`QWidget::grab()`, no compositor, no cursor), re-binds the same field to that elided string and
   grabs it again, and requires the two images to be identical - i.e. the field paints the elided value and not a
   cut one. Before the fix the two images differ (the second run of the test shows it: `test-8-red-final-test.log`).

Determinism: fixed widget size, fixed strings, one `QCoreApplication::processEvents()` to flush the layout, image
comparison of the same widget against itself. No timer, sleep, wall clock, random value, network or audio device, no
hover or focus state (the widget is neither hovered nor focused in the test), no skip and no `QEXPECT_FAIL`.

## Commands and results (all logs in the run's `logs/` folder)

| Step | Command | EXIT / result |
|---|---|---|
| baseline | `cmake --build build --target DevicePanelTest -j4` | EXIT=0 (`build-1-baseline-DevicePanelTest.log`) |
| baseline | `cd build/tests && ctest -R '^DevicePanelTest$' --output-on-failure` | EXIT=0, 1/1 passed (`test-1-baseline-DevicePanelTest.log`) |
| RED, first version of the test, no product change | `cmake --build build --target DevicePanelTest -j4`; `ctest -R '^DevicePanelTest$' --output-on-failure` | build EXIT=0; test EXIT=8, `'cut == shown' returned FALSE. (Key: "no notes selected" is cut off instead of elided to "no notes sel..." in 140 px)` for all four fields (`test-3-red.log`) |
| GREEN | `cmake --build build --target DevicePanelTest zene RecordRemainingTest RecordModeMenuTest CpuDiagnosticsDialogTest -j4`; `ctest -R '^(DevicePanelTest\|RecordRemainingTest\|RecordModeMenuTest\|CpuDiagnosticsDialogTest)$'` | build EXIT=0; test EXIT=8 - DevicePanelTest, RecordModeMenuTest and CpuDiagnosticsDialogTest passed; RecordRemainingTest failed on a pre-existing environment problem, see below (`test-4-green.log`) |
| 4b patch | `git diff -- src/gui/shell/TransportReadouts.cpp > logs/fix.patch` | EXIT=0 |
| 4b revert | `git apply -R logs/fix.patch` | EXIT=0 |
| 4b rebuild | `cmake --build build --target DevicePanelTest zene -j4` | EXIT=0 (`build-5-red-without-fix.log`) |
| 4b RED | `ctest -R '^(DevicePanelTest\|RecordRemainingTest)$' --output-on-failure` | EXIT=8, four `FAIL!  : DevicePanelTest::theInspectorElidesAValueTooLongForItsField() 'cut == shown' returned FALSE` (`test-5-red-without-fix.log`) |
| 4b re-apply | `git apply logs/fix.patch` | EXIT=0 |
| 4b rebuild | `cmake --build build --target DevicePanelTest zene RecordRemainingTest RecordModeMenuTest CpuDiagnosticsDialogTest -j4` | EXIT=0 (`build-6-green-restored.log`) |
| 4b GREEN | `ctest -R '^(DevicePanelTest\|RecordModeMenuTest\|CpuDiagnosticsDialogTest)$' --output-on-failure` | EXIT=0, 100% tests passed out of 3 (`test-6-green-restored.log`) |
| test refactored to the committed shape | `cmake --build build --target DevicePanelTest -j4`; `ctest -R '^DevicePanelTest$'` | build EXIT=0; test EXIT=0 (`build-7`, `test-7-green-refactored.log`) |
| 4b again, final test code: patch | `git diff -- src/gui/shell/TransportReadouts.cpp > logs/fix.patch` | EXIT=0 |
| 4b revert | `git apply -R logs/fix.patch` | EXIT=0 |
| 4b rebuild | `cmake --build build --target DevicePanelTest zene -j4` | EXIT=0 (`build-8-red-final-test.log`) |
| 4b RED (final test) | `ctest -R '^DevicePanelTest$' --output-on-failure` | EXIT=8, `FAIL!  : DevicePanelTest::theInspectorElidesAValueTooLongForItsField() 'wrong.isEmpty()' returned FALSE. (Key: "no notes selected" is cut off instead of elided to "no notes sel..." in 140 px)` (`test-8-red-final-test.log`) |
| 4b re-apply | `git apply logs/fix.patch` | EXIT=0 |
| 4b rebuild | `cmake --build build --target DevicePanelTest zene -j4` | EXIT=0 (`build-9-green-final-test.log`) |
| 4b GREEN (final test) | `ctest -R '^DevicePanelTest$' --output-on-failure` | EXIT=0, 1/1 passed (`test-9-green-final-test.log`) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | EXIT=0, `RESULT: PASS`; 8 gates PASS, complexity and file-length "no new item in your files" (`gates-2-feature-check.log`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/shots/control-shell` | EXIT=0, `PASS: shell control-surface driver (every check held)` (`gui-3-control-shell.log`) |
| GUI driven state + screenshot | `QT_QPA_PLATFORM=offscreen PYTHONPATH=tests python3 <logs>/drive-inspector-readout.py build/zene <logs>/shots` | EXIT=0; `WINDOW.SELECT {"clip": "clip-10", "track": "trk-9", "sections": ["track", "clip"], ...}`; screenshot 1600x1000 (`gui-4-after-shot.log`) |

Screenshot artifact: `logs/shots/inspector-no-notes-selected.png`, the Arrange view with the clip selected and no
note selected (the finding's state), sha256 `c8293b00b1c1b9687c19eae6194e327b2afe3743acad41c69c4eaa237dc4ad11`.
At this window the four notes fields have room for "no notes selected" and paint it in full, while the squeezed
header readouts now end in an ellipsis (`logs/shots/after-header-readouts.png`: "Overd..." and "1..."). The unfixed
binary cannot paint an ellipsis in any readout: the same driver against the reverted build
(`build-10-before-shot.log` + `gui-2-before-shot.log`, `logs/shots/before/`) shows the header with no ellipsis
anywhere - the two captures are not a controlled pair (the CPU readout's own width differs between the runs), which
is why the regression test, not the screenshot, is the proof.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R logs/fix.patch` EXIT=0, `cmake --build build --target DevicePanelTest zene -j4` EXIT=0,
  `ctest -R '^DevicePanelTest$'` EXIT=8 with
  `'wrong.isEmpty()' returned FALSE. (Key: "no notes selected" is cut off instead of elided to "no notes sel..." in 140 px)`
  (`test-8-red-final-test.log`). Re-applied: `git apply logs/fix.patch` EXIT=0, same build EXIT=0, same ctest
  EXIT=0, 1/1 passed (`test-9-green-final-test.log`). The first RED run, before any product change existed, shows
  the same four failures (`test-3-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses no timer, sleep, clock, random or
  network; the seam is the widget itself: the same `ReadoutField` is grabbed at a fixed size, re-bound to the value
  `QFontMetrics::elidedText` computes for that exact rectangle, and grabbed again, and the two `QImage`s must match.
  The only event-loop call is one `QCoreApplication::processEvents()` that flushes the layout of the freshly rebuilt
  Inspector, as the neighbouring Inspector tests already do.
- **The fix is at the cause and complete.** The cut is produced by `ReadoutField::paintEvent` itself; the fix is in
  that function and covers both strings it paints (caption and value). Every readout in the product is an instance of
  this one class - header (10), Inspector clip fields and Gain, Device panel parameter cards, modulator Rate - so
  all callers take it; none had its own elision to keep consistent. Values that fit are returned unchanged by
  `elidedText`, so only a squeezed field changes, and it changes from a cut to an ellipsis (the contract
  `ComboBox.cpp:232` states for the same situation).
- **No collateral damage.** No save, load, model, command, undo or journal code is touched: only `paintEvent`
  changed, so old projects and saved data load exactly as before and no new limit or check exists that another
  caller could hit. The paint is GUI-thread only. The family's four readout tests were run: `DevicePanelTest`,
  `RecordModeMenuTest` and `CpuDiagnosticsDialogTest` pass; `RecordRemainingTest` fails identically with and without
  the fix, on this machine only, because `/home/kruzzzzy/Documents/Zene Studio` does not exist here and
  `record.remaining` refuses (`'live.ok' returned FALSE. (cannot measure the volume holding ...)`,
  `RecordRemainingTest.cpp:99`, in `test-4-green.log` and `test-5-red-without-fix.log`).
- **Verdict REAL, not ALREADY-FIXED or FALSE-POSITIVE**: the base tree's `TransportReadouts.cpp:151-152` painted the
  whole `m_value` with no elision, and the RED runs above reproduce the cut in that tree.

## Other findings

- `RecordRemainingTest::theReadoutShowsTheCommandTheAgentsAreShown` fails on this machine because
  `/home/kruzzzzy/Documents/Zene Studio` does not exist, so `record.remaining` refuses. Unrelated to this cluster and
  not fixed here.
- The patrol's other chunk-07 verdicts (`B09` pop-out placement, `B24` script tracks, the Lua and recording-recovery
  `NOT-TESTED` lines) belong to other clusters; nothing here touches them.
