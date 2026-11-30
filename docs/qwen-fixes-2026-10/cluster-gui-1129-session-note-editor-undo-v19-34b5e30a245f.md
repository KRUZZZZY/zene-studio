FALSE-POSITIVE

# gui-1129-session-note-editor-undo-v19-34b5e30a245f — the post-undo note is the Draw tool's idle hover preview

Finding: Terra sweep `050/m0-train-55`, check **V19** ("repaint artefacts: ghost widgets, half-drawn areas,
leftovers after close"), cluster `gui-1129-session-note-editor-undo-v19-34b5e30a245f`, pointed at
`src/gui/noteeditor/NoteCanvasInput.cpp:555`. Observed, as recorded by the sweep: "Added a note and used
Ctrl+Z. The inspector changed to Notes 0, but the note and velocity marker remained painted until another
interaction refreshed the editor."

Verdict: **not a defect**. The rect left in the cell is the Draw tool's idle hover preview — the same
translucent rect it paints over *any* empty cell under the pointer, whether or not a note ever existed there —
and the velocity lane cannot leave a stem behind: its stems are painted from the clip's live notes only, and
the undo repaints it. Both halves of the observation are covered by code I read this session, by a deterministic
test I added and ran on this branch, and by the sweep's own screenshots, which show the editor clean after the
undo.

## Code evidence (file:line, this worktree)

- `src/gui/noteeditor/NoteCanvasInput.cpp:532` — at `Drag::None` the note area ends its paint with
  `paintHoverPreview(p)`, so the preview is painted on *every* repaint while the pointer idles over an empty
  cell, not only after an undo.
- `src/gui/noteeditor/NoteCanvasInput.cpp:555-566` — `paintHoverPreview` returns early unless the clip is set,
  no gesture runs, the tool is `NoteTool::Draw` and `m_hovering` is true (:559); it then fills
  `rectFor(scaleKey(row), start, start + length)` with `tokens::velocityColor(m_state.lastVelocity)` at
  **alpha 90** (:566). A drawn note is painted opaque instead: `src/gui/noteeditor/NoteCanvas.cpp:396-402`
  sets `fill.setAlphaF(0.45 + 0.55 * probability)`, i.e. 1.0 for a normal note, plus its edge band and label.
  The "low-alpha" rect in the finding's own repro is therefore the preview, not a note.
- `include/NoteCanvas.h:144` — the declaration's own contract: `paintHoverPreview` is "the Draw tool's note
  under the idle pointer".
- `src/gui/noteeditor/NoteCanvasInput.cpp:377-378` — a real click leaves `m_hoverPos` on the released point and
  `m_hovering = rect().contains(...)` true, which is why a click, an undo and no pointer move end with the
  preview painted in the cell the note was in. Nothing is stale here: the pointer never left.
- Undo repaints both views: the clip's journal restore runs `MidiClip::loadSettings`
  (`src/tracks/MidiClip.cpp:504-579`), which ends with `emit dataChanged()` (:578);
  `src/gui/noteeditor/NoteEditor.cpp:217` connects that signal to `NoteEditor::refresh`; `refresh`
  (`:257-274`) ends with `emit stateChanged()` (:273); the constructor's handler (`:98-103`) calls
  `part->update()` on the note area, the lanes, the ruler, the keyboard and the controller lane.
- `src/gui/noteeditor/NoteLanePaint.cpp:89-111` — `NoteLaneView::paintStems` iterates
  `m_state.clip->notes()` over the visible range and fills a stem per note (:110). After the undo the clip has
  no note there, so there is no stem to paint, and no stem is cached anywhere.
- `src/gui/MainWindow.cpp:398-405` — the Edit menu's Undo action (`QKeySequence::Undo`) declares the
  registry command `control.undo`, which is the command the new test drives.

## This branch's evidence: a deterministic test

`tests/src/gui/NoteEditorTest.cpp` (new case `theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview`, slot at
`:1045`; helpers at `:1056`, `:1079`, `:1110`, `:1119`; the `PaintProbe` helper at `:80`) drives the sweep's
interaction through the real widgets:

1. hover an empty cell inside the clip with the Draw tool (`QTest::mouseMove`), read the cell's pixel and the
   velocity lane's picture;
2. click the cell (`QTest::mouseClick`) — one `note.add` at ticks 288, key 62 — and check the drawn note
   paints a *different* pixel there and that the lane paints a stem;
3. run the undo with the pointer still on the cell (`control.undo`, the command the Ctrl+Z action declares),
   and count the paints the undo asks the note area and the lane for, with the probe's own positive control
   run first (a repaint asked for by the test must be seen, or the probe is blind and the test says so);
4. compare: the cell is not the note's pixel, it is *exactly* the pixel the same empty cell painted before the
   note existed (the idle preview), and the velocity lane's picture is *identical* to the one before the note
   existed (no stem);
5. leave the note area (`QEvent::Leave`) and check the preview is gone, i.e. the residual is the pointer's
   paint, not the undo's.

No sleeps, no timers, no wall clock: the pointer position and the cell are injected, the repaint is delivered by
draining the event queue (`QCoreApplication::processEvents`) around the action, and every compared pixel comes
from `QWidget::grab()` renders taken inside the same test run.

The test has teeth — with the undo's repaint wiring removed for one run (temporary edit of
`src/gui/noteeditor/NoteEditor.cpp`'s `refresh`, restored with `git checkout` afterwards), it fails with
`'canvasPaints > 0' returned FALSE. (the undo asked the note area for no repaint)` (`test-8.log`, EXIT=1), and
it passes with the product restored (`test-9.log`, EXIT=0). The final tree changes the test only.

## The sweep's own artifacts

The finding's evidence folder also holds the run's screenshots 46-49 (copied to this run's log folder as
`sweep-m0-train-55-shot-46-note-added.png` and `sweep-m0-train-55-shot-47-after-undo.png`):

- shot 46: inspector **Notes 1**, the note `A#5` painted solid in the cell, its velocity stem at 100 %.
- shot 47 (after the Ctrl+Z): inspector **Notes 0**, the cell empty, **no stem** in the velocity lane.

So the run's own after-shot does not contain the "note and velocity marker remained painted" state; what can
remain in that cell when the pointer is still on it is the 90/255 preview, which the finding's repro itself
describes as disappearing when the pointer moves.

## Commands and exit codes (logs in this run's log folder)

Every `logs/...` below is
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-note-editor-undo-v19-34b5e30a245f.r1/logs/...`;
the proof manifest is `logs/proof.json` beside them.

```
# RED/GREEN build and test of the new case (worktree root, build/tests)
cmake --build build --target NoteEditorTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?      # EXIT=0 (build-1.log)
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-1.log 2>&1; echo EXIT=$?
                                                                                          # EXIT=0 (console; test-1.log: Totals: 3 passed, 0 failed)
ctest -R NoteEditor --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$?               # EXIT=8 (test-2.log)
#   NoteEditorTest PASSED; NoteEditorFlTest / NoteEditorStepInputTest "Not Run" (binaries absent in this tree);
#   ControlNoteEditor failed on "a real instrument is available for the conversion (devices=[])" - all three
#   unrelated to this file and unchanged by it.

# Teeth proof 1 (first version of the test): the undo's repaint removed from NoteEditor::refresh, then restored
cmake --build build --target NoteEditorTest -j4 > logs/build-2.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-3.log 2>&1; echo TEST_EXIT=$?
                                                                                          # TEST_EXIT=1 (FAIL: canvasPaints > 0)
git checkout -- src/gui/noteeditor/NoteEditor.cpp
cmake --build build --target NoteEditorTest -j4 > logs/build-3.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-4.log 2>&1; echo TEST_EXIT=$?
                                                                                          # TEST_EXIT=0
ctest -R "^NoteEditorTest$" --output-on-failure > logs/test-5.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=0 (1/1 passed)

# Gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1; echo EXIT=$?
                                                                                          # EXIT=0, RESULT: PASS

# Teeth proof 2, with the final (helper-split) test code
cmake --build build --target NoteEditorTest -j4 > logs/build-4.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-6.log 2>&1; echo TEST_EXIT=$?
                                                                                          # TEST_EXIT=0
ctest -R "^NoteEditorTest$" --output-on-failure > logs/test-7.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=0
# the undo's repaint removed again, then restored
cmake --build build --target NoteEditorTest -j4 > logs/build-5.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-8.log 2>&1; echo TEST_EXIT=$?
                                                                                          # TEST_EXIT=1 (FAIL: the undo asked the note area for no repaint)
git checkout -- src/gui/noteeditor/NoteEditor.cpp
cmake --build build --target NoteEditorTest -j4 > logs/build-6.log 2>&1; echo BUILD_EXIT=$?  # BUILD_EXIT=0
./NoteEditorTest theUndoOfADrawnNoteRepaintsItsCellAsTheIdleHoverPreview > logs/test-9.log 2>&1; echo TEST_EXIT=$?
                                                                                          # TEST_EXIT=0
ctest -R "^NoteEditorTest$" --output-on-failure > logs/test-10.log 2>&1; echo CTEST_EXIT=$?  # CTEST_EXIT=0 (1/1 passed)
git status --porcelain > logs/status-1.log                                                # " M tests/src/gui/NoteEditorTest.cpp" only
```

## Test matrix

| Path | Covered by |
|---|---|
| normal: hover an empty cell, click to draw, Ctrl+Z without moving the pointer | the new case: cell = idle preview pixel, lane = empty picture, no note, no stem |
| failure: the undo asks for no repaint (the hypothesised defect) | teeth proof: red at `test-8.log` (EXIT=1), green at `test-9.log`/`test-10.log` (EXIT=0) |
| exhaustion: undo depth / limits | not touched — no product change, no new limit, no command |
| reconfiguration: resize, zoom, tool change | not part of the finding; the preview reads the live grid (`keyAtY`, `tickAtX`) so it follows any reconfiguration, unchanged |
| audio thread | no product code changed; nothing added to any audio path |
| supported platforms (Qt 5.15 / Qt 6, MSVC, macOS) | test uses only portable APIs: `QTest::mouseMove/mouseClick`, `QEvent::Leave`, event filters, `QWidget::grab()`, `QImage::pixel`, `QRgb`; no POSIX paths, no Qt-6-only calls |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** This unit
  has no product change (the verdict is a false positive), so I proved the test's discriminating power against
  the behaviour the finding claims is broken: with the undo's repaint wiring removed from
  `NoteEditor::refresh`, the test fails — `logs/test-3.log` `TEST_EXIT=1` (first version) and
  `logs/test-8.log` `TEST_EXIT=1` (final version, message "the undo asked the note area for no repaint") — and
  with the product restored it passes: `logs/test-4.log` `TEST_EXIT=0`, `logs/test-9.log` `TEST_EXIT=0`,
  `logs/test-10.log` `CTEST_EXIT=0`. The temporary product edit was reverted with
  `git checkout -- src/gui/noteeditor/NoteEditor.cpp`; `logs/status-1.log` shows only the test file modified.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** The pointer is injected (`QTest::mouseMove`, `QTest::mouseClick` at a cell derived from
  `NoteGrid::xOfTick`/`yOfKey`), the action is the registered `control.undo`, and the repaint observation is a
  drain → act → pump sequence of the same thread's event queue (`QCoreApplication::processEvents`) with the
  probe's own positive control run first. Every pixel comes from `QWidget::grab()` on the same widget at the
  same pointer position within one test run; nothing waits and no timer drives the assertion.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** No product file changed. The paths I checked and cite: the preview at `Drag::None`
  (`NoteCanvasInput.cpp:532`, `:555-566`), the click that leaves the pointer hanging (`:377-378`), the undo's
  model notification (`MidiClip.cpp:578`), the editor's refresh and repaint (`NoteEditor.cpp:217`, `:257-274`,
  `:98-103`), the lane's stems (`NoteLanePaint.cpp:89-111`), the note fill (`NoteCanvas.cpp:396-402`) and the
  Edit menu's `control.undo` action (`MainWindow.cpp:398-405`). No command, handler or sibling command of the
  `note.*` family is touched.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** Only `tests/src/gui/NoteEditorTest.cpp` changed —
  no `src/`, `include/`, `plugins/`, project-format or command file, no new limit or check. The whole
  `NoteEditorTest` binary still passes (`logs/test-10.log`, `CTEST_EXIT=0`), and the other three tests that
  `ctest -R NoteEditor` also matches are environment failures recorded before this change could matter
  (`logs/test-2.log`: two missing binaries, one missing instrument).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `src/gui/noteeditor/NoteCanvasInput.cpp:555-566` (paintHoverPreview at alpha 90, painted at
  `Drag::None` from `:532`), `include/NoteCanvas.h:144` (its declared contract: "the Draw tool's note under the
  idle pointer"), `src/gui/noteeditor/NoteCanvas.cpp:396-402` (a real note is opaque), and
  `src/gui/noteeditor/NoteLanePaint.cpp:89-111` (stems from the clip's live notes only). The undo does repaint
  the note area and the lane: `MidiClip.cpp:578` → `NoteEditor.cpp:217`, `:257-274` → `:98-103`, which the new
  test observes directly.

## Other findings

- `ctest -R NoteEditor` also reports `NoteEditorFlTest` and `NoteEditorStepInputTest` as "Not Run" (their
  binaries are not built in this tree) and `ControlNoteEditor` as failed on
  "a real instrument is available for the conversion (devices=[])". Recorded in `logs/test-2.log`; not caused
  by, and not fixable from, this cluster.
- The local complexity gate cannot measure anything here: `build/feature-check/complexity.log` holds
  `complexity-gate: lizard is not installed — run: pip install lizard`, so `feature_check.py` reports it green
  without checking. I still kept every new function small (the new case is a four-call orchestrator; the
  helpers hold at most six `QVERIFY`/`QCOMPARE` each, i.e. well under CCN 10) for the train that does run it.
- If the owner's expectation is read literally — the idle Draw preview must not appear in the cell right after
  an undo — that is a deliberate change of the tool's affordance (gate `paintHoverPreview` on a pointer move
  after any model change), not a repaint fix. I did not make it: the preview is the Draw tool's contract and
  the finding's own repro describes the residual as the preview that goes away with the pointer.
