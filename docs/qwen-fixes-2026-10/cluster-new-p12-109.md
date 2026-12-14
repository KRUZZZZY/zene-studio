FIXED

Cluster new-p12-109: a canvas selection change can leave the list's current cell on the old item.

## Verdict and evidence

REAL, now FIXED. Pre-fix `ItemListPanel::restore()` preferred the pre-reload current-row id
unconditionally (`found >= 0 ? found : ...`), so after a canvas reselection the new row was
highlighted as selected while the current index stayed on the old row, and `stepCurrent()` (+/-)
and `insertItem()` acted on that old row. The notes source tracks selection
(`src/gui/noteeditor/ItemListNoteSources.cpp:174`, `selectedRows()` at :176-184), so the reported
note A -> note B scenario is a tracking source.

Fix (only product change), `src/gui/ItemListPanel.cpp:243-249` (`restoredCurrentRow()`, called at
:369 from `restore()` :354-375): the pre-reload current row is kept only when the source does not
track selection, or when that row is still among the tracked selected rows; otherwise
`rows.first()` becomes current (column preserved by the existing clamped `currentColumn` at :372),
and an empty tracked selection yields no current cell (`rows.isEmpty() ? -1`). Selection
construction (:357-364), the `m_syncing` guard around `restore()` in `reload()` (:346-349) and the
`NoUpdate` setCurrentIndex (:372-373) are unchanged, so no feedback loop through
`selectionEdited()`. (The choice lives in a small helper because the inline form took `restore()`
to CCN 11, over the gate limit; submit_check reported exactly that, and the helper is CCN 5.)

## Regression tests

Added to `tests/src/gui/ItemListPanelTest.cpp` after `theSelectionFollowsBothWays` (:352-363,
which only asserted `selectedRows()`):

- `canvasReselectionMovesCurrentCellToTheNewNote` (:367-380): put row 1 (E5) current at the
  velocity column, select the row-2 note (192,62) on the canvas via `note.select`, synchronous
  `reload()`, assert `currentIndex()` is row 2 col 3, then drive the real table key handler with
  `QTest::keyClick(table, Qt::Key_Plus)` and assert only that note's velocity went 100 -> 101.
- `canvasReselectionKeepsCurrentCellWhenItStaysSelected` (:382-392): old current remains current
  when still among several selected notes.
- `aClearedCanvasSelectionClearsTheCurrentCell` (:394-402): tracking source with empty canvas
  selection -> no valid current index after reload.
- `aNonTrackingListKeepsItsCurrentCellAcrossReload` (:404-419): controller-points source (does not
  override `tracksSelection()`, default false at `include/ItemList.h:110`) still preserves its
  current row/column across reload.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-109.r1/logs/`.
CTest run only from `build/tests`; build/test commands never piped.

RED first (test written before the fix):
- `cmake --build build --target ItemListPanelTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ItemListPanelTest --output-on-failure > .../test-1-red.log 2>&1; echo EXIT=$?` -> EXIT=8
  (`canvasReselectionMovesCurrentCellToTheNewNote`: Actual currentIndex().row()=1, Expected 2;
  Totals: 29 passed, 2 failed.)

GREEN, then the required revert proof (4b) with the final key-driven test and the final
(helper) product code - the patch is the full product diff against the fix base
`b0a1ed68be7835f78228716ddd65e06c67eccae7`:
- `cmake --build build --target ItemListPanelTest -j4 > .../build-13-helper.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ItemListPanelTest --output-on-failure > .../test-9-helper-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `git diff HEAD^ -- src/gui/ItemListPanel.cpp > .../fix.patch && git apply -R .../fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ItemListPanelTest -j4 > .../build-14-reverted3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ItemListPanelTest --output-on-failure > .../test-10-without-fix3.log 2>&1; echo EXIT=$?` -> EXIT=8
  (same failures: Actual row 1, Expected 2; cleared-selection current still valid.)
