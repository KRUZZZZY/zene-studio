FIXED

# Cluster new-p17-12-port: recurrence edits split across `note.edit` rows were rejected against stale state

## Decision: REAL

At base `f014192e80`, `src/core/ControlCommandsNoteEdit.cpp:214` (`checkRecurPattern`) validated
each row against the note's ORIGINAL `recurLength`:

- `:216-217`: a row passed only if its own `recur_mask` was 0 or its own `recur_length` (falling
  back to `note->conditions().recurLength`, the pre-batch value) was nonzero;
- `:249` (base): it ran inside the per-row loop in `resolveEdits`, so one bad row refused the
  whole batch before anything was written.

So a batch splitting the two halves of one recurrence edit across two rows — `{recur_length: 2}`
then `{recur_mask: 1}`, or the reverse — was refused with `edits[<mask row>].recur_mask needs a
recur_length`, although the pattern the batch leaves behind is valid. This is the same stale-state
shape cluster new-p14-30 fixed for the note END (`docs/qwen-fixes-2026-10/cluster-new-p14-30.md`
lines 149-153 already flagged `checkRecurPattern` as the sibling left behind). Reproduction this
session, before the fix (`test-1-red.log`):

- `FAIL! : NoteEditRangeTest::recurrenceSplitLengthThenMaskIsAccepted() 'result.ok' returned
  FALSE. (edits[1].recur_mask needs a recur_length)`
- `FAIL! : NoteEditRangeTest::recurrenceSplitMaskThenLengthKeepsMask() 'result.ok' returned
  FALSE. (edits[0].recur_mask needs a recur_length)`

There is a second half to the same defect: merely relaxing the per-row check would leave the
mask-first order broken at apply time. `conditionsAfter()` (`src/core/ControlCommandsNoteEdit.cpp:358`)
cuts the mask to 0 while `recurLength` is 0, so a mask row applied before the length row lands
would silently drop the mask. The fix below therefore also rewrites the rows, not just the check.

## The fix (`src/core/ControlCommandsNoteEdit.cpp`, no header change)

- Replaced `checkRecurPattern` (base `:214-223`) and its call (base `:249`) with per-note combined
  recurrence recording, mirroring the new-p14-30 `FinalNoteShape` design:
  - `FinalNoteRecur` (`:215`) / `FinalNoteRecurs` (`:222`): the combined `recurLength`/`recurMask`
    one note is left with, plus `maskIndex`, the row that last set `recur_mask` (-1 when none does).
  - `recordFinalRecur()` (`:226`): accumulates each recurrence-bearing row into that note's
    combined pair, seeded from the note's own pattern so a row naming one half keeps the other.
  - `finalizeRecurs()` (`:250`): validates the combined pair once (a mask row with nonzero mask
    whose combined length is 0 is still refused, naming the last mask row — same error text as
    before), then writes the combined `recur_length`/`recur_mask` into every recurrence-bearing
    row (`:268-274`), so `conditionsAfter` (`:358`) applies the same final pattern whichever row
    runs first and never drops the mask.
- `resolveEdits()` (`:279`): records recurrences alongside the final shapes (`:307`), keeps the
  new-p14-30 `checkFinalShapes` logic unchanged and runs it BEFORE `finalizeRecurs` (`:310-311`).
  `checkEndPosition` was not resurrected.
- Semantics preserved for the non-split paths: a batch with no mask row keeps the note's mask,
  cut to its new pattern by `conditionsAfter` exactly as a lone `recur_length` row did before
  (so clearing the length to 0 still clears the mask); a lone mask row on a note that already
  has a pattern length still passes (seeded from the note); a lone mask row with no pattern
  anywhere is still refused.
- Downstream consumers need no change and stay consistent because they read the rewritten rows:
  `previousValues()` (`:314`, called at `:499`) already emits the original length+mask pair for
  any row carrying either field, so the inverse restores both halves; `editChangesAnyNote()`
  (`:463`) replays `conditionsAfter` per row (`:471`) and now sees the combined pair on every
  recurrence-bearing row, so the no-change guard and the write path (`applyEdit` -> the
  `conditionsAfter` call at `:364`) agree.

### Callers and siblings checked

- `resolveEdits` has one caller, `editNotes()` (`:488`, same file); nothing else calls it.
- `checkRecurPattern` existed only here (search: no other definition or caller), so replacing it
  leaves no dangling reference.
- The other commands that publish `recur_length`/`recur_mask` (`note.probability_set` in
  `src/core/ControlCommandsNoteProbability.cpp:133-134`, the slide/notes commands) only put the
  pair in their result schema; they edit one note from one argument object, so they have no
  split-rows case and are untouched.
- `conditionsAfter` has exactly two callers, `applyConditions` (`:364`) and
  `editChangesAnyNote` (`:471`); both consume the rewritten rows.
