FIXED

# Cluster new-p14-30: `note.edit` can refuse a batch whose final note shape is valid

The finding's line 251 is stale. The per-row endpoint check that refused a valid batch was at
`src/core/ControlCommandsNoteEdit.cpp:257` (base `34b5e30a2`), and the helper it called,
`checkEndPosition()`, at `:164`.

## Decision: REAL

`resolveEdits()` checked every row against the note's ORIGINAL shape before the batch's combined
shape was checked:

- `src/core/ControlCommandsNoteEdit.cpp:164-173` (base): `checkEndPosition()` computed
  `entry.value("position").toInt(note->pos().getTicks()) + entry.value("length").toInt(note->length().getTicks())`,
  i.e. the half a row does not name came from the note **as it is now**, not from the other rows.
- `:257` (base): that helper ran inside the per-row loop, and `return false` there aborted the
  whole batch before the combined check at `:262` was reached.
- The combined check already existed and already encoded the multi-row contract:
  `recordFinalShape()` (`:185` base, "Accumulate the position and length that all rows for one
  note will leave behind") and `checkFinalShapes()` (`:202` base). They were added by
  `a3fad803ce` for cluster new-p10-39, whose report
  (`docs/qwen-fixes-2026-10/cluster-new-p10-39.md`) says in so many words: "The per-row checks
  remain in place." So the file supported several rows for one note *and* refused batches that
  those rows make valid — exactly the reported contradiction.
- Reproduction (test run this session, product change only): a note at `MaxSongLength - 48` with
  length 48, row 0 `position: 0`, row 1 `length: MaxSongLength`. Reply:
  `edits[1] ends at 3839568, past the song limit of 1919808` (3839568 = the note's original
  position + the new length), while the shape the batch leaves is `0 + 1919808 = 1919808`, inside
  the limit. Log `test-2-red.log` / `test-7-red-reverse.log`.

The bug is not by design: none of the AGENTS.md "Verified facts" entries cover batch row
validation, and the command's description promises the batch is "validated first" as a batch.

## The fix (`src/core/ControlCommandsNoteEdit.cpp`)

- Removed `checkEndPosition()` (base `:164-173`) and its call (base `:257`). The endpoint rule now
  lives only in `checkFinalShapes()` (`:193`), which sums the shape each note is left with in
  `qint64` — the wider type is unchanged.
- New comment at `:245-248` records why the row is not checked on its own.
- `recordFinalShape()` (`:171`) is unchanged, so the final shape starts from the note's own
  position and length: a note that is *already* past the limit is still refused by any batch that
  leaves it there (same verdict as before, not weaker), and a batch that only fixes it is now
  accepted (the reported case).
- `resolveEdits` still returns `checkFinalShapes(...)` at `:253` unchanged; every other check
  (`checkEditKeys`, `checkFieldValue`, `checkRecurPattern`) and the write path, checkpoint and
  inverse are untouched.
- `src/core/ControlCommandsNoteShape.cpp:190-192`: comment only. It named the removed helper;
  it now names `checkFinalShapes`. `checkNewEndPosition()` itself is unchanged and correct
  (`note.add_many` creates a new note per row, so there is no combined shape to accumulate).

No control command was added, no schema, description or result shape changed, so
`ControlCommandsSnapshot` and its canary are untouched.

### Callers and siblings checked

- `resolveEdits` has one caller, `editNotes` (`:423`); nothing else calls it.
- The other note commands that bound a note's end (`note.move`, `note.resize`,
  `note.add_many`, `note.repeat`, `note.harmony`, `note.record`, `note.melody`,
  `note.steps`) act on one note per argument, so their per-row checks have no rows to combine and
  are left as they are.
- The remaining per-row check in the same loop, `checkRecurPattern`, reads the note's original
  `recur_length` when a row sets only `recur_mask`. That is the same *shape* of question but a
  different rule and a different contract; it is not part of this finding and is reported under
  "Other findings" rather than changed here.

## Regression test

`tests/src/core/NoteEditRangeTest.cpp:193-230`, `aBatchWhoseFinalShapeFitsIsAccepted` — the
existing registered `note.edit` range test, same fixture:

1. A one-note clip whose note ends exactly at `MaxSongLength` (`position = MaxSongLength - 48`,
   `length = 48`), asserted in the test.
2. One batch, two rows for that note: `position: 0`, then `length: MaxSongLength`. The batch must
   be accepted (`QVERIFY2(moved.ok, ...)`), report `edited: 2`, and leave `position 0`,
   `length MaxSongLength`.
3. One `control.undo` must restore both halves — the undo stays one honest step.
4. Negative control: the same two rows with `position: 1` end one tick past the limit, must be
   refused with `InvalidArgs` and write nothing, so the limit is still enforced from the combined
   shape.

Determinism: the test sets `control.set_undo_coalescing` `window_ms` 0 and restores
`control::UndoCoalesceWindowMs` at the end, so no wall-clock window is involved; no sleeps, no
threads, no injected clock, no skip.

### Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | two rows on one note, combined end inside the limit | new test, step 2 |
| failure | combined end past the limit, nothing written | new test step 4; `duplicateEditsMustFitTheirCombinedFinalShape` (`:175`) |
| exhaustion / boundary | end exactly at `MaxSongLength` accepted; `position: MaxSongLength` with any length refused | new test step 1/2; `aNoteMayNotEndPastTheSongLimit` |
| undo | one `control.undo` restores both halves | new test step 3 |
| reconfiguration | none — the command has no size/settings path | n/a |
| audio thread | the handler is UI-thread control code; the file is not in the render path and nothing was added to realtime code | n/a |
| platform | core + Qt only (`QJsonObject`, `qint64`), no platform API, builds in the Qt5/Qt6 matrix | build logs below |

## Evidence: commands and exit codes

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-30`,
branch `bugs/qwen-new-p14-30`, base `34b5e30a2`. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-30.r1/logs`.

| # | Command (worktree, unless `build/tests` says otherwise) | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target NoteEditRangeTest -j4` (first attempt) | 2 | build-1-red.log — my new test had a brace error: `NoteEditRangeTest.cpp:317: error: expected '}' at end of input`; fixed in the test, no product code involved |
| 2 | `cmake --build build --target NoteEditRangeTest -j4` | 0 | build-2-red.log |
| 3 | **RED** `ctest -R NoteEditRangeTest --output-on-failure` (in build/tests) | **8** | test-2-red.log — `FAIL! : NoteEditRangeTest::aBatchWhoseFinalShapeFitsIsAccepted() 'moved.ok' returned FALSE. (edits[1] ends at 3839568, past the song limit of 1919808)`; `Totals: 11 passed, 1 failed, 0 skipped` |
| 4 | `cmake --build build --target NoteEditRangeTest zene -j4` (with the fix) | 0 | build-3-green.log |
| 5 | **GREEN** `ctest -R NoteEditRangeTest --output-on-failure` | **0** | test-3-green.log — `100% tests passed out of 1` |
| 6 | `./NoteEditRangeTest aBatchWhoseFinalShapeFitsIsAccepted` (in build/tests) | 0 | test-4-green-single.log — `PASS : NoteEditRangeTest::aBatchWhoseFinalShapeFitsIsAccepted()` |
| 7 | `cmake --build build --target NoteEditingCommandsTest ControlEditCommandsTest NoteShapeValidationTest NoteNoOpEditUndoStepTest -j4` | 0 | build-4-family.log |
| 8 | `ctest -R 'NoteEditRangeTest\|NoteEditingCommandsTest\|ControlEditCommandsTest\|NoteShapeValidationTest\|NoteNoOpEditUndoStepTest' --output-on-failure` | 0 | test-5-family.log — `100% tests passed out of 5` |
| 9 | `cmake --build build --target NoteEditorTest ControlNoteNoOpUndoTest -j4` | 0 | build-5-gui-family.log |
| 10 | `ctest -R 'NoteEditorTest\|ControlNoteNoOpUndoTest' --output-on-failure` | 0 | test-6-gui-family.log — `100% tests passed out of 2` |

### Step 4b: the test catches the bug

| # | Command | EXIT | Evidence |
|---|---|---|---|
| 11 | `git diff -- src/core/ControlCommandsNoteEdit.cpp src/core/ControlCommandsNoteShape.cpp > .../logs/fix.patch` | 0 | fix.patch, 71 lines |
| 12 | `git apply -R .../logs/fix.patch` | 0 | `git status --short` afterwards: only ` M tests/src/core/NoteEditRangeTest.cpp` |
| 13 | `cmake --build build --target NoteEditRangeTest -j4` | 0 | build-6-red-reverse.log |
| 14 | **RED again** `ctest -R NoteEditRangeTest --output-on-failure` | **8** | test-7-red-reverse.log — same `FAIL!` line, `Totals: 11 passed, 1 failed` |
| 15 | `git apply .../logs/fix.patch` | 0 | product code back |
| 16 | `cmake --build build --target NoteEditRangeTest zene -j4` | 0 | build-7-green-reapply.log |
| 17 | **GREEN again** `ctest -R NoteEditRangeTest --output-on-failure` | **0** | test-8-green-reapply.log — `100% tests passed out of 1` |

The whole cycle is summarised in `logs/fix-patch-cycle.log`.

### Gates

| Command | EXIT | Result |
|---|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gates-1.log: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS ("no new item in your files"), file-length PASS ("no new item in your files"), **RESULT: PASS** |
| same command, re-run with this report in the tree (4 changed files) | **0** | gates-2.log: same eight PASS rows, **RESULT: PASS** |

## Registration, realtime, undo

- No new product file: `src/core/ControlCommandsNoteEdit.cpp`,
  `src/core/ControlCommandsNoteShape.cpp` and `tests/src/core/NoteEditRangeTest.cpp` are already in
  `tests/fork-sources.txt` (lines 1864, 1874, 2979). `tests/upstream-modifications.txt` unchanged.
- Realtime: no process/render code touched, nothing added that allocates, locks, waits or logs on
  the audio thread.
