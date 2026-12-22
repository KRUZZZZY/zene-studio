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

Fix (`src/core/ControlCommandsNoteShape.cpp:499-516`; net +1 code line, file
at exactly the 500-code-line gate limit, see below):

- After `matchedCount` is captured from the direct hits (`:497`) and the hits
  are group-expanded (`:498`), the retained additive positions in `wanted`
  are appended to `matched` (`:504`), sorted (existing line, now `:505`) and
  de-duplicated with `std::unique` (`:506`). The existing loop then flags
  every position in that merged list and builds `selected` from it — so
  `selected` is the whole resulting selection (retained previous notes +
  hits + their group mates), in clip order.
- The loop's now-redundant `wanted.contains` append is gone, and the merged
  list itself is handed to `control::selectNotes(clipId, *clip, matched)`
  (`:516`), so the reply, the flags and the store all describe the same set.
- `matched` (direct filter-hit count), `previous`, the store write and the
  no-checkpoint view-state behaviour are unchanged. Non-additive calls leave
  `wanted` empty (`:491` only fills it when additive) and clear the flags
  first (`:493`), so their `selected` is unchanged. This matches the sibling
  `note.select`, which reports its resulting (not requested-only) selection
  (`src/core/ControlCommandsNoteSelect.cpp:129-143`).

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
| 15 | `bash tests/file-length-gate.sh --check > .../logs/file-length-check-1.log 2>&1; echo EXIT=$?` — first implementation reached 507 code lines (base 499), gate FAIL; restructured to the compact merge above | file-length-check-1.log | 1 |
| 16 | `bash tests/file-length-gate.sh --check > .../logs/file-length-check-2.log 2>&1; echo EXIT=$?` — `src/core/ControlCommandsNoteShape.cpp` now 500 code lines, `PASS (check mode: no regressions)` | file-length-check-2.log | 0 |
| 17 | `cmake --build build --target zene NoteShapeValidationTest -j4 > .../logs/build-6-green2.log 2>&1; echo EXIT=$?` then `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-7-green2.log 2>&1; echo EXIT=$?` (from `build/tests`) | build-6-green2.log, test-7-green2.log | 0, 0 |
| 18 | `git diff be86a89e2 -- src/core/ControlCommandsNoteShape.cpp > .../logs/fix.patch; echo EXIT=$?` then `git apply -R .../logs/fix.patch; echo EXIT=$?`; rebuild `build-7-reverted2.log` (0); `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-8-reverted2.log 2>&1; echo EXIT=$?` | test-8-reverted2.log | 0, 0, **8** |
| 19 | `git apply .../logs/fix.patch; echo EXIT=$?`; rebuild `build-8-restored2.log` (0); `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-9-restored2.log 2>&1; echo EXIT=$?` | test-9-restored2.log | 0, 0 |
| 20 | `ctest -R '^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteSelectionIdentityTest)$' --output-on-failure > .../logs/test-10-family2.log 2>&1; echo EXIT=$?` (from `build/tests`) | test-10-family2.log | 0 |
| 21 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-39 > .../logs/feature-check-3.log 2>&1; echo EXIT=$?` — intermediate merge-loop shape: `FAIL complexity lmms::selectWhere CCN 11`; restructured to the branch-free append/sort/unique merge above (also dropping the loop's redundant contains-append) | feature-check-3.log | 1 |
| 22 | `cmake --build build --target zene NoteShapeValidationTest -j4 > .../logs/build-9-green3.log 2>&1; echo EXIT=$?` then `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-11-green3.log 2>&1; echo EXIT=$?` (from `build/tests`) | build-9-green3.log, test-11-green3.log | 0, 0 |
| 23 | `git diff be86a89e2 -- src/core/ControlCommandsNoteShape.cpp > .../logs/fix.patch; echo EXIT=$?` then `git apply -R .../logs/fix.patch; echo EXIT=$?`; rebuild `build-10-reverted3.log` (0); `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-12-reverted3.log 2>&1; echo EXIT=$?` | test-12-reverted3.log | 0, 0, **8** |
| 24 | `git apply .../logs/fix.patch; echo EXIT=$?`; rebuild `build-11-restored3.log` (0); `ctest -R '^NoteShapeValidationTest$' --output-on-failure > .../logs/test-13-restored3.log 2>&1; echo EXIT=$?` | test-13-restored3.log | 0, 0 |
| 25 | `ctest -R '^(NoteShapeValidationTest\|NoteEditingCommandsTest\|NoteSelectionIdentityTest)$' --output-on-failure > .../logs/test-14-family3.log 2>&1; echo EXIT=$?` (from `build/tests`) | test-14-family3.log | 0 |
| 26 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-39 > .../logs/feature-check-4.log 2>&1; echo EXIT=$?` | feature-check-4.log | 0 |