- No control command was added and no schema, description or result shape changed, so
  `ControlCommandsSnapshot` and its canary are untouched (family run below includes
  `ControlEditCommandsTest`).

## Regression tests (`tests/src/core/NoteEditRangeTest.cpp`)

Helpers added at `:96-109` (`editBatch`, `splitRecurrence`); three tests inserted immediately
after `aBatchWhoseFinalShapeFitsIsAccepted` (`:197-245`):

1. `recurrenceSplitLengthThenMaskIsAccepted` (`:250`): `{recur_length: 2}` row, then
   `{recur_mask: 1}` row -> accepted, `edited == 2`, note left at length 2 / mask 1, one
   `control.undo` restores 0 / 0.
2. `recurrenceSplitMaskThenLengthKeepsMask` (`:272`): mask row first, then length row ->
   accepted, length 2 / mask 1 (the mask is NOT cut to 0 by the intermediate state), one undo
   restores 0 / 0.
3. `recurrenceSplitEndingWithoutLengthIsRejected` (`:292`): mask row then `{recur_length: 0}`
   row -> `InvalidArgs`, nothing written (0 / 0), so the combined check still refuses a mask
   with no pattern length.

### Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | length row then mask row; mask row then length row; one undo restores both halves | tests 1-2 |
| failure | combined length 0 with a nonzero mask row; nothing written | test 3 |
| exhaustion / boundary | lone mask with no pattern anywhere still refused (existing contract, unchanged code path via seed + `maskIndex`); mask cut to pattern by `conditionsAfter` unchanged | test 3; `conditionsAfter` `:358` untouched |
| reconfiguration | none — the command has no size/settings path | n/a |
| audio thread | handler is UI-thread control code; nothing added to process/render code | n/a |
| platform | core + Qt only (`QJsonObject`, `std::unordered_map`), no platform API | build logs below |

Determinism: no sleeps, threads or timers; the tests set `control.set_undo_coalescing`
`window_ms` 0 and restore `control::UndoCoalesceWindowMs`, so the single `control.undo` cannot
depend on the wall-clock coalescing window (same seam as `aBatchWhoseFinalShapeFitsIsAccepted`).
No `QSKIP`/`QEXPECT_FAIL` anywhere.

## Evidence: commands and exit codes

Worktree `kads-new-p17-12-port`, branch `bugs/qwen-new-p17-12-port-port`, base `f014192e80`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-12-port.r3/logs`. Builds used
`-j4` with a 2700000 ms timeout; ctest run from `build/tests`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target NoteEditRangeTest -j4` (tests only, RED build) | 0 | build-1-red.log |
| 2 | **RED** `ctest -R NoteEditRangeTest --output-on-failure` | **8** | test-1-red.log — both split-order tests FAIL with `recur_mask needs a recur_length`; `Totals: 13 passed, 2 failed, 0 skipped` |
| 3 | `cmake --build build --target NoteEditRangeTest zene -j4` (with fix) | 0 | build-2-green.log |
| 4 | **GREEN** `ctest -R NoteEditRangeTest --output-on-failure` | **0** | test-2-green.log — `100% tests passed out of 1` |
| 5 | `cmake --build build --target NoteEditingCommandsTest ControlEditCommandsTest NoteShapeValidationTest NoteNoOpEditUndoStepTest -j4` | 0 | build-3-family.log |
| 6 | `ctest -R 'NoteEditingCommandsTest\|ControlEditCommandsTest\|NoteShapeValidationTest\|NoteNoOpEditUndoStepTest' --output-on-failure` | 0 | test-3-family.log |

### Step 4b: the test catches the bug

| # | Command | EXIT | Evidence |
|---|---|---|---|
| 7 | `git diff -- src/core/ControlCommandsNoteEdit.cpp > .../logs/fix.patch` | 0 | fix.patch, 109 lines |
| 8 | `git apply -R .../logs/fix.patch` | 0 | `git status --porcelain` afterwards: only ` M tests/src/core/NoteEditRangeTest.cpp` |
| 9 | `cmake --build build --target NoteEditRangeTest -j4` | 0 | build-4-red-reverse.log |
| 10 | **RED again** `ctest -R NoteEditRangeTest --output-on-failure` | **8** | test-4-red-reverse.log — same two FAIL lines, `Totals: 13 passed, 2 failed` |
| 11 | `git apply .../logs/fix.patch` | 0 | product code back |
| 12 | `cmake --build build --target NoteEditRangeTest zene -j4` | 0 | build-5-green-reapply.log |
| 13 | **GREEN again** `ctest -R NoteEditRangeTest --output-on-failure` | **0** | test-5-green-reapply.log — `100% tests passed out of 1` |

### Gates (pre-report run; re-run logged at submit time)

