FIXED

# cluster new-p20-71 — Linked note edits checkpoint only the edited clip

Branch `bugs/qwen-new-p20-71`, base `050/m0-train-62` (merge-base `8e48d6bd35`).

## Verdict: REAL

`MidiClip::reverseNotes()`, `MidiClip::splitNotes()` and `MidiClip::splitNotesAlongLine()` (and the
sibling `MidiClip::clear()`, same shape in the same file) recorded a journal checkpoint of the
EDITED CLIP, then called `notesChanged()`, which mirrors the new note list onto every linked peer
through `ClipLinks::mirrorContent()`. The mirror takes a checkpoint of its own for the members it
writes, so one note gesture left TWO journal steps, and one Ctrl+Z restored only the peers - the
group came back with the edited clip ahead of its peers.

Code, at the base commit `8e48d6bd35` (line numbers are `git show 8e48d6bd35:src/tracks/MidiClip.cpp`):

- `src/tracks/MidiClip.cpp:322-339` `reverseNotes()` - single-object `addJournalCheckPoint()` at
  `:326`, then `notesChanged()` at `:338`.
- `src/tracks/MidiClip.cpp:344-371` `splitNotes()` - `addJournalCheckPoint()` at `:348`, then
  `notesChanged()` at `:370`.
- `src/tracks/MidiClip.cpp:374-421` `splitNotesAlongLine()` - `addJournalCheckPoint()` at `:381`,
  then `notesChanged()` at `:420`.
- `src/tracks/MidiClip.cpp:611-615` `clear()` - `addJournalCheckPoint()` at `:613`, then
  `clearNotes()` (which ends in `notesChanged()`).
- `src/tracks/MidiClip.cpp:183-187` `notesChanged()`:
  `if (linkId() > 0) { ClipLinks::mirrorContent(this); }` - the propagation.
- `src/core/ClipLinks.cpp:246-254` `mirrorContent()`: "ONE checkpoint covering every member that is
  about to be written" - `journal->addJournalCheckPoint(toCheckpoint)` at `:254`. That is a SECOND
  step when the caller already pushed one.
- `src/core/ProjectJournal.cpp:136-141` `undo()` pops (`m_undoCheckPoints.pop()`) exactly ONE step,
  so two steps cost two Ctrl+Z presses.

The contract it violates is written down in this repo: `docs/LINKED-CLIPS.md:190-191` -
"4. **One edit is one undo step.** Control commands, arranger edits and note gestures checkpoint the
source and every member written as one step." The finding's own fix line ("Checkpoint the whole link
group in one journal step before mirroring the edit") is exactly that contract.

Measured before the fix (`logs/test-1-red.log`): with a two-member group, `reverseNotes` moved
`undoDepth` 8 -> 9 where the contract allows one step (7 -> 8); `splitNotesAlongLine` moved it 7 -> 10
(every `addNote`/`removeNote` in the loop re-stales the peers and each mirror push is another step);
and after ONE undo the edited clip still carried the reversed notes while its peer was back to the
old ones.

## The fix (at the cause)

`src/tracks/MidiClip.cpp` (the file the finding names): one helper pair in an anonymous namespace and
its four call sites.

- `checkpointLinkedNoteEdit(MidiClip*)` captures the clip TOGETHER with every peer
  `ClipLinks::contentMembersOf()` names, in ONE `ProjectJournal::addJournalCheckPoint(QVector<...>)`,
  before the first write. It returns the serial of the newest step before that capture and the
  eviction floor it took, or a negative serial when there is no journal / journalling is off.
- `foldNoteEditStep(QPair<qint64, quint64>)` calls `ProjectJournal::mergeCheckpointsSince(serial)`
  after `notesChanged()`, folding the mirror's own capture(s) into the step the note tool opened,
  and then releases the eviction hold. A SERIAL and not a depth: `include/ProjectJournal.h:224-227`
  documents that an index taken before the work goes stale when an undo bound evicts steps under it;
  the hold is what keeps that window intact under a one-step cap (Round 2 below).
