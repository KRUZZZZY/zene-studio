FIXED

# Cluster new-p8-39: additive `note.select_where` under-reports the selected notes

## Verdict and evidence

REAL, now fixed.

Before the fix, `selectWhere` in `src/core/ControlCommandsNoteShape.cpp` built the
reply's `selected` array only from the (group-expanded) filter hits, while
`wanted` — the positions handed to `control::selectNotes` — also retained the
previously selected notes when `additive:true`. So with note A selected and a
filter matching only note B, the actual selection (flags and store) was A+B but
the reply listed only B.

Fix (`src/core/ControlCommandsNoteShape.cpp:470-526`):

- New helper `selectedIds` (`:471-479`) returns the ids of notes whose selection
  flag is set, in clip order — the same way the sibling `note.select` reports
  its resulting selection (`src/core/ControlCommandsNoteSelect.cpp:54-62,129-143`).
- `selectWhere` now sets the flags/store exactly as before (retained additive
  notes in `wanted` at `:502`, hits/group-mates flagged at `:511-515`,
  `control::selectNotes` at `:519`), then builds `selected` from the resulting
  flags (`:523`) instead of from the hit list.
- `matched` (direct filter-hit count, `:507-508`), `previous`, the store write
  and the no-checkpoint view-state behaviour are unchanged. Non-additive calls
  clear the flags first (`:504`), so their `selected` is unchanged.

Regression test `select_whereAdditiveReportsTheWholeResultingSelection` in
`tests/src/core/NoteShapeValidationTest.cpp:423-461`: note at index 2 selected,
additive filter matching only index 0 → `matched` 1, `previous` [index2],
`selected` [index0, index2] in clip order, flags and
`control::selectedNoteIndices` {0,2}; then an additive overlap (no duplicate),
an additive no-match call (retained selection still reported), and a
non-additive no-match call (previous reported, `selected` empty, no flag set).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-39.r1/logs`.
Builds run from the worktree root; `ctest` runs from `build/tests`. Every
command was run unpiped with output redirected to the named log.

| # | Command | Log | EXIT |
|---|---|---|---:|
| 1 | `cmake --build build --target NoteShapeValidationTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$?` | build-1-red.log | 0 |
| 2 | RED: `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` | test-1-red.log | 8 |
| 3 | `cmake --build build --target zene NoteShapeValidationTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$?` | build-2-green.log | 0 |
| 4 | GREEN: `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` | test-2-green.log | 0 |
| 5 | `cmake --build build --target NoteEditingCommandsTest NoteSelectionIdentityTest -j4 > .../logs/build-3-family.log 2>&1; echo EXIT=$?` | build-3-family.log | 0 |
| 6 | `ctest -R '^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteSelectionIdentityTest)$' --output-on-failure > .../logs/test-3-family.log 2>&1; echo EXIT=$?` | test-3-family.log | 0 |
| 7 | `git diff -- src/core/ControlCommandsNoteShape.cpp > .../logs/fix.patch; echo EXIT=$?` then `git apply -R .../logs/fix.patch; echo EXIT=$?` | — | 0, 0 |
| 8 | `cmake --build build --target NoteShapeValidationTest -j4 > .../logs/build-4-reverted.log 2>&1; echo EXIT=$?` | build-4-reverted.log | 0 |
| 9 | Without fix: `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-4-reverted.log 2>&1; echo EXIT=$?` | test-4-reverted.log | 8 |
| 10 | `git apply .../logs/fix.patch; echo EXIT=$?` | — | 0 |
| 11 | `cmake --build build --target zene NoteShapeValidationTest -j4 > .../logs/build-5-restored.log 2>&1; echo EXIT=$?` | build-5-restored.log | 0 |
| 12 | With fix: `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-5-restored.log 2>&1; echo EXIT=$?` | test-5-restored.log | 0 |
| 13 | `ctest -R '^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteSelectionIdentityTest)$' --output-on-failure > .../logs/test-6-family-restored.log 2>&1; echo EXIT=$?` | test-6-family-restored.log | 0 |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-39 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | feature-check-1.log | 0 |

RED evidence (test-1-red.log, also test-4-reverted.log):
`FAIL! NoteShapeValidationTest::select_whereAdditiveReportsTheWholeResultingSelection()`
Actual `selected`: `QJsonArray(["note-106"])` (only the hit);
Expected: `QJsonArray(["note-106","note-110"])` (hit + retained).

GREEN evidence (test-2-green.log, test-5-restored.log): all slots pass;
family run (test-3-family.log, test-6-family-restored.log): 3/3 CTest tests pass.

Gate evidence (feature-check-1.log): `fork-sources PASS`, `all-sources-reproduce PASS`,
`no-upstream-regression PASS`, `check-namespace PASS`, `no-tautology PASS`,
`doc-figures PASS`, `complexity PASS (no new item)`, `file-length PASS (no new item)`,
`RESULT: PASS`, exit 0. Both changed files were already registered in
`tests/fork-sources.txt` (`src/core/ControlCommandsNoteShape.cpp`,
`tests/src/core/NoteShapeValidationTest.cpp`), so no registration entry was needed.

## Self-check

- Realtime/audio thread: no. The change is in a control-command handler
  (`selectWhere`), runs on the control thread, and adds one pass over the
  clip's notes building a `QJsonArray` — the same work the old reply-building
  loop already did per hit. Nothing on the audio thread changed.
- Undo: unchanged. `note.select_where` is view state with no checkpoint
  (`src/core/ControlCommandsNoteShape.cpp:481`); no undo step is added or removed.
- Commands/schema: no command added or changed; only the contents of the
  existing `selected` reply field for the additive case now match the actual
  resulting selection (flags and `control::selectNotes` store, which already
  included the retained notes). `matched` and `previous` are unchanged.
- Saved data/projects: no state written to the project file changes; selection
  is not persisted by this command, and old projects load as before.
- Siblings checked: `note.select` (`src/core/ControlCommandsNoteSelect.cpp`)
  already builds its reply from the resulting selection — the fix makes
  `note.select_where` consistent with it. A search for other `additive`
  selection paths found only this handler. Group-mate expansion of hits is
  preserved (now via the flags it sets) and covered by the existing
  `select_whereBringsAlongGroupMates` slot, which still passes.
- Non-additive behaviour: covered in the new test (previous replaced,
  `selected` empty on no match, all flags cleared) and by existing slots.
- No-skip rule: the new test contains no `QSKIP`/`QEXPECT_FAIL`/skip of any
  kind, no sleeps or wall-clock timing; it drives the real command through
  `ControlRegistry::invoke` like the neighbouring slots.

## Files changed

- `src/core/ControlCommandsNoteShape.cpp` (the fix)
- `tests/src/core/NoteShapeValidationTest.cpp` (regression slot)
- `docs/qwen-fixes-2026-10/cluster-new-p8-39.md` (this report)

## Other findings

None noticed in this area.