| Command | EXIT | Result |
|---|---|---|
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gates-1.log: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS ("no new item in your files"), file-length PASS ("no new item in your files"), RESULT: PASS |

## Registration, realtime, undo

- No new product file. `src/core/ControlCommandsNoteEdit.cpp` is already in
  `tests/fork-sources.txt:1910` and `tests/src/core/NoteEditRangeTest.cpp` at
  `tests/fork-sources.txt:3076`; `tests/upstream-modifications.txt` unchanged. Gates PASS (above).
- Realtime: no process/render code touched; the handler allocates only on the UI/control thread
  as before (one map entry per recurrence-bearing note in a batch the caller built).
- Undo: still one `MidiClip` checkpoint and one undo step per batch (`:500`), asserted by tests
  1-2; the inverse carries the original length+mask pair via `previousValues` (`:499`).

## Self-check

The five ASK items of `submit_check.py` (first seen in `submit-0-precommit.log`, this session),
answered in its order:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."** Reverted: `git apply -R .../logs/fix.patch` EXIT 0, rebuild EXIT 0
   (build-4-red-reverse.log), `ctest -R NoteEditRangeTest` **EXIT 8** (test-4-red-reverse.log:
   both split-order tests FAIL, `Totals: 13 passed, 2 failed`). Restored: `git apply
   .../logs/fix.patch` EXIT 0, rebuild EXIT 0 (build-5-green-reapply.log), `ctest -R
   NoteEditRangeTest` **EXIT 0** (test-5-green-reapply.log: `100% tests passed out of 1`).
   The original RED run before the fix is test-1-red.log, also EXIT 8.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses)."** No sleeps, threads or timers. The undo tests use the
   `control.set_undo_coalescing` seam (`window_ms` 0 makes each command its own undo step;
   restored to `control::UndoCoalesceWindowMs` afterwards), so the single `control.undo` cannot
   depend on time. All values are injected through `note.edit` arguments (`recur_length: 2`,
   `recur_mask: 1`, and the negative control `recur_length: 0`) on a fresh clip whose starting
   pattern (0/0) is asserted first.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was
   checked and stays consistent."** Cause: the per-row `checkRecurPattern` (base `:214`, called
   at base `:249`) read the note's ORIGINAL `recurLength`; it is replaced by combined per-note
   recording (`recordFinalRecur` `:226`, `finalizeRecurs` `:250`) that validates the pattern the
   batch leaves behind and writes the combined pair into every recurrence-bearing row (`:268-274`)
   so `conditionsAfter` (`:358`) cannot drop a mask-first row's mask. `checkFinalShapes` (new-p14-30,
   `:193`) is unchanged, still runs first (`:310`), and `checkEndPosition` was not resurrected.
   Callers/siblings: `resolveEdits` <- only `editNotes` (`:488`); `conditionsAfter` <- only
   `applyConditions` (`:364`) and `editChangesAnyNote` (`:471`), both fed the rewritten rows;
   `previousValues` (`:314`, `:499`) already round-trips the pair, so undo stays consistent.
   Other recur-publishing commands take one note per argument (no split rows) and are untouched.
   Family suite EXIT 0 (test-3-family.log: NoteEditingCommandsTest, ControlEditCommandsTest,
   NoteShapeValidationTest, NoteNoOpEditUndoStepTest).
4. **"No collateral damage: old projects and saved data still load as before, and any limit or
   check you added does not hit other callers that legitimately exceed it."** No serialization,
   schema, description, reply shape, checkpoint or field range changed, so saved projects load
   and save exactly as before. No new limit: the combined check refuses only the same shape the
   old per-row check refused — a nonzero mask with no pattern length anywhere (seeded from the
   note itself, so a note that legitimately already has a pattern still accepts a mask-only row,
   and a length-only clearing row still passes and clears the mask via `conditionsAfter`).
   Test 3 proves the refusal still writes nothing; tests 1-2 prove the previously refused valid
   batches now apply in full. Family run EXIT 0 (build-3-family.log / test-3-family.log), and
   `zene` was rebuilt with the fix (build-2-green.log, build-5-green-reapply.log).
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** Not applicable: the verdict is FIXED. The defect was at base
   `src/core/ControlCommandsNoteEdit.cpp:214-223` (called at `:249`), reproduced RED this session
   (test-1-red.log / test-4-red-reverse.log, EXIT 8).

## Other findings

- `finalizeRecurs` reports the LAST row that set `recur_mask` for an invalid combined pattern,
  mirroring `checkFinalShapes` reporting the last row that set position/length. An earlier mask
  row in the same batch is not named. Pre-existing style of the sibling check, unchanged.
- The first RED build attempt in this session hit the shell tool's default 120 s timeout while
  queueing behind the shared build guard; it was re-run with a 2700000 ms timeout (build-1-red.log,
  EXIT 0). No product or test code was involved.
