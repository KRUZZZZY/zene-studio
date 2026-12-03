FIXED

# cluster gui-1202-session-piano-roll-draw-tool-shows-a-tra-4a2f1a27cf19 - the Draw preview was a faint tint with no edge

Finding (sweep 050/m0-train-60, "Draw preview is too faint and hidden beneath the crosshair"): in the piano
roll the Draw tool was selected, the pointer moved over an empty row before drawing, and no note preview
could be told apart under the pointer; the note appeared only at the end of the drag.

## Verdict: REAL. The preview was painted, but as a bare fill at 90/255 with no edge

Evidence read in this session:

- `src/gui/noteeditor/NoteCanvasInput.cpp:555-567` before the change - `paintHoverPreview` filled the cell
  with `tokens::velocityColor(lastVelocity)` at `fill.setAlpha(90)` and painted nothing else: no pen, no
  border. The crosshair cursor is an OS cursor the widget cannot move or hide, so a cell whose *only* mark
  is a 35 % tint directly under the hotspot had nothing to be seen by.
- `src/gui/noteeditor/NoteCanvasInput.cpp:545-553` before the change - `paintDrawPreview`, the preview the
  press itself shows, paints the *same* prospective note at `setAlpha(170)`: the idle version was under half
  the weight of the one that appears the moment the button goes down.
- `src/gui/noteeditor/NoteCanvas.cpp:410-447` (`paintNote`) and `:83-89` (`paintEdge`) - a real note is a
  fill plus an opaque 1 px edge in its own colour. The idle preview had no such boundary.
- `include/NoteCanvas.h:146` - the declaration's own contract: "the Draw tool's note under the idle pointer".
- `data/manual/index.html:286` - the user-facing contract: "With Draw, a translucent note previews the click
  under the pointer".
- Painted from `src/gui/noteeditor/NoteCanvasInput.cpp:532` (`paintDragPreview`, `Drag::None`), whose only
  caller is `NoteCanvas::paintEvent` (`src/gui/noteeditor/NoteCanvas.cpp:296`).

Measured in this session by the new test on the base product code (`logs/test-13-red-final.log`, and the
same numbers in `logs/test-4-red.log`): the empty row paints `#121417`, the idle preview `#1d544f` (its
border pixel is the same `#1d544f` - there is no border), the press's own preview `#258d81`, and the drawn
note's edge `#2fc9b5`. A borderless wash at under half the press's weight is what the sweep could not see.

## The fix

- `src/gui/noteeditor/NoteCanvas.cpp:449-466` - one painter for the prospective note,
  `NoteCanvas::paintNewNotePreview(p, note, solid)`: the fill at 170/255 (the weight the press already
  showed) plus the 1 px opaque edge a real note has, antialiasing off so the edge is one crisp pixel.
- `include/NoteCanvas.h:142-143` - its declaration, beside `paintNote`'s.
- `src/gui/noteeditor/NoteCanvasInput.cpp:545-551` (`paintDrawPreview`) and `:553-564`
  (`paintHoverPreview`) - both call it with their own rect, so the idle preview and the press's own preview
  are the same picture of the same note.

The preview still uses `lastLength` / `newLength` and `scaleKey(row)` exactly as `commitDraw` does, so it
keeps showing the note the click makes. Nothing else changed: the same early-outs (no clip, a gesture
running, another tool, the pointer off the rows, a note under the pointer), the same hover bookkeeping, no
command, no undo step, no state written. The painter `save()`/`restore()`s its state, so `paintOverlay` and
later layers see the painter they saw before; this is GUI paint code on the GUI thread, not the audio
thread.

The painter lives in `NoteCanvas.cpp` (427 code lines) rather than in `NoteCanvasInput.cpp`, because the
latter sat at exactly 500 code lines - the file-length ratchet's limit - and the painter took it to 513,
which `tests/file-length-gate.sh` fails as a new violation (seen in `logs/submit-2.log`). The painter is the
note painting it mirrors (`paintNote`, `paintEdge`), so it sits next to them and `NoteCanvasInput.cpp` keeps
only its two calls (497 code lines).

## Regression test

`tests/src/gui/NoteEditorFlTest.cpp:489-494`
`NoteEditorFlTest::theIdleDrawPreviewPaintsTheNoteTheClickMakes`, three steps:

1. `hoverAnEmptyCellAndPressWithoutDrawing` (`:627-650`) - hover an empty cell with the Draw tool
   (`QTest::mouseMove` at `point(400, 66)`, the 12-tick cell `rectFor(66, 396, 408)`), grab the canvas
   before the move, after it, after a `QTest::mousePress` that does not move, and after the release that
   draws the note there. Positive controls: the idle pointer paints *something* (`:639`), the press paints
   something (`:659`), and the click really drew a note (`:648`).