- `reverseNotes()`, `splitNotes()`, `splitNotesAlongLine()`, `clear()`: `addJournalCheckPoint()` ->
  `const auto step = checkpointLinkedNoteEdit(this);` and `foldNoteEditStep(step)` after the
  notes have changed.

Why not only "capture the peers": `mergeCheckpointsSince` is still needed because the mirror pushes
its own checkpoint on every stale peer, and a tool that adds several notes (both splits) re-stales
the peers on each pass. Why the peers are captured as CLIPS and not as tracks (the arranger's
`ClipLinks::checkpointGroupTracks`): a clip checkpoint restores the notes in place, so the piano
roll's `m_midiClip` and its NoteView pointers stay valid, which is what the note tools' own undo has
always relied on.

Unaffected by construction: an unlinked clip has no peers, so the capture is the same single clip as
before and `mergeCheckpointsSince` finds one step and does nothing (`ProjectJournal.cpp:430-437`, a
one-step window returns). Nothing on the save path changes: no serialised field was added or read,
so old projects load exactly as before. No control command was added or changed (the
ControlCommandsSnapshot canary moves for nothing here). Nothing in this diff is reached from the
audio thread: the four entry points are reached from the piano roll only
(`src/gui/editors/PianoRoll.cpp:813` reverseNotes, `:2432` splitNotesAlongLine; `splitNotes` and
`clear` have no caller in the tree at all), and `include/ProjectJournal.h:80-81` states the journal
is GUI/agent-side only.

## Round 2 — the eviction fix (reviewer's blocking point)

The round-1 submission was sent back: "with a one-step undo limit, or a two-step limit for a knife
edit, intermediate checkpoints evict the original group snapshot before the merge, so undo leaves the
edited source unchanged." That is correct, and here is why. `ProjectJournal::trimUndoStack()`
(`src/core/ProjectJournalBounds.cpp:212-228`) enforces the count and byte caps at EVERY push, FIFO.
With `setMaxUndoStates(1)`, the group capture was pushed (one step), then the mirror's own checkpoint
pushed a second step and the bound evicted the OLDEST one - the group capture. The merge then folded
a window that no longer held the edited clip, so the surviving step restored the peers only and the
edited clip kept its new notes.

The correction (commit `b795f26778` on this branch) defers the bounds instead of race-tracking them:

- `checkpointLinkedNoteEdit()` (current `src/tracks/MidiClip.cpp:341-356`) takes
  `ProjectJournal::holdEvictionAfter(topStepSerial())` BEFORE the capture, so no bound evicts a step
  pushed after the hold - the group capture and every mirror capture that follows stay on the stack
  however small the configured limit is (`ProjectJournalBounds.cpp:95-101`).
- `foldNoteEditStep()` (current `src/tracks/MidiClip.cpp:358-364`) merges the window and THEN calls
  `ProjectJournal::releaseEvictionHold(previousFloor)`, which re-applies the count and byte caps to
  the settled stack (`ProjectJournalBounds.cpp:103-111`). So the limits are enforced exactly as
  before, one call later, on one step instead of three.
- Holds nest and the lowest floor wins (`ProjectJournalBounds.cpp:98`), so a control command's own
  hold (`ControlRegistry::runHandler`) is untouched, and `releaseEvictionHold` restores the previous
  floor rather than clearing it.
- No leak: the four note tools have no `return` between the capture and the fold (`reverseNotes`
  `:370-391`, `splitNotes` `:393-421`, `splitNotesAlongLine` `:424-472`, `clear` `:662-667`), so every
  hold is released on the same call; with no journal or journalling off the helper returns
  `{-1, 0}` and takes no hold at all.

