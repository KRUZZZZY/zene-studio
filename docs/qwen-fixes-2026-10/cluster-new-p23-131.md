FIXED

new-p23-131: FIXED (latent at the ItemListSource contract; not reachable from the current table model)

Evidence:
- The finding is real at the contract level. `NotesSource::note()` ([src/gui/noteeditor/ItemListNoteSources.cpp:198](/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-131/src/gui/noteeditor/ItemListNoteSources.cpp:198)) dereferenced `clip()->notes()` and then `m_order.at(static_cast<std::size_t>(row))` with no row check. A row past the end throws `std::out_of_range` (the RED run below, `FAIL! '!threw' returned FALSE`), and with no clip at all it segfaulted in `NotesSource::note()` (stack in `test-1.log`).
- The finding's "stale index survives a clip change" scenario is the same defect: the panel re-reads on a timer (`ItemListPanel.cpp:288`), so a row shown before a deletion can be read again after it. The current table model guards its own reads (`ItemListPanel.cpp:194` `index.row() >= m_source->rowCount()`), so the defect is latent in the product, exactly as the sibling `setValue` case was (cluster-new-p21-202).
- The finding was written against the older line numbers (188-199). On this branch `note()` sits at :198-211; `setValue` (:135) already refuses a negative or past-the-end row (new-p21-202), which is what makes this a contract gap rather than a live crash.

Fix (src/gui/noteeditor/ItemListNoteSources.cpp only, behaviour unchanged for valid rows):
- `note(row)` returns `nullptr` for a null clip, a negative row, or a row past the end of the order; the existing sort/refresh is unchanged. `ControlVocabulary::noteIdOf` already answers an empty id for a null note (`src/core/ControlVocabulary.cpp:165`), so `rowId()` needs no change. This is also how the sibling sources answer a missing row (`ClipsSource` returns an empty id / 0, `AutomationSource` returns 0/empty).
- `value()` returns 0 when `note(row)` is null. Both callers of `idsOf()` (`remove`, `select`) then carry only real ids, so a stale row can no longer put an empty id into `note.remove_many` / `note.select` and make the command refuse the whole batch because of one dead row. `insertAfter` already guarded its row; `selectedRows()` iterates `row < rowCount()`.
- No new commands, no new files, no header change, no saved-data or file-format change, no audio-thread code, no undo change.

Regression tests (tests/src/gui/ItemListPanelTest.cpp, next to the new-p21-202 tests):
- `outOfRangeNoteRowsAnswerEmptyNotThrow` (:475): row == rowCount and row -1 answer 0 / empty id with no throw, and row 0 still reads its note (60).
- `aNoteRowWithNoClipAnswerEmptyNotThrow` (:503): `itemlists::notes(nullptr, ...)` answers rowCount 0, value 0 and an empty id with no throw.
Both are deterministic: fixed clip contents, direct source calls, no timers, sleeps or races.

Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-131.r1/logs/`):

| Evidence | Command | Result |
| --- | --- | --- |
| RED build (tests added, source unchanged) | `cmake --build build --target ItemListPanelTest -j4 > build-1.log` | EXIT=0 |
| RED family run | `cd build/tests && ctest -R ItemListPanelTest --output-on-failure > test-1.log` | EXIT=8. `outOfRangeNoteRowsAnswerEmptyNotThrow` FAILs (`!threw` FALSE at :483, i.e. `std::out_of_range`); `aNoteRowWithNoClipAnswerEmptyNotThrow` segfaults in `NotesSource::note()` |
| GREEN build (fix applied) | `cmake --build build --target ItemListPanelTest zene -j4 > build-2.log` | EXIT=0 |
| GREEN family run | `ctest -R ItemListPanelTest --output-on-failure > test-2.log` | EXIT=0, 100% (1/1) |
| GREEN: the two new functions alone | `./ItemListPanelTest outOfRangeNoteRowsAnswerEmptyNotThrow aNoteRowWithNoClipAnswerEmptyNotThrow > test-2-new.log` | EXIT=0, 4 passed |
| Affected family | `cmake --build build --target ItemListButtonsTest NoteEditorTest -j4 > build-3-family.log` (EXIT=0); `ctest -R ItemListButtonsTest > test-3b.log` (EXIT=0); `ctest -R NoteEditorTest > test-3c.log` (EXIT=0) | all EXIT=0. (A single `ctest -R "ItemListPanelTest|ItemListButtonsTest|NoteEditorTest"` was refused by the sandbox's shell policy, so the family ran as three ctest invocations) |
| 4b: save product patch + revert | `git diff -- src/gui/noteeditor/ItemListNoteSources.cpp > fix.patch && git apply -R fix.patch` | EXIT=0 |
| 4b: rebuild with fix reverted | `cmake --build build --target ItemListPanelTest -j4 > build-4.log` | EXIT=0 |
| 4b: RED with fix reverted | `./ItemListPanelTest outOfRangeNoteRowsAnswerEmptyNotThrow > test-4b-red.log` | EXIT=1, `FAIL! '!threw' returned FALSE` (QtTest reports 1 failed) |
| 4b: re-apply fix | `git apply fix.patch` | EXIT=0 |
| 4b: rebuild with fix | `cmake --build build --target ItemListPanelTest zene -j4 > build-5.log` | EXIT=0 |
| 4b: GREEN with fix re-applied | `ctest -R ItemListPanelTest --output-on-failure > test-5-green.log` | EXIT=0, 100% |
| GUI harness (list panel driven, then screenshot) | `QT_QPA_PLATFORM=offscreen python3 logs/gui-drive.py <worktree> <logdir> > gui-screenshot-2.log` | EXIT=0, 3/3 checks. Opens the clip, opens the notes list (`window.item_list surface=notes`, the command the list button / Ctrl+Shift+L run), removes the last note via `note.remove_many`, re-reads the list (count 2), captures with `window.screenshot window=active`. The picture (`notes-list-after-remove.png`) shows the opened "List: Notes of (untitled)" panel with rows `1.1.1 C5` and `1.2.1 E5` and the Insert/Delete/Close buttons - the third note absent. (First attempt `gui-screenshot.log` EXIT=0 captured the main window instead, because `window` was left at its default; re-run with `window=active` because the list panel activates itself on open (`ControlCommandsAccessibleEditing.cpp:160`)) |
| Gates (feature_check.py) | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 feature_check.py <worktree> > gates-1.log` | EXIT=0, RESULT: PASS - all 8 rows PASS, complexity and file-length "no new item in your files" |

