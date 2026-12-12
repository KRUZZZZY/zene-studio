FIXED

# Cluster new-p9-420: Drag moves are not accepted by the session-grid cell event filter

## Verdict
REAL bug, fixed. `SessionGridView::dropOnCell` handled DragEnter, DragLeave and Drop but not
DragMove, so a drag moving over a cell fell through the event filter to the button's default
handler, which ignores it; Qt can then cancel the accepted drag and the drop preview.

## Evidence (this session)
- `src/gui/SessionGridDrop.cpp:102` (pre-fix): only `QEvent::DragEnter` handled for an
  ongoing drag (`static_cast<QDragEnterEvent*>`, `acceptProposedAction()` on a valid file).
- `src/gui/SessionGridDrop.cpp:111` (pre-fix): `if (event->type() != QEvent::Drop) { return false; }`
  — DragMove escaped here, unaccepted.
- `src/gui/SessionGridView.cpp:538`: `dropOnCell || selectOnCell`; `selectOnCell` only handles
  MouseButtonPress/KeyPress, so DragMove reached `QWidget::eventFilter` and the QToolButton
  default `dragMoveEvent`, which ignores it.
- `src/gui/SessionGridView.cpp:241`: cells `setAcceptDrops(true)`, so moves are delivered.
- Qt docs (qt_documentation_search "QDragMoveEvent", Qt 6.12; also 6.8.7 and 5.15.18):
  QDragMoveEvent is sent while a drag is in progress, QDragEnterEvent inherits from it; the
  widget must accept proposed actions on moves to keep the drag. Constructor position type:
  `const QPoint &` on Qt 5.15 and 6.8.7, `QPointF` on Qt 6.12 (the `QPoint` overload in
  6.12's `qevent.h` is the deprecated compat) — round 3 uses a version-conditional alias.

## Fix
`src/gui/SessionGridDrop.cpp`: merge DragMove into the DragEnter branch. One
`QDragMoveEvent` cast serves both (QDragEnterEvent derives from it); revalidate with
`droppedAudio()`, `acceptProposedAction()` only for a valid audio file, refresh
`previewDrop(index, file)`, return true so the default button handler cannot ignore the move.
Non-audio DragMove mirrors DragEnter's invalid path: preview cleared, not accepted, still
consumed (no-drop cursor). Non-drag events still return false (line 111 fallthrough kept).
DragLeave/Drop, undo (`finishDrop`/`undoMark`) unchanged; GUI thread only, no realtime impact.

## Regression test
Extended `aDropOnAFilledCellShowsTheReplacementAndUndoes` in
`tests/src/gui/SessionGridViewTest.cpp` (deterministic, no timing/sleeps):
after the accepted DragEnter, send `QDragMoveEvent(DragPos(4,4), Qt::CopyAction, &mime,
Qt::LeftButton, Qt::NoModifier)` to the cell (round 3: `DragPos` is `QPointF` on Qt >= 6.12,
`QPoint` below, matching the constructor signature on Qt 5.15/6.8/6.12); assert
`move.isAccepted()`,
`view.dropPreviewCell()==0`, "Replace kick" still shown. Negative: DragMove with a non-audio
file (notes.txt) must be unaccepted and clear the preview; then a valid DragMove re-previews
before the existing DragLeave/Drop flow. A `ZENE_SESSION_DROP_SHOT`-gated capture drives the
same state for the GUI harness screenshot (env unset in normal runs: no-op).

### RED (test with product fix absent)
- `cmake --build build --target SessionGridViewTest -j4` → EXIT=0 (`logs/build-1.log`)
- `ctest -R SessionGridViewTest -V` (from `build/tests`) → EXIT=8 (`logs/test-red-1.log`)
  FAIL: `'move.isAccepted()' returned FALSE. (DragMove over a valid audio file must be accepted)`
  Totals: 21 passed, 1 failed.

### GREEN (fix applied)
- `cmake --build build --target SessionGridViewTest -j4` → EXIT=0 (`logs/build-2.log`)
- `ctest -R SessionGridViewTest -V` → EXIT=0 (`logs/test-green-1.log`)
  PASS `aDropOnAFilledCellShowsTheReplacementAndUndoes`; Totals: 22 passed, 0 failed.

### 4b prove-it (`git apply -R` of the product patch, then re-apply)
- `git diff -- src/gui/SessionGridDrop.cpp > logs/fix.patch && git apply -R logs/fix.patch` → EXIT=0
- rebuild SessionGridViewTest → EXIT=0 (`logs/build-3-revert.log`)
- `ctest -R SessionGridViewTest -V` → EXIT=8 (`logs/test-4b-red.log`), same `move.isAccepted()` FAIL
- `git apply logs/fix.patch` → EXIT=0
- `cmake --build build --target SessionGridViewTest zene -j4` → EXIT=0 (`logs/build-4-green.log`)
- `ctest -R SessionGridViewTest -V` → EXIT=0 (`logs/test-4b-green.log`), Totals: 22 passed, 0 failed.

### GUI harness capture
- `cmake --build build --target SessionGridViewTest -j4` → EXIT=0 (`logs/build-5-shot.log`, `logs/build-6-shot2.log`)
- `QT_QPA_PLATFORM=offscreen ZENE_SESSION_DROP_SHOT=.../logs/session-drop-preview.png ./SessionGridViewTest aDropOnAFilledCellShowsTheReplacementAndUndoes`
  → EXIT=0 (`logs/test-shot-run3.log`); captured via `QWidget::grab()` (window.screenshot is
  unavailable in the offscreen test process; the log line records the mechanism).
- Screenshot `logs/session-drop-preview.png` (sha256 recorded in proof.json) shows, after the
  DragMove was accepted: status line "Drop to replace kick in track 1 (Sample track), scene 1
  with snare.wav (undoable)." and the track-1/scene-1 cell in its dashed replace-preview
  outline. (Cell text is elided to "Repla... kick" at the grid's fixed cell width; the text
  itself is asserted in the test.)

### Gates
- `python3 .../feature_check.py <worktree>` → EXIT=0 (`logs/feature-check-1.log`): all PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length). RESULT: PASS.
- `python3 .../submit_check.py <worktree> new-p9-420` → see Self-check below.