Two cases cover the reviewer's two shapes (`tests/src/core/MidiClipLinkedNoteToolsUndoTest.cpp`):
`aSingleUndoSlotPreservesTheWholeGroup()` (one-step stack, Reverse Notes) and
`aTwoSlotUndoStackPreservesKnifeEdit()` (two-step stack, the knife's line split, which pushes one
mirror checkpoint per added and removed note). Both fail on the round-1 product code and pass with
the hold - measured below, including the isolating run that reverts ONLY the hold.

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal (reverse) | 2-member group, Reverse Notes on one member: one step, one undo returns both | `reversingALinkedClipsNotesUndoesTheWholeGroupInOneStep` |
| normal (split) | Split notes at a tick: one step, one undo returns both | `splittingALinkedClipsNotesUndoesTheWholeGroupInOneStep` |
| normal (line split) | Split along a line (2 notes out, 1 back on undo) | `splittingALinkedClipsNotesAlongALineUndoesTheWholeGroupInOneStep` |
| sibling | `MidiClip::clear()` on a linked clip: one step over the group | `clearingALinkedClipsNotesUndoesTheWholeGroupInOneStep` |
| group of one | an unlinked clip still records exactly ONE step and undoes | `reversingAnUnlinkedClipsNotesIsStillOneStep` |
| exhaustion (2-step cap) | undo stack capped at 2 steps: the group edit is still one step and one undo returns both | `aCappedUndoStackStillFoldsTheGroupEditIntoOneStep` |
| exhaustion (1-step cap) | the tightest stack still keeps the group capture until the merge | `aSingleUndoSlotPreservesTheWholeGroup` |
| exhaustion (knife, 2-step cap) | a multi-checkpoint knife edit under a 2-step stack | `aTwoSlotUndoStackPreservesKnifeEdit` |
| failure / no-op | empty note list, and a horizontal split line, record no step at all | `editingNothingRecordsNoStep` |
| reconfiguration | unlinked clip (above); every scene is rebuilt per case from `clearProject()` with the declared undo bound restored in `init()` | all cases |
| audio thread | not applicable by construction - none of the four entry points is callable from the render path (see above); the journal is GUI/agent-side (`include/ProjectJournal.h:80-81`) | - |
| platform | C++20 only, no platform API, no Qt-6-only call added; the test reads the model and the journal directly, so it builds and runs headless on every hosted platform | whole file |

Determinism: no timers, sleeps, threads or wall-clock values. Every scene is built through the
control surface, the note tools are called directly on the engine objects the piano roll holds, and
the undo is `ProjectJournal::undo()` - the same stack Ctrl+Z and `control.undo` unwind.

## Commands and exit codes

The round-1 block below is the original red/green proof and its logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-71.r1/logs/`. Every command in
"Round 2 - the eviction correction" was run in this session and logged under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-71.r2/logs/`.

RED (test added, product code unchanged):

```
cmake --build build --target zene -j4 > logs/build-2-regenerate.log 2>&1    # BUILD_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-3-red.log 2>&1   # TESTBUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-1-red.log 2>&1
                                                                            # CTEST_EXIT=8, 4 passed 5 failed
```

GREEN:

```
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-4-green.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-2-green.log 2>&1
                                                                            # CTEST_EXIT=0, 100% tests passed out of 1
```

Family (every linked-clip and note/undo test that links the changed object), rebuilt first:

```
cmake --build build --target zene ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest \
  LinkedClipGroupEditsTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest \
  MidiClipControllersLoadTest MidiClipStepMenuTest MidiClipLinkedNoteToolsUndoTest \
  NoteNoOpEditUndoStepTest NoteToolsTest NoteEditingCommandsTest NoteCommandTransactionsTest \
  NoteToolsValidationTest NoteTransformActionsTest NoteTransformTest NoteCurvesAcrossTest \
  NoteMelodyTest NoteSelectionIdentityTest NoteGridTest NoteEditorTest NoteEditRangeTest \
  NoteStartAllocationTest PianoRollUndoKeyTest ControlNoteNoOpUndoTest \
  UpgradeExtendedNoteRangeTest SlideNotesTest -j4 > logs/build-7-family.log 2>&1   # BUILD_EXIT=0
cd build/tests && ctest -R '<those 27 names>' --output-on-failure > logs/test-3-family.log 2>&1
                                                                            # CTEST_EXIT=0, 100% tests passed out of 27
```