Files committed: `src/gui/noteeditor/ItemListNoteSources.cpp`, `tests/src/gui/ItemListPanelTest.cpp`, `docs/qwen-fixes-2026-10/cluster-new-p23-131.md`. No new files, so no registration entries are needed (both files are already registered: `ItemListNoteSources.cpp` in `tests/fork-sources.txt:2546`, `ItemListPanelTest.cpp` in `tests/upstream-modifications.txt:2381`).

Not run: the full `ctest` tree. The family was ItemListPanelTest, ItemListButtonsTest and NoteEditorTest.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted (4b): `./ItemListPanelTest outOfRangeNoteRowsAnswerEmptyNotThrow` EXIT=1 (`test-4b-red.log`: `FAIL! '!threw' returned FALSE`, the `std::out_of_range` the finding names); the full pre-fix family run EXIT=8 (`test-1.log`, with the no-clip segfault). Restored: `ctest -R ItemListPanelTest` EXIT=0 (`test-2.log`, `test-5-green.log`); the two new functions alone EXIT=0 (`test-2-new.log`, 4 passed).
2. **Deterministic.** No timers, sleeps, `QTRY_*` or threads in either new function. The clip comes from the fixture's `init()` (three fixed notes), the rows are fixed literals (-1, rowCount), and the no-clip case is `itemlists::notes(nullptr, ...)`. Sources are parented to a local `QObject owner`, so they are not freed with the panel.
3. **At the cause and complete.** `note()` is the single chokepoint every `NotesSource` read goes through; guarding there covers `value()`, `rowId()`, `setValue()` (already guarded), `insertAfter()` (already guarded) and `selectedRows()` (iterates valid rows). `idsOf()` drops the empty ids a stale row used to contribute, so `remove()`/`select()` stay consistent. Sibling sources checked and consistent: `ControllerSource` (same file) answers reads through `points().at()` and is a separate cluster's business; `ClipsSource`/`AutomationSource` answer a missing row with empty id / 0 as this fix now does. Valid rows take the identical code path as before.
4. **No collateral damage.** No saved data, project format, command or limit changes: the guard only answers for rows the list does not have, which no current caller passes for a real edit (a valid edit still goes through `note.edit` / `note.remove_many` unchanged, one undo step each). No new commands, so no `ControlCommandsSnapshot` change; no audio-thread code (GUI list sources); `zene` rebuilds and links the change (build-2/build-5 EXIT=0).
5. **Verdict basis.** FIXED, not ALREADY-FIXED/FALSE-POSITIVE: the unguarded `m_order.at()` and null-clip dereference are present on this branch (pre-fix `note()` at :195-205) and the RED run throws/segfaults in exactly that code.

**Gates (submit_check item "gates (feature_check.py)"): PASS.** `feature_check.py` EXIT=0, RESULT: PASS, all eight rows PASS (`gates-1.log`). Run with `FEATURE_CHECK_LOG_DIR` pointed at the log folder because the script otherwise writes beside the worktree; the run inside the worktree has its own `build/feature-check/` default, and the result is the same either way.

## Other findings

- `ControllerSource::value()` binds `const ControllerPoint& point = points().at(...)` to a reference into the temporary vector `points()` returns, then reads `point.tick`/`point.value` after the temporary dies (use-after-free on every valid row). Already reported by cluster new-p21-202; outside this finding, left unchanged.
- `ControllerSource::rowId()` and `ItemListAutomationSource` (`tickOf`/`storedAt`) index their containers with `.at()`/iterator advance with no row check - the same latent contract gap as this finding, in the sibling sources. Separate clusters.
