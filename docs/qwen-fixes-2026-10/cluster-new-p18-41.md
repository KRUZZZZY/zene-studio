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

## What round 2 changes (the reviewer's points)

1. **The screenshot now shows the list itself being driven.** Round 1's capture selected the notes through
   `note.select` before opening the list, which the fix does not need - the reviewer is right that it proved
   nothing about the list's own selection. The new driver is a slot in the real-application test
   (`tests/src/gui/ItemListButtonsTest.cpp:184`, `theNotesListSelectsSeveralNotes`): it opens the notes list with the
   toolbar's **List button** (`button->click()`, the widget entry point that runs `window.item_list`), then
   **plain-clicks row 1 and Ctrl+clicks row 2 of the list's `QTableView` viewport** (`clickListRow`, lines 205-206),
   asserts both rows stay selected (line 207), and captures the state with the registered
   **`window.screenshot`** command of the same application (`{"window": "active"}`, line 216). The picture
   (`logs/gui/zene-notes-list-multi-select.png`) is the notes list window with rows 1 (C5) and 2 (D5) selected and
   row 3 (E5) not; the test also asserts the captured image is the list's own window (width/height equal the
   panel's, lines 218-219), so a capture of the shell fails the test instead of passing silently.
2. **It is also a regression test with red/green proof.** With the product change reversed the same slot fails at
   the selection assertion (`Actual size: 1, Expected size: 2`, `ItemListButtonsTest.cpp(207)`), so it cannot
   green-wash a state the unfixed product supports - see the ledger and `logs/test-4-red.log`.
3. **New, writable evidence directory.** This round's artifacts and manifest are in
   `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-41.r2/logs` (created and written to in this session); the
   round-1 directory is no longer written to. The untracked `build/tests/Testing/Temporary/` files the reviewer saw
   are ctest's own (`CTestCostData.txt`, `LastTest.log`) inside the gitignored build tree; they are not mine and were
   left untouched.

## The fix (unchanged since round 1)

- `src/gui/ItemListPanel.cpp:262-265` - the table is `ExtendedSelection` for the notes list as well as the clips
  list (`severalRows` = kind `clips` or `notes`); the controller, XY, comp and automation lists stay single.
- `src/gui/ItemListPanel.cpp:381-383` - `selectionEdited()` no longer drops a pick of several rows; every picked row
  goes to the source, which decides what a set of rows means.
- `src/gui/ItemListSurfaceSources.cpp:305-307` - `ClipsSource::select()` keeps the arranger's rule where it belongs:
  one current clip, so several rows are a deletion set the list keeps for itself (new-p8-137 unchanged).
- `src/gui/editors/ItemListAutomationSource.cpp:123-128` - the same for the automation editor's one key point; the
  panel used to swallow that case, so the rule moves with it and that list behaves exactly as before.

No command, schema or undo state changed (the selection is view state - `note.select` records no transaction,
`src/core/ControlCommandsNoteSelect.cpp:94-96`), and no audio-path code is touched.

## Regression tests

`tests/src/gui/ItemListPanelTest.cpp` (unit level, helpers `clickRow` at line 93 and `chosenRowNumbers` at line 101):

- `ctrlClickSelectsASecondNoteRow` (line 380) - plain click on row 0, Ctrl+click on row 1 leaves BOTH rows selected
  and both notes selected in the clip; the third note stays unselected.
- `theListShowsEveryNoteTheCanvasHasSelected` (line 392) - a two-note canvas pick shows as two selected rows after a
  reload (the canvas drives the list).
- `deleteRemovesEveryChosenNoteInOneStep` (line 400) - three rows picked with Ctrl+clicks, Delete removes all three
  notes, ONE `control.undo` brings all three back.

`tests/src/gui/ItemListButtonsTest.cpp` (real application, the screenshot driver):

- `theNotesListSelectsSeveralNotes` (line 184) - List button, two clicks on the list itself, two rows selected, the
  window captured through `window.screenshot`; covered above.

Determinism: no sleeps and no wall clock. The table is driven with `QTest::mouseClick` on the real viewport (Ctrl or
not is the input under test); the activation the capture needs is waited for with `QTRY_VERIFY2` on
`QApplication::activeWindow() == panel` (event-loop condition, not a sleep); the panel's zero-interval reload is
drained with `QTRY_VERIFY` on the note flag. The only other seam is the registered
`note.select`/`note.remove_many`/`window.screenshot` commands the product already calls.

## Command ledger