### Round 2 (r2 log folder; reviewer: proof screenshot path did not resolve)
- Round-1 proof named the screenshot `session-drop-preview.png`; the checker resolved it
  against the worktree, where it does not exist. Regenerated this session in the r2 log
  folder and named it by absolute path in `proof.json` (r2).
- `cmake --build build --target SessionGridViewTest -j4` → EXIT=0 (`logs/build-1.log`)
- `ctest -R SessionGridViewTest -V` → EXIT=0 (`logs/test-green-1.log`), Totals: 22 passed.
- `git diff be86a89e2f HEAD -- src/gui/SessionGridDrop.cpp > logs/fix.patch && git apply -R logs/fix.patch` → EXIT=0
- rebuild → EXIT=0 (`logs/build-2-revert.log`); `ctest -R SessionGridViewTest -V` → EXIT=8
  (`logs/test-4b-red.log`), same `move.isAccepted()` FAIL, Totals: 21 passed, 1 failed.
- `git apply logs/fix.patch` → EXIT=0; `cmake --build build --target SessionGridViewTest zene -j4`
  → EXIT=0 (`logs/build-3-green.log`); `ctest -R SessionGridViewTest -V` → EXIT=0
  (`logs/test-4b-green.log`), Totals: 22 passed, 0 failed.
- `QT_QPA_PLATFORM=offscreen ZENE_SESSION_DROP_SHOT=.../new-p9-420.r2/logs/session-drop-preview.png ./SessionGridViewTest aDropOnAFilledCellShowsTheReplacementAndUndoes`
  → EXIT=0 (`logs/test-shot-run.log`); sha256
  `01188be0a38e51f2bb2d32d36e82742913b06de493c542d872cacbd7a65447e3`, opened and verified:
  status line "Drop to replace kick in track 1 (Sample track), scene 1 with snare.wav
  (undoable)." and the dashed replace-preview outline on the track-1/scene-1 cell.
- Product code and test code are unchanged from round 1 (commit `ee28f9dac`); only the
  report and the proof manifest were corrected.

