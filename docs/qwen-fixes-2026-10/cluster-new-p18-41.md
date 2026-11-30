FIXED

## Verdict

**REAL, fixed.** The list's table was set to `QAbstractItemView::SingleSelection` for every kind except the
arranger's clips (`src/gui/ItemListPanel.cpp:262` before this change), while the notes source is a multi-selection
source: `NotesSource` declares `tracksSelection() == true`, `selectedRows()` returns every note whose own selection
flag is set, and `select()`/`remove()` run `note.select`/`note.remove_many` with a list
(`src/gui/noteeditor/ItemListNoteSources.cpp:165-185`). Qt documents `SingleSelection` as "When the user selects an
item, any already-selected item becomes unselected" and `ExtendedSelection` as "the clicked item gets toggled and all
other items are left untouched" (`qt_documentation_read qabstractitemview.html`, symbol `SelectionMode`), so with one
row selectable the list could neither show a canvas pick of several notes nor select several for Delete.

The sibling of that line was `ItemListPanel::selectionEdited()`, which returned early for any selection of more than
one row: it was written for the arranger (one current clip, a multi-row pick is only a deletion set, new-p8-137) but
also stopped the notes list from sending its pick to the canvas the list mirrors. That is the other half of the same
bug, and the documented contract is "selection follows the canvas both ways where the canvas has one (notes, clips)"
(`include/ItemList.h:46`; `window.item_list`'s own description at `src/gui/ControlCommandsAccessibleEditing.cpp:204`).

## The fix

- `src/gui/ItemListPanel.cpp:262-265` - the table is `ExtendedSelection` for the notes list as well as the clips
  list (`severalRows` = kind `clips` or `notes`); the controller, XY, comp and automation lists stay single, as
  before.
- `src/gui/ItemListPanel.cpp:381-383` - `selectionEdited()` no longer drops a pick of several rows; every picked row
  goes to the source, which decides what a set of rows means.
- `src/gui/ItemListSurfaceSources.cpp:305-307` - `ClipsSource::select()` keeps the arranger's rule where the rule
  belongs: the arranger has one current clip, so several rows are a deletion set the list keeps for itself
  (new-p8-137 behaviour unchanged).
- `src/gui/editors/ItemListAutomationSource.cpp:123-128` - the same for the automation editor's one key point; the
  panel used to swallow that case, so the rule moves with it and that list behaves exactly as before.

Nothing else changed: no command, no schema, no undo state (the selection is view state - `note.select` records no
transaction, `src/core/ControlCommandsNoteSelect.cpp:94-96`), and no audio-path code.

## Regression test

`tests/src/gui/ItemListPanelTest.cpp` (the existing file for the area), new slots plus two helpers (`clickRow` at
line 93, `chosenRowNumbers` at line 101):

- `ctrlClickSelectsASecondNoteRow` (line 380) - a plain click picks row 0, a Ctrl+click on row 1 leaves BOTH rows
  selected and both notes selected in the clip (the list drives the canvas), the third note stays unselected.
- `theListShowsEveryNoteTheCanvasHasSelected` (line 392) - a two-note canvas pick shows as two selected rows after a
  reload (the canvas drives the list).
- `deleteRemovesEveryChosenNoteInOneStep` (line 400) - three rows picked with Ctrl+clicks, Delete removes all three
  notes, ONE `control.undo` brings all three back.

Determinism: no sleeps and no wall clock. The table is driven with `QTest::mouseClick` on the real viewport (the
Ctrl modifier is the input under test), the panel's own zero-interval reload timer is drained by `QTRY_VERIFY` on
the resulting note flag, and the only other seam is the registered `note.select`/`note.remove_many` commands the
product already calls.

## Command ledger

Every command ran from the worktree root unless the row says `build/tests` or `tests`; every build and test wrote a
fresh log in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-41.r1/logs`.

| Stage | Command | Exit |
|---|---|---:|
| Baseline build of the test (before any change) | `cmake --build build --target ItemListPanelTest -j4 > logs/build-1-baseline.log 2>&1` | 0 |
| Baseline run | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-1-baseline.log 2>&1` | 0 |
| RED build (regression test added, no fix) | `cmake --build build --target ItemListPanelTest -j4 > logs/build-2-red.log 2>&1` | 0 |
| RED run | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-2-red.log 2>&1` | **8** |
| RED, focused (why it failed) | `build/tests/ItemListPanelTest ctrlClickSelectsASecondNoteRow theListShowsEveryNoteTheCanvasHasSelected deleteRemovesEveryChosenNoteInOneStep > logs/test-2b-red-focused.log 2>&1` | 2 |
| GREEN build (fix in) | `cmake --build build --target ItemListPanelTest -j4 > logs/build-3-green.log 2>&1` | 0 |
| GREEN run | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-3-green.log 2>&1` | 0 |
| Family build (`ItemListButtonsTest`, `CanvasKeyboardTest` were not built yet) | `cmake --build build --target CanvasKeyboardTest ItemListButtonsTest -j4 > logs/build-5-family.log 2>&1` | 0 |
| Family run | `ctest -R '^(ItemListPanelTest|ItemListButtonsTest|CanvasKeyboardTest)$' --output-on-failure > logs/test-5-family-green.log 2>&1` | 0 |
| Save the product patch | `git diff -- src/gui/ItemListPanel.cpp src/gui/ItemListSurfaceSources.cpp src/gui/editors/ItemListAutomationSource.cpp > logs/fix.patch` | 0 |
| 4b remove the product patch | `git apply -R logs/fix.patch > logs/4b-5-revert.log 2>&1` | 0 |
| 4b RED build | `cmake --build build --target ItemListPanelTest -j4 > logs/build-12-red.log 2>&1` | 0 |
| 4b RED run | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-12-red.log 2>&1` | **8** |
| 4b restore the product patch | `git apply logs/fix.patch > logs/4b-6-restore.log 2>&1` | 0 |
| 4b GREEN build (test and `zene`) | `cmake --build build --target ItemListPanelTest zene -j4 > logs/build-13-green.log 2>&1` | 0 |
| 4b GREEN run | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-13-green.log 2>&1` | 0 |
| Final family build (three tests and `zene`) | `cmake --build build --target ItemListPanelTest CanvasKeyboardTest ItemListButtonsTest zene -j4 > logs/build-11-final.log 2>&1` | 0 |
| Final family run | `ctest -R '^(ItemListPanelTest|ItemListButtonsTest|CanvasKeyboardTest)$' --output-on-failure > logs/test-11-final-green.log 2>&1` | 0 |
| GUI harness (real `zene`) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui > logs/gui-6-harness.log 2>&1` | 0 |
| GUI driver for this list | `cd tests && QT_QPA_PLATFORM=offscreen python3 logs/gui-notes-list-driver.py ../build/zene logs/gui > logs/gui-7-notes-list.log 2>&1` | 0 |
| Screenshot digests | `sha256sum logs/gui/*.png > logs/gui-5-sha256.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1` | 0 |

Both RED runs print the same pair of `FAIL!` rows; from `test-12-red.log`:

```
FAIL!  : ItemListPanelTest::ctrlClickSelectsASecondNoteRow() Compared lists have different sizes.
   Actual   (chosenRowNumbers(m_panel)) size: 1
   Expected ((QList<int>{0, 1})) size: 2
FAIL!  : ItemListPanelTest::deleteRemovesEveryChosenNoteInOneStep() Compared lists have different sizes.
   Actual   (chosenRowNumbers(m_panel)) size: 1
   Expected ((QList<int>{0, 1, 2})) size: 3
```

## GUI evidence

The changed entry point is the notes list's table. Its Ctrl+click is driven at widget level by the regression test
above (the real `QTableView` viewport, `Qt::ControlModifier`); it cannot be injected into a second process here (no
X server or xdotool on this box, and the agent surface has no input command), so the screenshot shows the state the
fixed list renders in the real binary: two notes picked on the canvas, the notes list opened through
`window.item_list` (`surface: notes`) and rendered with `window.screenshot {"window": "active"}` - rows 1 (C5) and
2 (E5) selected, row 3 (G3) not selected.

- `logs/gui/notes-list-two-selected.png` - sha256 `0735aea088d88c4ec976eaadb90f170285fa561a4ff17b2108857d0a8134eb7e`
  (432x336, the notes list window).
- `logs/gui/notes-canvas-two-selected.png` - sha256 `568c69a777f9d4d98f3d9748058d27ef40142c899a188c6caaf532467750b4ac`
  (1600x1000, the shell with the same two notes selected in the note editor).
- `logs/gui-notes-list-driver.py` is the driver (setup: `track.add`, `clip.add`, three `note.add`; then
  `window.note_editor_set`, `note.select` with two notes, `window.item_list`, `window.screenshot`).

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | Ctrl+click adds a second note row; both notes of the clip are selected | `ctrlClickSelectsASecondNoteRow` |
| normal | a multi-note canvas pick shows as several selected rows | `theListShowsEveryNoteTheCanvasHasSelected` |
| exhaustion | every row picked (3 of 3) and deleted, then one undo restores all | `deleteRemovesEveryChosenNoteInOneStep` |
| failure / refusal | none added: the fix changes no command, no schema and no refusal path; the existing refusal tests (`aTypedCellIsOneEditAndOneStep`, `aNegativeNoteRowIsRefusedNotIndexed`) still pass | `ItemListPanelTest` green run |
| reconfiguration | the clip re-read (reload) keeps the multi-row selection; the expression-lane column change still re-reads | `ctrlClickSelectsASecondNoteRow`, `theNoteListMirrorsTheClip` |
| sibling list (arranger) | several clip rows still delete together and the arranger still shows one current clip | `theClipListDeletesEverySelectedClip` |
| sibling list (single row) | Ctrl+click on the only selected note row still clears the selection and the canvas | `ctrlClickClearsTheOnlySelectedRow` |
| audio thread | no audio-path code touched; the change is inside the panel's constructor and its selection handler, both GUI-thread only, and adds no allocation, lock, wait, log or signal on any render path | review of the diff |
| platforms | `QAbstractItemView::ExtendedSelection`, `QItemSelectionModel` and `QTest::mouseClick` exist in Qt 5 and Qt 6; no Qt-6-only API; no absolute-path or Windows-hostile code | Qt 6.12 docs (`qabstractitemview.html`), build |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `logs/test-12-red.log` EXIT=8
  (product patch removed with `git apply -R`, `logs/4b-5-revert.log` EXIT=0; rebuilt `logs/build-12-red.log` EXIT=0)
  and `logs/test-13-green.log` EXIT=0 (patch restored with `git apply`, `logs/4b-6-restore.log` EXIT=0; rebuilt
  `logs/build-13-green.log` EXIT=0). The first RED, run with only the test added to the untouched product, is
  `logs/test-2-red.log` EXIT=8.
- **The test is deterministic.** No sleeps, no wall clock, no threads: the input is `QTest::mouseClick` on the real
  viewport with and without `Qt::ControlModifier`; the panel's zero-interval reload is drained with `QTRY_VERIFY` on
  the note's `selected()` flag. Repeated runs gave the same result (`test-3-green.log`, `test-11-final-green.log`,
  `test-13-green.log`, all EXIT=0).
- **The fix is at the cause and complete.** The cause is the selection mode the constructor sets for every list; its
  sibling `selectionEdited()` carried the arranger's single-current-item rule, which also swallowed the notes pick.
  Both are fixed (`ItemListPanel.cpp:262-265`, `ItemListPanel.cpp:381-383`), and the rule moved into the two sources
  that own a single current item (`ClipsSource::select`, `AutomationSource::select`). Every other list kind keeps
  `SingleSelection`, and every source with `tracksSelection() == false` never reaches `select()`.
- **No collateral damage.** No save/load, project format or command changed, so old projects load exactly as before;
  the selection is view state and is never serialised. No limit or check was added. The arranger's documented
  behaviour (several clip rows meant for deletion are not pushed to the one-current-clip arranger) is preserved and
  proven by `theClipListDeletesEverySelectedClip`; the automation list keeps its single key point.
- **Verdict evidence.** REAL rests on `src/gui/ItemListPanel.cpp:262` before the change (SingleSelection for
  `kind != "clips"`) against `src/gui/noteeditor/ItemListNoteSources.cpp:165-185` (a list of notes for
  `remove`, `tracksSelection`, `selectedRows`, `select`) and the contract at `include/ItemList.h:46`.

## Other findings

- `ClipsSource::select()` indexes `m_clips.at(rows.first())` without a range check; a row number from a stale
  selection model could throw. Not touched here (not reachable through the panel as far as this session shows, and
  outside this finding).