- Undo: one `MidiClip` checkpoint per batch as before, one step (asserted by the new test).

## Other findings

- `resolveEdits`'s other per-row check, `checkRecurPattern` (`src/core/ControlCommandsNoteEdit.cpp`,
  after this edit at `:249`), still reads the note's ORIGINAL `recur_length` for a row that sets
  only `recur_mask`, so a batch that sets `recur_length: 2` in one row and `recur_mask: 1` in
  another is refused ("needs a recur_length"). Same family of question, different rule and
  different contract; not fixed here (out of scope for new-p14-30) and not tested.
- `checkFinalShapes` names the row that last set `position`/`length` in its error index, not
  necessarily the row that made the shape illegal. Pre-existing, unchanged.
- `build-1-red.log` records my own first compile error in the new test (EXIT 2); it is kept so the
  sequence is honest.

## Self-check

The five ASK items of `submit_check.py` (`logs/submit-1.log`), answered in its order:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** `git apply -R logs/fix.patch` (EXIT 0) then `cmake --build build --target
   NoteEditRangeTest -j4` (EXIT 0) then `ctest -R NoteEditRangeTest --output-on-failure` **EXIT 8**
   (`test-7-red-reverse.log`: `FAIL! : NoteEditRangeTest::aBatchWhoseFinalShapeFitsIsAccepted()
   'moved.ok' returned FALSE. (edits[1] ends at 3839568, past the song limit of 1919808)`,
   `Totals: 11 passed, 1 failed`). `git apply logs/fix.patch` (EXIT 0), rebuild (EXIT 0),
   `ctest -R NoteEditRangeTest` **EXIT 0** (`test-8-green-reapply.log`: `100% tests passed out of
   1`, and `test-4-green-single.log`: `PASS : NoteEditRangeTest::aBatchWhoseFinalShapeFitsIsAccepted()`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses)."** No sleeps, threads or timers. The only wall-clock element in this area is
   undo coalescing (`control.set_undo_coalescing`, a 400 ms window); the test sets `window_ms` 0
   (every command its own undo step) and restores `control::UndoCoalesceWindowMs` at the end, so
   the single `control.undo` cannot depend on time. The values are injected through the command's
   own arguments and the model (`position = MaxSongLength - 48`, `length = 48`), and the limit is
   read from the engine's constant `MaxSongLength`, not hard-coded.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was
   checked and stays consistent."** Cause: the per-row `checkEndPosition()` call
   (base `:257`) is removed with its helper (base `:164-173`), so the endpoint rule is the
   combined `checkFinalShapes()` only (`:193`, called at `:253`). Callers: `resolveEdits()` has one
   caller, `editNotes()` (`:423`), unchanged. Siblings: the stale reference to the removed helper
   in `src/core/ControlCommandsNoteShape.cpp:190-192` was updated; `checkNewEndPosition()` there is
   a per-new-note check (`note.add_many` has one note per row, no combined shape) and is unchanged;
   `note.move`, `note.resize`, `note.repeat`, `note.harmony`, `note.melody`, `note.record` and
   `note.steps` each edit one note per argument and keep their own end checks. The remaining
   per-row check in the same loop (`checkRecurPattern`) is a different rule and is listed under
   "Other findings" instead of being changed.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or
   check you added does not hit other callers that legitimately exceed it."** No serialization,
   schema, description, reply shape or checkpoint changed, so saved projects load and save exactly
   as before. No limit was added; the existing limit is now applied to the shape a batch leaves
   behind, and `recordFinalShape()` seeds that shape from the note's own position and length, so a
   note that already ends past `MaxSongLength` is still refused by any batch that leaves it
   there (no other caller becomes able to exceed it) and a batch that repairs such a note is now
   accepted. The negative control in the test (`position: 1`, `length: MaxSongLength` -> refused,
   nothing written) proves the limit is still enforced. Family runs: 5/5 binaries
   (`test-5-family.log`) and 2/2 GUI binaries (`test-6-gui-family.log`) pass, EXIT 0 both.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** Not applicable: the verdict is FIXED. The code that showed the bug
   before the fix is `src/core/ControlCommandsNoteEdit.cpp:164-173` and `:257` at base
   `34b5e30a2`, and the contract it broke is the one `recordFinalShape()` (`:185` at base) and
   `checkFinalShapes()` (`:202` at base) implement.

Procedure items:

- **Realtime, undo, commands** — no process/render code touched, nothing added that allocates,
  locks, waits or logs on the audio thread; one `MidiClip` checkpoint and one undo step (asserted
  by the test); no control command added, so `ControlCommandsSnapshot` and its canary are
  untouched.
- **Registration and gates** — no new product file; `src/core/ControlCommandsNoteEdit.cpp`,
  `src/core/ControlCommandsNoteShape.cpp` and `tests/src/core/NoteEditRangeTest.cpp` are already
  in `tests/fork-sources.txt`; `feature_check.py` **RESULT: PASS** (EXIT 0, `gates-1.log`).
- **Honest sequence** — `build-1-red.log` keeps my own first compile error in the new test
  (EXIT 2) instead of hiding it.