2. `theIdlePreviewWeighsAsMuchAsThePressShows` (`:654-662`) - the pointer's own pixel may not change when
   the press starts. Fails before the fix (`#1d544f` vs `#258d81`), passes after it.
3. `thePreviewOutlinesTheNoteTheClickMakes` (`:666-674`) - the preview's top border must be the colour the
   drawn note paints there (`#2fc9b5`). Fails before the fix (the border was the fill), passes after it.

The pictures the test compared are kept when `ZENE_GUI_EVIDENCE` names a directory (`:679-685`); a normal
run writes nothing.

## Commands run (all logs in the run's log folder), with exit codes

The 4b proof, product code against the base commit `30e677844` (`logs/fix.patch` is that diff: the three
product files, 70 lines):

- RED: `git apply -R .../logs/fix.patch` -> EXIT=0 (the base product code; `NoteCanvasInput.cpp` back to
  500 code lines); `cmake --build build --target NoteEditorFlTest -j4` -> `logs/build-10.log`, EXIT=0;
  `cd build && ZENE_GUI_EVIDENCE=.../evidence/before ./tests/NoteEditorFlTest
  theIdleDrawPreviewPaintsTheNoteTheClickMakes` -> `logs/test-13-red-final.log`, `RED_EXIT=1`
  (`'idle == pressed' returned FALSE ... #1d544f ... #258d81`, `'preview == note' returned FALSE ...
  #1d544f ... #2fc9b5`).
- GREEN: `git apply .../logs/fix.patch` -> EXIT=0; `cmake --build build --target NoteEditorFlTest
  NoteEditorTest NoteEditorStepInputTest zene -j4` -> `logs/build-11.log`, EXIT=0; the same test with
  `ZENE_GUI_EVIDENCE=.../evidence/after` -> `logs/test-14-green-final.log`, `GREEN_EXIT=0`.
- Family: `cd build/tests && ctest -R NoteEditor --output-on-failure` ->
  `logs/test-15-family-final.log`, `FAMILY_EXIT=8` - one failure, `ControlNoteEditor` (`a real instrument is
  available for the conversion (devices=[])`). The same test fails identically with the product change
  reverted (`logs/test-5-control-baseline.log`, EXIT=8), so it is the environment's, not this change's.
- Header rebuild: `include/NoteCanvas.h` changed, so `NoteEditorTest`, `NoteEditorStepInputTest` and `zene`
  were rebuilt with the test target (`logs/build-9.log`, EXIT=0; `logs/build-11.log`, EXIT=0).
- Interrupt check on the way there (first placement of the painter, before it moved):
  `./tests/NoteEditorFlTest theIdleDrawPreviewPaintsTheNoteTheClickMakes` -> `logs/test-1.log` EXIT=1 (RED),
  `logs/test-2.log` EXIT=0 (GREEN), `logs/test-4-red.log` RED_EXIT=1 with `git apply -R` of the first
  `fix.patch`, `logs/test-6-green.log` GREEN_EXIT=0 after re-applying, `logs/test-10-green-final.log`
  EXIT=0 and `logs/test-12-green-moved.log` EXIT=0 after the painter moved.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` ->
  `logs/gates-1.log` EXIT=0 before the commit, and `logs/gates-2.log` `GATES_EXIT=0`, `RESULT: PASS` on the
  committed tree (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length; `build/feature-check/file-length.log` then lists four
  grandfathered files over 500 code lines and no new one).
- The pre-submit check's first run (`logs/submit-1.log`) is what caught the file-length violation
  (`NEW: new file over 500 lines: src/gui/noteeditor/NoteCanvasInput.cpp (513)`), which the second commit
  fixes; `logs/submit-2.log` is the same check failing only on that item.
- GUI harness for the changed entry point: `QT_QPA_PLATFORM=offscreen python3 tests/control-note-editor.py
  build/zene <logs>/evidence/harness` -> `logs/harness-1.log`, `HARNESS_EXIT=1`, the only failures being
  the two `a real instrument is available for the conversion (devices=[])` checks - the same ones
  `logs/test-5-control-baseline.log` shows with my change reverted. It wrote
  `evidence/harness/note-editor-edit-view.png` through `window.screenshot`.

## Pictures (sha256)

- before, `evidence/before/idle-preview.png` -
  `d18c6073f617ec3a3616d20b45f1cbc06dda918fd0533bce4983ef5b655b271f`
- after, `evidence/after/idle-preview.png` -
  `b8459d2546a5ce3bec6cf1e32b62ab9e31b2d0e55f0cba1612d98ac994d9c630`
- the note the click makes, `evidence/after/drawn-note.png` -
  `8e30a75f3f07f304bf7585021ec58305ddce9099797184c37392a06f9f31c705`
- the harness's `window.screenshot`, `evidence/harness/note-editor-edit-view.png` -
  `095bc9c120d0943432279a34376e133687fb594dfc9da561cd8d4daa2f77af54`

The two crops come from the same test at the same cell, driving a real `QTest::mouseMove` into the note
area: before the fix a borderless `#1d544f` wash on the `#121417` row, after it a `#2fc9b5` outline around
the `#258d81` fill. Re-running the same driver after the painter moved reproduced both files byte for byte
(the hashes above are from the final runs).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** RED with
  `git apply -R logs/fix.patch` (the three product files back at the base commit): `logs/test-13-red-final.log`
  `RED_EXIT=1` (and `logs/test-4-red.log` EXIT=1 for the first placement of the fix). GREEN with the patch
  applied and the tree rebuilt: `logs/test-14-green-final.log` `GREEN_EXIT=0` (and `logs/test-6-green.log`,
  `logs/test-12-green-moved.log` EXIT=0). Each run followed its own rebuild (`logs/build-10.log`,
  `logs/build-11.log`, EXIT=0).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No sleep, no timer, no
  `processEvents` loop. The input is injected with `QTest::mouseMove` / `mousePress` / `mouseRelease` at a
  point computed from the live grid (`point(400, 66)` = `NoteGrid::xOfTick`/`yOfKey`) and the observation is
  `QWidget::grab()` of the same widget, rendered synchronously in the same call stack; the expected
  geometry is `NoteCanvas::rectFor(66, 396, 408)`. The three steps share the images captured in the first
  step, so no repaint order or scheduling is involved, only pixel equality within one grab. The runs above
  produced the same evidence files byte for byte.
