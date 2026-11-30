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

- **A verdict with evidence** — REAL, evidence above (`:164-173`, `:257`, `:185`, `:202` at base;
  reproduction message from `test-2-red.log`).
- **A deterministic regression test that fails without the fix and passes with it** — step 4b
  (EXIT 8 without the product change, EXIT 0 with it), no timing, sleeps or races; coalescing
  window pinned to 0 so undo steps do not depend on wall-clock time.
- **Fix at the cause, callers and siblings checked** — the per-row endpoint check is gone; the
  combined check is the only endpoint rule; the sibling comment in
  `ControlCommandsNoteShape.cpp` was updated; other note commands edit one note per argument and
  are unchanged.
- **No collateral damage** — no serialization, schema, description or reply shape changed; the
  limit still refuses a note left past `MaxSongLength` (negative control in the test); the family
  runs above (10/10 tests across 7 binaries) pass.
- **Realtime, undo, commands** — no realtime code touched, one undo step (asserted), no control
  command added (`ControlCommandsSnapshot` canary untouched; no gate failure).
- **Registration and gates** — both files already registered; `feature_check.py` RESULT: PASS
  (EXIT 0).