### Round 3 (r3 log folder; CI: QDragMoveEvent position must be QPoint on Qt 5.15/6.8)
- Checkpoint followed literally: `src/gui/SessionGridDrop.cpp` untouched (DragMove merged
  into the DragEnter branch at line 103, revalidates, accepts, refreshes preview). In
  `tests/src/gui/SessionGridViewTest.cpp` added, in the anonymous namespace near the top:
  `using DragPos = QPointF;` under `#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)`, else
  `using DragPos = QPoint;`; used it at all three QDragMoveEvent sites and both
  QDragEnterEvent sites; `QDropEvent(QPointF)` unchanged. Assertions unchanged.
- API evidence: official docs for 6.8.7 and 5.15.18 both declare
  `QDragMoveEvent(const QPoint &pos, ...)`; the installed Qt 6.12 `qevent.h` declares both
  `const QPoint &` (deprecated compat) and `QPointF` overloads, so `DragPos` picks the
  non-deprecated one there. Qt 5.15 headers are not installed on this box (only Qt 6.12),
  so the 5.15 branch is verified by API inspection, not a local build.
- Re-ran everything this session into the r3 log folder:
  `cmake --build build --target SessionGridViewTest -j4` → EXIT=0 (`logs/build-1.log`);
  `ctest -R SessionGridViewTest -V` → EXIT=0 (`logs/test-green-1.log`), Totals: 22 passed.
  4b: `git diff be86a89e2f HEAD -- src/gui/SessionGridDrop.cpp > logs/fix.patch && git apply -R logs/fix.patch`
  → EXIT=0; rebuild → EXIT=0 (`logs/build-2-revert.log`); ctest → EXIT=8
  (`logs/test-4b-red.log`), same `move.isAccepted()` FAIL, Totals: 21 passed, 1 failed.
  `git apply logs/fix.patch` → EXIT=0; `cmake --build build --target SessionGridViewTest zene -j4`
  → EXIT=0 (`logs/build-3-green.log`); ctest → EXIT=0 (`logs/test-4b-green.log`), 22 passed.
- Harness capture re-run → EXIT=0 (`logs/test-shot-run.log`); sha256
  `01188be0a38e51f2bb2d32d36e82742913b06de493c542d872cacbd7a65447e3` (unchanged content),
  opened and verified: "Drop to replace kick … with snare.wav (undoable)." + dashed outline.
- Report lines updated to match the final code (Qt-docs evidence, `DragPos` in the test
  description, and this round-3 section).

## Self-check
- The regression test FAILS with the product change reverted and PASSES with it: 4b above —
  `git apply -R` rebuild + ctest EXIT=8 (`logs/test-4b-red.log`, `move.isAccepted()` FALSE);
  `git apply` rebuild + ctest EXIT=0 (`logs/test-4b-green.log`, 22 passed).
- Deterministic: no sleeps/timing/races. The test constructs QDragMoveEvent/QMimeData/QFile
  directly and sends them with `QCoreApplication::sendEvent` to the cell, then asserts
  acceptance, preview cell and preview text synchronously.
- Fix at the cause and complete: the single caller `SessionGridView::eventFilter`
  (`src/gui/SessionGridView.cpp:538`) and sibling `selectOnCell` (MouseButtonPress/KeyPress
  only) were checked; DragEnter and DragMove share one branch and one `previewDrop` path;
  DragLeave/Drop/undo paths untouched. A codebase-wide DragMove grep (scout) found no other
  cell filter to keep consistent.
- No collateral damage: no project/data format change; old projects load as before. The only
  new check (`droppedAudio` non-empty before `acceptProposedAction`) is the same validation
  DragEnter already used, so no legitimate caller is rejected.
- Verdict is FIXED (not ALREADY-FIXED/FALSE-POSITIVE): pre-fix code cited above; the RED run
  proves the defect on this branch.
- Realtime/undo/commands: GUI-thread event handling only; nothing added to the audio thread;
  no new control command; undo stays the single `session.set_slot` step in `finishDrop`.
- GUI harness: the test drives the real cell widget (`QCoreApplication::sendEvent` of real
  QDragEnter/QDragMove/QDrop events to the QToolButton, plus a real Undo Replace mouse
  click), and the screenshot captured after the DragMove shows the preview state it leaves
  (see above). No registration change needed: `tests/src/gui/SessionGridViewTest.cpp` is
  already in `tests/upstream-modifications.txt` (feature_check fork-sources/all-sources PASS).

## Other findings
- None.