RED evidence (test-1-red.log, test-4-reverted.log, test-8-reverted2.log and,
for the final branch-free merge implementation, test-12-reverted3.log):
`FAIL! NoteShapeValidationTest::select_whereAdditiveReportsTheWholeResultingSelection()`
Actual `selected`: `QJsonArray(["note-106"])` (only the hit);
Expected: `QJsonArray(["note-106","note-110"])` (hit + retained).

GREEN evidence (test-2-green.log, test-5-restored.log, test-7-green2.log,
test-9-restored2.log, test-11-green3.log, test-13-restored3.log): all slots pass;
family runs (test-3-family.log, test-6-family-restored.log, test-10-family2.log,
test-14-family3.log): 3/3 CTest tests pass.

Gate evidence (feature-check-4.log, `RESULT: PASS`, exit 0 — the final run;
feature-check-1.log and feature-check-2.log also passed on earlier shapes, and
feature-check-3.log records the intermediate CCN 11 failure that prompted the
branch-free merge; file-length-check-2.log, exit 0, at exactly 500 code lines
for `src/core/ControlCommandsNoteShape.cpp`):
`fork-sources PASS`, `all-sources-reproduce PASS`,
`no-upstream-regression PASS`, `check-namespace PASS`, `no-tautology PASS`,
`doc-figures PASS`, `complexity PASS (no new item)`, `file-length PASS (no new item)`,
`RESULT: PASS`, exit 0. Both changed files were already registered in
`tests/fork-sources.txt` (`src/core/ControlCommandsNoteShape.cpp`,
`tests/src/core/NoteShapeValidationTest.cpp`), so no registration entry was needed.

## Self-check

Answers to the submit-check ASK items, with evidence:

1. Regression test fails without the fix and passes with it: RED exit 8 in
   test-1-red.log / test-4-reverted.log / test-8-reverted2.log /
   test-12-reverted3.log (product patch reverted via `git apply -R fix.patch`,
   rebuilt, ctest run from `build/tests`); GREEN exit 0 in test-2-green.log /
   test-5-restored.log / test-7-green2.log / test-9-restored2.log /
   test-11-green3.log / test-13-restored3.log (patch re-applied, rebuilt).
2. Deterministic: the test drives the real `note.select_where` command
   synchronously through `ControlRegistry::invoke` on an in-memory clip; no
   sleeps, no wall clock, no audio rendering, no races. The only injected
   state is `notes()[2]->setSelected(true)` before the call.
3. Fix at the cause and complete: the cause was `selected` being built from
   the hit list while `wanted`/the store included retained additive notes.
   The merge at `src/core/ControlCommandsNoteShape.cpp:504-506` makes the built
   list, the flags and the store agree. Siblings checked: `note.select`
   already reports its resulting selection (kept consistent); a search for
   other `additive` selection paths found only this handler; group-mate
   expansion still comes from `withGroupMates` before the merge and is
   covered by `select_whereBringsAlongGroupMates` (still passing).
4. No collateral damage: no project/saved data is written by this view-state
   command and nothing about loading changed; no limit or check was added
   anywhere (the only added code line merges already-validated indices);
   non-additive behaviour is asserted unchanged in the new test and by the
   existing slots. The file-length gate passes at exactly 500 code lines
   (file-length-check-2.log, exit 0) — no baseline was re-anchored.
5. ALREADY-FIXED/FALSE-POSITIVE branch: not applicable — verdict is FIXED;
   the pre-fix code is cited at the top of this report.

- Realtime/audio thread: no. The change is in a control-command handler
  (`selectWhere`), runs on the control thread, and adds an append/sort/unique
  over the already-retained `wanted` indices. Nothing on the audio thread changed.
- Undo: unchanged. `note.select_where` is view state with no checkpoint
  (`src/core/ControlCommandsNoteShape.cpp:470`); no undo step is added or removed.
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