- `git apply .../fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ItemListPanelTest zene -j4 > .../build-15-restored3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ItemListPanelTest --output-on-failure > .../test-11-with-fix3.log 2>&1; echo EXIT=$?` -> EXIT=0
  (whole ItemListPanelTest suite passes, including `ctrlClickClearsTheOnlySelectedRow`,
  `theClipListDeletesEverySelectedClip`, `deleteRemovesEveryChosenNoteInOneStep`.)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check-2.log 2>&1; echo EXIT=$?`
  -> EXIT=0, RESULT: PASS (all gates PASS, complexity included). The first submit-check run had
  flagged `restore()` at CCN 11 on the committed diff; the helper extraction above is the fix for
  that, and submit_check reruns the gates on the committed branch.

## GUI evidence

Changed entry point is the item-list table's restore/current-cell behaviour, driven in the
regression test through the real widget: canvas reselection + synchronous `reload()` +
`QTest::keyClick(m_panel->table(), Qt::Key_Plus)` (the panel's own +/- key path ->
`stepCurrent()`).

Real-app socket drive (for the record): `gui-drive-new-p12-109.py` started the built `zene`,
created 3 notes, opened the note editor and the notes list (`window.item_list`), selected note A
then note C on the canvas (`note.select`), and captured `window.screenshot {window:"active"}`.
`.../gui-drive-1.log` -> EXIT=0 (432x336 panel grab, row 3 selected). The same drive without the
fix (`gui-drive-2-before.log` -> EXIT=0) produced a byte-identical PNG (sha256 6e64ef8a...), i.e.
the offscreen socket grab does not paint the current cell distinctly, so it does not discriminate
this bug; I opened both images and verified they are identical.

Discriminating screenshot: captured from the QtTest drive above by a temporary `grab().save()`
line in the new test (removed again before commit; the committed test is byte-for-byte the version
proven by test-10/test-11). Command (from `build/tests`):
`ITEMLIST_PANEL_SCREENSHOT=.../screenshot-stepped-velocity.png ./ItemListPanelTest canvasReselectionMovesCurrentCellToTheNewNote > .../gui-shot-1.log 2>&1; echo EXIT=$?` -> EXIT=0.
`.../screenshot-stepped-velocity.png` sha256 7ffdeb4a7cf899978577b6c06f9b32c6d4089f7cefec179a3f812ef370b65a34.
I opened it: row 3 (D5, the newly selected note) is highlighted with Velocity 101, rows 1-2 remain
100 - the visible result of `+` acting on the selected row, not the previously current one.

## Self-check

- Regression test FAILS with the product change reverted and PASSES with it (exit codes):
  test-10-without-fix3 EXIT=8 (Actual currentIndex row 1, Expected 2), test-11-with-fix3 EXIT=0.
  See command list above.
- Deterministic, no wall-clock timing/sleeps/races in the regression test: the seam is the public
  synchronous `ItemListPanel::reload()` (bypasses the 0-interval reload timer), a
  `setCurrentIndex(..., NoUpdate)` placement of the current cell, `note.select` for the canvas
  selection, and `QTest::keyClick` on the table for `+`. No sleeps or polling in the new tests.
- Fix at the cause and complete, siblings checked: `restore()` is the sole place selection and
  current index are re-established after reload. Consumers of currentIndex fixed by the same
  change: `stepCurrent()` (+/-) and `insertItem()` (Insert after current). `chosenRows()` /
  `removeItems()` (Delete) already preferred `selectedRows()` with current as fallback; after the
  fix a tracked current is either a selected row or invalid (empty selection), so Delete stays
  consistent. Reverse sync `selectionEdited()` is unchanged and still guarded by `m_syncing` +
  `NoUpdate`, so restore cannot feedback-loop into `source->select()`. Tracking siblings share
  this path and keep the found row when it is in their (single) selected rows: clips
  (`src/gui/ItemListSurfaceSources.cpp:291-301`) and automation points
  (`src/gui/editors/ItemListAutomationSource.cpp:111-121`); selection construction itself is
  unchanged, so the clips multi-delete behaviour (selection before any reload) and
  `theClipListDeletesEverySelectedClip` are unaffected (suite green). Non-tracking sources keep the
  old ID-preserve path exactly (guard test). Empty tracked selection deliberately clears the
  current cell (finding: preserve the old id only if it remains selected); `ctrlClickClearsTheOnlySelectedRow`
  still passes.
- No collateral damage: no project/saved-data format change, no new limit or check (the condition
  only chooses among existing rows or -1), and no caller can be rejected by it. Behaviour outside
  this bug is unchanged; the full ItemListPanelTest suite passes (test-11 EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable - verdict is FIXED (REAL). Pre-fix code
  and the RED run (Actual row 1 vs Expected 2) are the evidence.
- Realtime/undo/commands: GUI-thread only, nothing added to any audio/process path; `+` still edits
  through `setValue()` -> the canvas's registered command as one undo step (unchanged code path,
  suite undo assertions pass). No control command added, so the commands snapshot/canary is
  untouched. No new files, so no registration-list change (feature_check fork-sources PASS).
- Manual/agent-surface notes (expected WARNs in submit_check): no command file changed because this
  is a bug fix to existing widget behaviour and adding a command is prohibited for bug fixes; the
  manual text is unchanged because the list now does what it already documents ("selection follows
  the canvas both ways" - `include/ItemList.h:46`).

## Other findings

None in product code. Harness note only: the real-app socket `window.screenshot` panel captures
before/after this fix are byte-identical (offscreen grab does not paint the current cell
distinctly), so the discriminating GUI evidence is the QtTest table grab described above.