Step 4b - the test proves the fix (product file only in the patch: `src/tracks/MidiClip.cpp`):

```
git diff -- src/tracks/MidiClip.cpp > logs/fix.patch                        # DIFF_EXIT=0
git apply -R logs/fix.patch                                                 # REVERSE_APPLY_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-8-reversed.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-4-red-reversed.log 2>&1
                                                                            # CTEST_EXIT=8  (FAILS without the fix)
git apply logs/fix.patch                                                    # REAPPLY_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-9-restored.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-5-green-restored.log 2>&1
                                                                            # CTEST_EXIT=0  (PASSES with it)
```

The reversed run's failure (`logs/test-4-red-reversed.log`) is the defect itself:
`reversingALinkedClipsNotesUndoesTheWholeGroupInOneStep()` - actual `undoDepth()` 9, expected
`depth + 1` = 8; the same +2 shape for the two split tools and `clear()`; and the capped-stack case
left `noteListOf(a)` at `"64@0:24;60@60:12"` after one undo where `"60@0:12;64@48:24"` was required.

### Round 2 - the eviction correction, re-proved on this tree

Every command below was run in this session; the logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-71.r2/logs/`, and the product fix is committed
now, so the patch is taken against the branch's base (`8e48d6bd35`).

```
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-1-green.log 2>&1   # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-1-green.log 2>&1
                                                                          # CTEST_EXIT=0 (all 9 cases)
git diff 8e48d6bd35 -- src/tracks/MidiClip.cpp > logs/fix.patch           # DIFF_EXIT=0
git apply -R logs/fix.patch                                               # REVERSE_APPLY_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-2-reversed.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-2-red-reversed.log 2>&1
                                                                          # CTEST_EXIT=8: 4 passed, 7 failed
git apply logs/fix.patch                                                  # REAPPLY_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-3-restored.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-3-green-restored.log 2>&1
                                                                          # CTEST_EXIT=0
```

The seven red cases include both shapes the review named:
`aSingleUndoSlotPreservesTheWholeGroup()` (`"64@0:24;60@60:12"` where `"60@0:12;64@48:24"` was
required - the edited source did not revert) and `aTwoSlotUndoStackPreservesKnifeEdit()`
(`"62@0:36;62@36:60"` where `"62@0:96"` was required).

Isolating the eviction correction - the round-1 product file (`3359b8ed77`) and nothing else, so only
the hold is missing:

```
git show 3359b8ed77:src/tracks/MidiClip.cpp > src/tracks/MidiClip.cpp     # WRITE_EXIT=0
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-4-without-hold.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-4-without-hold.log 2>&1
                                                                          # CTEST_EXIT=8: 9 passed, 2 failed
git show HEAD:src/tracks/MidiClip.cpp > src/tracks/MidiClip.cpp           # RESTORE_EXIT=0, status clean
cmake --build build --target MidiClipLinkedNoteToolsUndoTest -j4 > logs/build-5-restored.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R MidiClipLinkedNoteToolsUndoTest --output-on-failure > logs/test-5-green-hold.log 2>&1
                                                                          # CTEST_EXIT=0