Round-2 logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-41.r2/logs` (round 1's are in `...r1/logs`
and are kept). Every command ran from the worktree root unless the row says `build/tests` or `tests`.

| Stage | Command | Exit |
|---|---|---:|
| Build the new driver (green product) | `cmake --build build --target ItemListButtonsTest -j4 > logs/build-1.log 2>&1` | 0 |
| Focused driver, first attempt (captured the shell: `activeWindow` was the main window) | `build/tests/ItemListButtonsTest theNotesListSelectsSeveralNotes > logs/test-1-focused.log 2>&1` | 1 |
| Build the driver with the activation wait | `cmake --build build --target ItemListButtonsTest -j4 > logs/build-2.log 2>&1` | 0 |
| Focused driver, green | `build/tests/ItemListButtonsTest theNotesListSelectsSeveralNotes > logs/test-2-focused.log 2>&1` | 0 |
| GREEN build (three tests and `zene`) | `cmake --build build --target ItemListPanelTest ItemListButtonsTest CanvasKeyboardTest zene -j4 > logs/build-3-green.log 2>&1` | 0 |
| GREEN family run | `ctest -R '^(ItemListPanelTest\|ItemListButtonsTest\|CanvasKeyboardTest)$' --output-on-failure > logs/test-3-green.log 2>&1` | 0 |
| Save the product patch (the fix is committed, so it is the commit's diff) | `git diff 34b5e30a24 HEAD -- src/gui/ItemListPanel.cpp src/gui/ItemListSurfaceSources.cpp src/gui/editors/ItemListAutomationSource.cpp > logs/fix.patch` | 0 |
| 4b remove the product patch | `git apply -R logs/fix.patch > logs/4b-1-revert.log 2>&1` | 0 |
| 4b RED build | `cmake --build build --target ItemListPanelTest ItemListButtonsTest -j4 > logs/build-4-red.log 2>&1` | 0 |
| 4b RED run (both tests fail) | `ctest -R '^(ItemListPanelTest\|ItemListButtonsTest)$' --output-on-failure > logs/test-4-red.log 2>&1` | **8** |
| 4b restore the product patch | `git apply logs/fix.patch > logs/4b-2-restore.log 2>&1` | 0 |
| 4b GREEN build (and `zene`) | `cmake --build build --target ItemListPanelTest ItemListButtonsTest zene -j4 > logs/build-5-green.log 2>&1` | 0 |
| 4b GREEN run | `ctest -R '^(ItemListPanelTest\|ItemListButtonsTest\|CanvasKeyboardTest)$' --output-on-failure > logs/test-5-green.log 2>&1` | 0 |
| Copy the captured image into the evidence folder | `cp build/tests/zene-notes-list-multi-select.png logs/gui/` | 0 |
| Screenshot digests | `sha256sum logs/gui/*.png build/tests/zene-notes-list-multi-select.png > logs/gui-1-sha256.log` | 0 |
| GUI harness (real `zene`) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui > logs/gui-2-harness.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 |

The RED run prints three `FAIL!` rows; the one the reviewer asked for, from `logs/test-4-red.log`:

```
FAIL!  : ItemListPanelTest::ctrlClickSelectsASecondNoteRow() Compared lists have different sizes.
   Actual   (chosenRowNumbers(m_panel)) size: 1
   Expected ((QList<int>{0, 1})) size: 2
FAIL!  : ItemListPanelTest::deleteRemovesEveryChosenNoteInOneStep() Compared lists have different sizes.
   Actual   (chosenRowNumbers(m_panel)) size: 1
   Expected ((QList<int>{0, 1, 2})) size: 3
FAIL!  : ItemListButtonsTest::theNotesListSelectsSeveralNotes() Compared lists have different sizes.
   Actual   (selectedRowNumbers(panel)) size: 1
   Expected ((QList<int>{0, 1})) size: 2
   Loc: [../../tests/src/gui/ItemListButtonsTest.cpp(207)]
```

## GUI evidence

The changed entry point is the notes list's table, and the picture is produced by driving it:

- Driver: `tests/src/gui/ItemListButtonsTest.cpp:184` (`theNotesListSelectsSeveralNotes`), in the real application
  (`guitest::startGui`, `GuiTestApplication.h`), run by
  `build/tests/ItemListButtonsTest theNotesListSelectsSeveralNotes` (EXIT=0, `logs/test-2-focused.log`) and by the
  ctest family (`logs/test-3-green.log`, `logs/test-5-green.log`, both EXIT=0).
- The gesture: `button->click()` on the note editor toolbar's List button (opens the list through
  `window.item_list`), then `QTest::mouseClick` on the list's viewport - row 1 plain, row 2 with
  `Qt::ControlModifier` - then `QCOMPARE(selectedRowNumbers(panel), {0, 1})`.
- The capture: `invoke("window.screenshot", {path, window: "active"})` - the product's registered command - with
  `QCOMPARE(width, panel->width())` / `QCOMPARE(height, panel->height())` so the image is provably the list window.
- `logs/gui/zene-notes-list-multi-select.png` - sha256
  `e1935329bd7e981d39537fa63460c2e21f6e07595650c5cbcfca83d92a9da8c7`, 432x336, written by the test to
  `build/tests/zene-notes-list-multi-select.png` (same sha256) and copied unchanged into the evidence folder. It
  shows rows 1 (C5) and 2 (D5) selected and row 3 (E5) not.
- The GUI harness also still passes on the same binary: `control-shell.py` EXIT=0, `PASS: shell control-surface
  driver (every check held)` (`logs/gui-2-harness.log`).

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal (unit) | Ctrl+click adds a second note row; both notes of the clip are selected | `ctrlClickSelectsASecondNoteRow` |
| normal (application) | the List button opens the notes list; a plain click and a Ctrl+click select two rows, and the state is captured | `theNotesListSelectsSeveralNotes` |
| normal (canvas side) | a multi-note canvas pick shows as several selected rows | `theListShowsEveryNoteTheCanvasHasSelected` |
| exhaustion | every row picked (3 of 3) and deleted, then one undo restores all | `deleteRemovesEveryChosenNoteInOneStep` |
| failure / refusal | none added: the fix changes no command, no schema and no refusal path; the existing refusal tests still pass | `ItemListPanelTest` green run |
| reconfiguration | the clip re-read (reload) keeps the multi-row selection; the expression-lane column change still re-reads | `ctrlClickSelectsASecondNoteRow`, `theNoteListMirrorsTheClip` |
| sibling list (arranger) | several clip rows still delete together and the arranger still shows one current clip | `theClipListDeletesEverySelectedClip` |
| sibling list (single row) | Ctrl+click on the only selected note row still clears the selection and the canvas | `ctrlClickClearsTheOnlySelectedRow` |
| audio thread | no audio-path code touched; the change is in the panel's constructor and selection handler, GUI-thread only; no allocation, lock, wait, log or signal added on any render path | review of the diff |
| platforms | `QAbstractItemView::ExtendedSelection`, `QItemSelectionModel`, `QTest::mouseClick`, `QTRY_VERIFY2` exist in Qt 5 and Qt 6; no Qt-6-only API; the capture needs a platform where a shown, activated window becomes `QApplication::activeWindow()` (offscreen does; the sibling button test skips where it does not) | Qt 6.12 docs (`qabstractitemview.html`), build |

## Self-check

- **The regression tests FAIL with the product change reverted and PASS with it.** `logs/test-4-red.log` EXIT=8
  (product patch removed: `logs/4b-1-revert.log` EXIT=0; rebuilt `logs/build-4-red.log` EXIT=0) and
  `logs/test-5-green.log` EXIT=0 (patch restored: `logs/4b-2-restore.log` EXIT=0; rebuilt `logs/build-5-green.log`
  EXIT=0). Both the unit test and the real-application driver fail in the RED run and pass in the GREEN run.
- **The tests are deterministic.** No sleeps and no wall clock: inputs are `QTest::mouseClick` on the real viewport
  (Ctrl or not) and a `button->click()`; waits are event-loop conditions (`QTRY_VERIFY` on the note's `selected()`
  flag, `QTRY_VERIFY2` on `QApplication::activeWindow() == panel` before the capture). Repeated runs gave the same
  result (`test-2-focused.log`, `test-3-green.log`, `test-5-green.log`, all EXIT=0).
- **The fix is at the cause and complete.** The cause is the selection mode the constructor sets for every list; its
  sibling `selectionEdited()` carried the arranger's single-current-item rule, which also swallowed the notes pick.
  Both are fixed, and the rule moved into the two sources that own a single current item (`ClipsSource::select`,
  `AutomationSource::select`). Every other list kind keeps `SingleSelection`, and every source with
  `tracksSelection() == false` never reaches `select()`.
- **No collateral damage.** No save/load, project format or command changed, so old projects load as before; the
  selection is view state and is never serialised. No limit or check was added. The arranger's documented behaviour
  is preserved (`theClipListDeletesEverySelectedClip`) and the automation list keeps its single key point. The new
  test writes one PNG into the build tree (`build/tests/`) and nothing else.
- **Verdict evidence.** REAL rests on `src/gui/ItemListPanel.cpp:262` before the change (SingleSelection for
  `kind != "clips"`) against `src/gui/noteeditor/ItemListNoteSources.cpp:165-185` and the contract at
  `include/ItemList.h:46`.

## Other findings

- `ClipsSource::select()` indexes `m_clips.at(rows.first())` without a range check; a row number from a stale
  selection model could throw. Not touched here (not reachable through the panel as far as this session shows, and
  outside this finding).
