ALREADY-FIXED

# Cluster new-p20-9: "Snapping notes can record an undo step when it moves nothing"

**Verdict: ALREADY-FIXED** on branch `bugs/qwen-new-p20-9`. The finding describes
`scale.snap_notes` taking the MidiClip journal checkpoint before it knew whether the snap
moved anything. That is exactly Luna cluster **new-p14-72**, fixed on this branch by commit
**`cc76911448`** ("fix(cluster new-p14-72): a snap that moves nothing takes no undo step"),
which is an ancestor of HEAD (`merge-base --is-ancestor cc76911448 HEAD` → `ANCESTOR_EXIT=0`,
run below). The handler now asks the engine's own rule first and takes the checkpoint only
when a note would move, and it records no `__transaction` for a no-op. The regression test
that guards it (`tests/src/core/ControlNoteScaleVerbsTest.cpp:982`) passes on HEAD and fails
when that one-line gate is reverted - both runs are logged below.

## Code evidence (line numbers as they are now; the finding's 103-108 moved)

| file:line | statement | what it shows |
| --- | --- | --- |
| `src/core/ControlCommandsScaleEdit.cpp:108` | `const bool changes = NoteTransform::countOffScale(notes, resolved.classes) > 0;` | the question is asked BEFORE the edit, of the engine |
| `src/core/ControlCommandsScaleEdit.cpp:109` | `control::checkpointNoteEdit(clip, changes);` | the checkpoint is taken only when a note would move (the finding's defect line was `clip->addJournalCheckPoint();` here) |
| `src/core/ControlCommandsScaleEdit.cpp:144-152` | `if (changes) { ... __transaction ... }` | a no-op records no inverse, because it has no step behind it |
| `include/ControlNoteShared.h:112` | `void checkpointNoteEdit(MidiClip* clip, bool changes);` | the shared contract: "an edit that changed NOTHING leaves the flag alone ... because it leaves no undo step either"; the doc names `scale.snap_notes - Luna clusters new-p14-41 and new-p14-72` |
| `src/core/ControlNoteShared.cpp:70-78` | `if (clip != nullptr && changes) { clip->addJournalCheckPoint(); }` | the gate itself, in one place, shared with the four note edits |
| `src/core/NoteTransform.cpp:386-398` | `countOffScale` moves nothing, only counts: `if (nearestInScaleKey(note->key(), classes) != note->key()) { ++count; }` | the count uses the SAME predicate as the edit |
| `src/core/NoteTransform.cpp:365-382` | `snapToScale`: `if (best != key) { note->setKey(best); ++changed; }` with `best = nearestInScaleKey(key, classes)` | so `changes` is true exactly when `changed > 0`; the gate neither invents a step nor swallows one |
| `tests/src/core/ControlNoteScaleVerbsTest.cpp:982` | `aSecondSnapOfAClipAlreadyInScaleTakesNoUndoStep()` | the regression: snap a C-major clip that is already in scale, assert `journal->undoDepth()` is unchanged and ONE undo restores the first snap's key |

The only product caller of `NoteTransform::snapToScale` is this handler (fff grep, one product
match at `src/core/ControlCommandsScaleEdit.cpp:110`; the other match is the engine's own unit
test `tests/src/core/NoteTransformTest.cpp:471`), so no sibling path takes a snap checkpoint
unguarded. The three refusals (no scale, empty clip, empty selection scope) all return before
line 109, so they take no step either.

## Regression test matrix (procedure step 3)

| path | case | test |
| --- | --- | --- |
| normal | clip with one out-of-scale note: 1 moved, exactly one step, one undo restores the key | `ControlNoteScaleVerbsTest::snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack` |
| the finding (no-op) | clip already in scale: `notes_moved == 0`, `undoDepth` unchanged, one undo restores the earlier snap | `ControlNoteScaleVerbsTest::aSecondSnapOfAClipAlreadyInScaleTakesNoUndoStep` |
| failure / refusal | empty clip → typed `Refused`, no step; no scale in context or on the call → `Refused`, no step | `snapOnAnEmptyClipNamesTheEmptyClipAsTheReason`, `theScaleContextIsReversibleAndSnapRefusesWithoutOne` |
| exhaustion | every note in scale = the no-op case above (the count is 0, the gate is not taken) | same test |
| reconfiguration | `scale.set` / `scale.root_set` before the snap, and a snap after the context changed is a real edit and takes a step (same line, `changes` true) | `theScaleContextIsReversibleAndSnapRefusesWithoutOne`, `snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack` |
| selection scope | the gate is asked of the scoped `notes` vector (`scopeNotes`, `src/core/ControlNoteShared.cpp:49-63`), so a selection with nothing out of scale takes no step; there is no dedicated selection-scope no-op test - the code path is the same single line | not separately covered; stated, not claimed as tested |
| audio thread | the handler is a control command on the command thread, not the audio path; this lane changes no code, so nothing new runs per period | n/a (no product diff) |
| platform | no API change (int / `std::vector` only), so Qt 5.15 and MSVC build as before | n/a (no product diff) |

## Commands and results (this session; all logs in the run's log folder)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-9.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-9`.

1. The fix is on this branch:

```
git -C <wt> merge-base --is-ancestor cc76911448 HEAD; echo ANCESTOR_EXIT=$?
ANCESTOR_EXIT=0
```

2. Baseline, fixed tree - build and run the guarding test:

```
cmake --build build --target ControlNoteScaleVerbsTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R "^ControlNoteScaleVerbsTest$" --output-on-failure > logs/test-1-baseline-green.log 2>&1; echo EXIT=$?
EXIT=0          # 1/1 Test #116: ControlNoteScaleVerbsTest ... Passed
```

3. RED - revert exactly the gate line (`control::checkpointNoteEdit(clip, changes);` →
   `clip->addJournalCheckPoint();`, the pre-fix statement) and run the same test:

```
git diff -- src/core/ControlCommandsScaleEdit.cpp > logs/unfix.patch; echo DIFF_EXIT=$?
DIFF_EXIT=0
git apply -R --check logs/unfix.patch; echo CHECK_REVERSE_EXIT=$?
CHECK_REVERSE_EXIT=0
cmake --build build --target ControlNoteScaleVerbsTest -j4 > logs/build-2-red.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R "^ControlNoteScaleVerbsTest$" --output-on-failure > logs/test-2-red.log 2>&1; echo EXIT=$?
EXIT=8
    FAIL!  : ControlNoteScaleVerbsTest::aSecondSnapOfAClipAlreadyInScaleTakesNoUndoStep() Compared values are not the same
       Actual   (journal->undoDepth()): 98
       Expected (depthAfterTheSnap)   : 97
       Loc: [../../tests/src/core/ControlNoteScaleVerbsTest.cpp(1015)]
    FAIL!  : ControlNoteScaleVerbsTest::snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack()
       Actual   (noteKey(fixture.clip, 1)): 60
       Expected (61)                      : 61
    Totals: 27 passed, 2 failed, 0 skipped, 0 blacklisted
```

The second failure is the consequence the finding predicts: the empty step sits on top of the
first snap's, so one undo is spent on the no-op and the clip stays snapped.

4. GREEN - restore the fix and rerun:

```
git apply -R logs/unfix.patch; echo APPLY_REVERSE_EXIT=$?
APPLY_REVERSE_EXIT=0
git status --porcelain        # empty: the product tree is back to HEAD
cmake --build build --target ControlNoteScaleVerbsTest -j4 > logs/build-3-green.log 2>&1; echo BUILD_EXIT=$?
BUILD_EXIT=0
cd build/tests && ctest -R "^ControlNoteScaleVerbsTest$" --output-on-failure > logs/test-3-green.log 2>&1; echo CTEST_EXIT=$?
CTEST_EXIT=0    # 1/1 Test #116: ControlNoteScaleVerbsTest ... Passed
```

5. Family and siblings of the shared no-op rule:

```
cd build/tests && ctest -R "^ControlNote|^NoteTransformActionsTest|^NoteNoOpEditUndoStepTest" --output-on-failure > logs/test-6-note-family.log 2>&1; echo FAMILY_EXIT=$?
FAMILY_EXIT=8   # 3 passed, 4 "Not Run" (binaries not built in this tree), 1 pre-existing failure: ControlNoteEditor
cmake --build build --target NoteNoOpEditUndoStepTest NoteTransformActionsTest -j4 > logs/build-4-siblings.log 2>&1; echo BUILD_EXIT=$?
BUILD_EXIT=0
cd build/tests && ctest -R "^NoteNoOpEditUndoStepTest$|^NoteTransformActionsTest$" --output-on-failure > logs/test-7-siblings.log 2>&1; echo EXIT=$?
EXIT=0          # 2/2 passed
```

`ControlNoteEditor` (`build/tests`, `logs/test-5-controlnoteeditor.log`, `EXIT=8`) fails on
the notes `a real instrument is available for the conversion (devices=[])` - an environment
failure with no plugin installed, unrelated to snapping and present on unmodified HEAD.

6. Gates (`tests`/`include` unchanged; the only change in this lane is this report):

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > logs/gates-1.log 2>&1; echo GATES_EXIT=$?
GATES_EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
The product change is commit `cc76911448`, already in this tree; this lane adds none. I
reverted exactly its checkpoint line into `logs/unfix.patch`, rebuilt and ran: `ctest` EXIT 8
(`logs/test-2-red.log`), failure at `tests/src/core/ControlNoteScaleVerbsTest.cpp:1015`
(undoDepth 98 vs 97) and `snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack`
(key 60 vs 61). Restored with `git apply -R logs/unfix.patch` (EXIT 0, `git status` empty),
rebuilt (`logs/build-3-green.log` BUILD_EXIT=0) and reran: `ctest` EXIT 0
(`logs/test-3-green.log`, 1/1 passed). Steps 3 and 4 above carry the full commands.

**ASK: the test is deterministic - no wall-clock timing, sleeps or races.**
The test builds a fixed fixture through the registry (`note.add` ×3 at keys 60/61/62,
`scale.set` Major, `scale.root_set` 0), calls `scale.snap_notes` through
`ControlRegistry::invoke`, and asserts `ProjectJournal::undoDepth()` deltas and note keys.
The undo is `control.undo` through the same registry (`REV_UNDO_OR_FAIL`). No timestamps, no
sleeps, no threads, no file I/O; the only state is the song the test creates and clears.

**ASK: the fix is at the cause and complete; every caller and sibling checked.**
The gate is at the single point where the snap takes its step
(`src/core/ControlCommandsScaleEdit.cpp:109`) and goes through the one shared helper the four
note edits use (`control::checkpointNoteEdit`, `src/core/ControlNoteShared.cpp:70-78`). The
predicate is the engine's own: `countOffScale` (`src/core/NoteTransform.cpp:386`) and
`snapToScale` (`:365`) both move/count exactly when `nearestInScaleKey(key) != key`, so
`changes` cannot drift from `changed`; a real snap still takes exactly one step (asserted by
`aRealChangeStillTakesExactlyOneUndoStep` in `NoteNoOpEditUndoStepTest` and by
`snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack`). The reply's `__transaction`
is gated by the same flag (`:144-152`), so a no-op claims no inverse. Only one product caller
of `snapToScale` exists (fff grep). Sibling commands of the group (`scale.get_state`,
`scale.list`, `scale.set`, `scale.root_set`, `scale.detect`) edit no notes, so no checkpoint
question arises for them.

**ASK: no collateral damage - old projects and saved data load as before, no limit hit other callers.**
This lane changes no product code and no data format: `git status --porcelain` is empty
before this report, and the only diff it adds is this file. The gate removes a step only when
zero notes would move; it does not reject or clamp anything, and no caller can legitimately
need a checkpoint for an edit that moves nothing (the checkpoint would capture identical
state).

**ASK: if ALREADY-FIXED, the code (file:line) or the intended contract that shows it.**
`src/core/ControlCommandsScaleEdit.cpp:108-109` (question asked, then gated checkpoint),
`:144-152` (gated `__transaction`), `src/core/ControlNoteShared.cpp:70-78` (the gate),
`include/ControlNoteShared.h:106-112` (the contract, naming `scale.snap_notes` and clusters
new-p14-41 / new-p14-72), and the guarding test `tests/src/core/ControlNoteScaleVerbsTest.cpp:982`.
The fix commit `cc76911448` is an ancestor of HEAD (`ANCESTOR_EXIT=0`).

**ASK (step 4b shape): the patch/apply commands and their exit codes.**
Because the product change predates this lane, the patch held the *reversal* of the existing
fix: `git diff -- src/core/ControlCommandsScaleEdit.cpp > logs/unfix.patch` → `DIFF_EXIT=0`;
applied for the RED run; `git apply -R logs/unfix.patch` → `APPLY_REVERSE_EXIT=0` for the
GREEN run. Both the patch and the four logs are in the run's log folder, and `unfix.patch`
contains exactly the one-line checkpoint swap.

## Other findings

- `ControlNoteEditor` (ctest #922) fails on this box with `a real instrument is available for
  the conversion (devices=[])` (`logs/test-5-controlnoteeditor.log`, EXIT 8). Pre-existing and
  unrelated; it also fails on the unmodified tree.
- `NoteCanvasComplexityGate` (#897) fails with `lizard is not installed` - environment, not code.
- Four note-family test binaries are not built in this tree, so `ctest` reports them
  "Not Run": `ControlNoteExpressionCommandsTest`, `ControlNoteNoOpUndoTest`,
  `NoteCommandTransactionsTest`, `NoteTransformActionsTest` (the last I built and ran
  separately: EXIT 0).