```

`logs/test-4-without-hold.log` fails on exactly `aSingleUndoSlotPreservesTheWholeGroup` and
`aTwoSlotUndoStackPreservesKnifeEdit` - the eviction defect, isolated - and passes every other case.

Family, rebuilt with the correction:

```
cmake --build build --target zene ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest \
  LinkedClipGroupEditsTest MidiClipLinkedEditTest MidiClipLinkedTransposeTest \
  MidiClipControllersLoadTest MidiClipStepMenuTest MidiClipLinkedNoteToolsUndoTest \
  NoteNoOpEditUndoStepTest NoteToolsTest NoteEditingCommandsTest NoteCommandTransactionsTest \
  NoteToolsValidationTest NoteTransformActionsTest NoteTransformTest NoteCurvesAcrossTest \
  NoteMelodyTest NoteSelectionIdentityTest NoteGridTest NoteEditorTest NoteEditRangeTest \
  NoteStartAllocationTest PianoRollUndoKeyTest ControlNoteNoOpUndoTest \
  UpgradeExtendedNoteRangeTest SlideNotesTest -j4 > logs/build-6-family.log 2>&1   # BUILD_EXIT=0
cd build/tests && ctest -R '<those 27 names>' --output-on-failure > logs/test-6-family.log 2>&1
                                                                          # CTEST_EXIT=0, 100% tests passed out of 27
```

Registration: `tests/fork-sources.txt` (new test source and this report),
`tests/all-sources.txt` (whole-tree scope, in C order), `tests/upstream-modifications.txt`
(`src/tracks/MidiClip.cpp`, inherited, and `tests/CMakeLists.txt`), `tests/CMakeLists.txt`
(the target).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 2, this tree: `git diff 8e48d6bd35 -- src/tracks/MidiClip.cpp` -> `git apply -R` ->
  `ctest -R MidiClipLinkedNoteToolsUndoTest` EXIT=8 (`r2/logs/test-2-red-reversed.log`, 4 passed /
  7 failed, including both cases the review named); `git apply logs/fix.patch` -> the same command
  EXIT=0 (`r2/logs/test-3-green-restored.log`). Isolating the eviction hold alone (round-1 product
  file, nothing else) fails exactly the two cap cases: 9 passed / 2 failed, EXIT=8
  (`r2/logs/test-4-without-hold.log`), and passes once restored (`r2/logs/test-5-green-hold.log`,
  EXIT=0). The round-1 red run was EXIT=8 as well (`r1/logs/test-1-red.log`).
- **The review's blocking point: the group capture survives the smallest undo limit.** The hold is
  taken on the serial of the step BELOW the capture, so `trimUndoStack`'s FIFO loop stops at the
  group capture however small the cap is (`ProjectJournalBounds.cpp:212-228`); the merge runs with
  the whole window still on the stack; `releaseEvictionHold` then applies the configured count and
  byte limits to the settled one-step stack. Covered by `aSingleUndoSlotPreservesTheWholeGroup`
  (cap 1) and `aTwoSlotUndoStackPreservesKnifeEdit` (cap 2, multi-checkpoint knife edit); both fail
  on the round-1 code and pass now.
- **The test is deterministic.** No wall-clock timing, sleeps, threads or random values: the scenes
  are built through `ControlRegistry` (track/clip/link), the notes are added through
  `MidiClip::addNote`, the tools are called with explicit ticks, and the undo is the engine's own
  `ProjectJournal::undo()`. The only external state is the undo bound: `init()` restores it to
  `ProjectJournal::MAX_UNDO_STATES` for every case, and the capped cases set it explicitly through
  the journal's public `setMaxUndoStates(1)` / `setMaxUndoStates(2)` - an injected limit, not a
  race or a wait.
- **The fix is at the cause and complete.** Every caller of the four changed functions was checked.
  `MidiClip::reverseNotes` is called from `src/gui/editors/PianoRoll.cpp:813` (the note-tools
  "Reverse Notes" action), and `MidiClip::splitNotesAlongLine` from
  `src/gui/editors/PianoRoll.cpp:2432` (the knife's release); both go through the same helper, so
  the piano roll's gestures get the whole group in one step. `MidiClip::splitNotes` (`:392`) and
  `MidiClip::clear` (`:661`) have no caller in the tree today (upstream API the finding names) and
  are driven directly by the test. The sibling `MidiClip::clear()` in the same file is fixed with the
  same helper and has its own case. `ClipLinks::mirrorContent` is unchanged: it keeps taking its own
  checkpoint for every caller that does NOT open a step (the "one member edited" cases the command
  surface drives), and the note tools now fold that capture into their own step. Siblings NOT changed
  and why: `PianoRoll::fitNoteLengths` and `PianoRoll::constrainNoteLengths` carry the same two-step
  shape but are a different file and a different checkpoint site - see "Other findings"; changing
  them here would be an unrequested change to `src/gui`.
- **No collateral damage.** No serialised field was added or read, so old projects load exactly as
  before; an unlinked clip records the same single checkpoint as before (`reversingAnUnlinkedClipsNotesIsStillOneStep`);
  no limit or check was added, so no other caller can be newly refused. The family run
  (`logs/test-3-family.log`, 27/27 pass) covers the note, link and undo commands that share these
  objects.
- **Undo stays one honest step.** The step is opened before the first write and holds the earliest
  capture of the edited clip and of every peer; one undo restores the whole group, and a redo
  replays the same step (the arranger's sibling test `MidiClipLinkedTransposeTest` still passes).
  No command was added, so no reversibility class changed.
- **Nothing new runs on the audio thread.** The four functions are UI-side note tools (piano roll
  only) and the journal is documented as GUI/agent-side only (`include/ProjectJournal.h:80-81`); no
  allocation, lock, wait, I/O or signal was added to any render path, and no render-path function is
  in the diff.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract that shows it.** Not
  applicable - the verdict is REAL/FIXED, and the file:line evidence for REAL is in `## Verdict`
  above (`src/tracks/MidiClip.cpp:326/348/381/613` at the base, `src/core/ClipLinks.cpp:254`, the
  one-step undo at `src/core/ProjectJournal.cpp:141`, and the written contract at
  `docs/LINKED-CLIPS.md:190-191`).