- **The fix is at the cause and complete.** One cause, one painter: both previews of the same prospective
  note call `paintNewNotePreview` (`NoteCanvas.cpp:449`), from `paintDrawPreview` and `paintHoverPreview`
  (`NoteCanvasInput.cpp:545`, `:553`), and the only caller of either is `paintDragPreview` (`:532`) from
  `paintEvent` (`NoteCanvas.cpp:296`). The siblings of the change were checked and stay consistent:
  `paintStrokePreview` and `paintSlicePreview` (`NoteCanvas.cpp:454`, `:468`) preview other gestures on
  existing notes, `paintMovePreview` (`NoteCanvasInput.cpp:584`) previews a move, and `paintPaintPreview`
  (`NoteCanvasGestures.cpp:246-252`) marks cells a paint stroke has already covered - none of them is the
  prospective note, and none changed. The hover early-outs (`NoteCanvasInput.cpp:557-559`) are unchanged, so
  the preview still disappears over a note and off the rows; `commitDraw`'s length rule (`drawSpan`,
  `:419-428`) is what the preview reads, so the preview cannot disagree with the note the click makes.
- **No collateral damage.** No save format, project field, command, schema or undo path changed - the diff
  is one painter, its declaration and two call sites. No limit or check was added, so nothing new can
  reject a caller. Old projects load as before: nothing in `src/core`, `plugins/` or the control registry is
  touched, and the first save still reports `reversible:false` because that path is untouched. The other
  three tests in the ctest family pass (`logs/test-15-family-final.log`); the one failure, `ControlNoteEditor`,
  fails identically with the product change reverted (`logs/test-5-control-baseline.log`): "a real instrument
  is available for the conversion (devices=[])".
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.** Not
  applicable; the verdict is FIXED and the code that was wrong is cited above
  (`NoteCanvasInput.cpp:555-567` before the change: `fill.setAlpha(90)`, no edge).

## Other findings

- The finding's aside "D maps to Delete in this keymap, but Draw remained selected in the captured session"
  is the owner's FL key map and was already answered in
  `docs/qwen-fixes-2026-10/cluster-gui-1129-session-piano-roll-draw-tool-shows-a-tra-34b5e30a245f.md`
  (Draw is P, Delete is D: `src/gui/noteeditor/NoteEditorToolbar.cpp:76-78`, read this session). Nothing to
  change here.
- The sweep could not verify the audition ("pitch-change audio was not verified"). That behaviour is covered
  by the existing `NoteEditorFlTest::aDrawPreviewsAndAdjustsPitchUnderThePointer`, which presses on one row,
  drags to another, asserts `Piano::isKeyPressed` on both sides of the move, and asserts the note lands on
  the ending pitch; it passes in `logs/test-15-family-final.log`.
- `ControlNoteEditor` (ctest 962) and the note editor control harness cannot pass on this box: no real
  instrument device is available (`devices=[]`). Not caused by, and not fixable from, this cluster.