- **Completion check.** `python3 .../submit_check.py <worktree> new-p20-71` - `SUBMIT_EXIT=0`,
  `RESULT: PASS - submit`, every mechanical item PASS (`logs/submit-1.log`).

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # GATES_EXIT=0
feature-check kads-new-p20-71 (base 8e48d6bd3, 7 changed files; logs in .../logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Round 2 (this session, after the eviction correction and the report update; same result):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # GATES_EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
        no-tautology / doc-figures   (all exit 0)
  PASS  complexity, file-length      (no new item in your files)
RESULT: PASS
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-71  # SUBMIT_EXIT=0
  every mechanical item PASS; RESULT: PASS - submit
```

Full output: `new-p20-71.r1/logs/gates-1-feature-check.log` (round 1) and
`new-p20-71.r2/logs/gates-1-feature-check.log` + `submit-1.log` (round 2); the per-gate logs are in
`<run>/logs/feature-check/`.

## Other findings

- `src/gui/editors/PianoRoll.cpp:727` (`PianoRoll::fitNoteLengths`, checkpoint at `:730`) and
  `src/gui/editors/PianoRoll.cpp:783` (`PianoRoll::constrainNoteLengths`, checkpoint at `:786`) have
  the same two-step shape as this finding: `m_midiClip->addJournalCheckPoint()` on the edited clip,
  then `m_midiClip->notesChanged()` mirrors onto the peers (their own checkpoint). On a linked clip
  one Fit/Constrain gesture from the note tools costs two undo steps for the same reason. Not fixed
  here: they are a different file and entry point from the finding, and they did not change.
- `MidiClip::cloneSteps()` (`src/tracks/MidiClip.cpp:678`) and `removeSteps()` (`:702`) mutate the
  note list and call `notesChanged()` with no checkpoint of their own; on a linked clip the mirror
  records the peer state but the source clip's prior state is never captured by that gesture. Also
  outside this finding's three functions.
