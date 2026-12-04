FIXED

# Cluster new-p22-44: `note.move` checkpointed even when the position was unchanged

**Verdict: FIXED.** The finding is real: the `note.move` handler took its `MidiClip`
journal checkpoint before it knew whether the tick differed, so a move to the note's
current position pushed a step that undoes nothing, cleared the redo stack and spent the
journal's byte budget on state that was already there. The two siblings in the same file
(`note.resize`, `note.velocity_set`) already gate the checkpoint on a `changed` flag;
`note.move` was the one that did not.

Round 1 fixed the checkpoint. Round 2 closes the case the first submission missed: a no-op
move on a clip whose linked member has drifted still called `ClipLinks::mirrorContent`,
which repaired the member and pushed the mirror's own checkpoint — a no-op that edited
project state and left an undo step. That call is now behind the same `changed` flag, and
`aNoOpMoveDoesNotMirrorDivergentLinkedContent` pins it.

## Evidence (file:line, read this session)

- The defect, before the round-1 fix — `src/core/ControlCommandsNotes.cpp:279`: an
  unconditional `clip->addJournalCheckPoint();` in the `note.move` handler. (The finding
  quotes line 269; the line moved by ten because the note-end limit check above it grew.)
- What a checkpoint costs — `src/core/ProjectJournal.cpp:260-279`
  (`ProjectJournal::addJournalCheckPoint`): it serialises the clip (`jo->saveState`),
  **clears the redo stack** (`m_redoCheckPoints.clear();`, line 271), pushes the step
  (`m_undoCheckPoints.push(step);`, line 275) and charges its bytes to the undo budget
  (`m_retainedBytes += bytes;`, line 276). None of that asks whether anything changed.
- Why the mirror mattered — `src/core/ClipLinks.cpp:240-244` returns early only when every
  member already carries the source's content; with a divergent member it falls through to
  its own `journal->addJournalCheckPoint(toCheckpoint)` (`ClipLinks.cpp:254`) and rewrites
  the members. Called unconditionally from a no-op move, it turned a no-op into a repair
  plus an undo step.
- The dispatcher does not remove a handler's step for a no-op —
  `src/core/ControlRegistry.cpp:322-333` (`changedNothing`): it only reports "changed
  nothing" when `step == 0`.
- The sibling rule the round-1 fix copies — `src/core/ControlCommandsNotes.cpp:379-381`
  (`note.resize`: `const bool changed = requestedLength != previous;` /
  `if (changed) { clip->addJournalCheckPoint(); }`) and `:448-450` (`note.velocity_set`,
  same shape); both also `markProjectEdited(changed)` and return before the `__transaction`
  payload when nothing changed. The same rule is pinned for the other note verbs by
  `tests/src/core/NoteNoOpEditUndoStepTest.cpp` (cluster new-p14-41) and
  `tests/src/core/ControlNoteNoOpUndoTest.cpp` (new-p14-38 / new-p17-19).

## The fix (one product file)

`src/core/ControlCommandsNotes.cpp`, `registerNoteMove`, as committed:

| line | code |
| --- | --- |
| 284 | `const bool changed = position != previousPos;` |
| 285 | `if (changed) { clip->addJournalCheckPoint(); }` |
| 297 | `if (changed && clip->linkId() > 0) { ClipLinks::mirrorContent(clip); }` (round 2; was `if (clip->linkId() > 0)`) |
| 298 | `markProjectEdited(changed);` |
| 315 | `if (!changed) { return ControlResult::success(result); }` before the inverse/`__transaction` block, exactly as `note.resize` (:393) and `note.velocity_set` (:460) do |

Everything else in the handler is untouched: the end-of-song refusal still runs before any
write, `setPos`, `rearrangeAllNotes`, `updateLength` and `dataChanged` still run on every
call, and the reply still carries `clip`, `note`, `previous_id` and `position`. A move that
changes the tick still takes its checkpoint, still mirrors its linked group and still
records its inverse. No command was added or removed, no schema changed, no header changed.

## Regression tests

`tests/src/core/NoteNoOpEditUndoStepTest.cpp` — the file that exists for this rule:

- `aMoveToTheCurrentTickTakesNoUndoStep()` (:301) — no-op move: journal step serial
  unchanged, no transaction recorded, no `__transaction` in the reply, project stays clean,
  notes unchanged.
- `aNoOpMoveDoesNotMirrorDivergentLinkedContent()` (:327) — a linked group with one
  deliberately drifted member (key 72 set on the member's first note, `:339`): a no-op move
  on the source must leave the member's notes alone and push no journal step (`:346-347`).
  This is the round-2 regression the reviewer asked for.
- `aNoOpMoveKeepsTheRedoStack()` (:352) — real move, undo (redo depth 1), then the no-op
  move: redo depth must still be 1 and `control.redo` must still put the move back.
- `aRealMoveStillTakesExactlyOneUndoStep()` (:381) — the positive control: a real move
  takes exactly one undo step (`undoDepth() + 1`) and one `control.undo` restores it. The
  mirror side's positive control is `tests/src/core/ClipLinkTest.cpp:313`, which moves a
  note on a linked clip and asserts the member follows — it passes, so guarding the mirror
  did not break real edits.

Every assertion is about state that is already there when the call returns: no clock, no
sleep, no thread. `topStepSerial()`, `redoDepth()` and `undoDepth()` are the journal's own
seams; `control.transactions` is the registry's; the note lists are read from the clips.

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | `note.move` to a different tick: one step, inverse recorded, one undo restores, linked members follow | `aRealMoveStillTakesExactlyOneUndoStep` + `ClipLinkTest` PASS |
| failure | `note.move` to the current tick: no step, no transaction, clean project | `aMoveToTheCurrentTickTakesNoUndoStep` FAIL before the fix, PASS after |
| linked content | no-op move on a group with a divergent member: no repair, no mirror checkpoint | `aNoOpMoveDoesNotMirrorDivergentLinkedContent` FAIL with the guard reverted (`topStepSerial` 5 vs 3), PASS with it |
| exhaustion | a no-op must not spend the journal's byte budget or evict steps | same no-op test, step serial unchanged; the charge is `ProjectJournal.cpp:276` |
| reconfiguration | redo stack after an undo; a no-op must not clear it | `aNoOpMoveKeepsTheRedoStack` FAIL before the fix (0 vs 1), PASS after |
| audio thread | not reached: the handler is control-surface code (registry dispatch), not `processImpl`/`renderPeriod`; the change adds a `bool` test and removes a call on the command thread | reasoned, local TSan does not run on this box |
| platforms | Qt Test only, no new API, no Qt-6-only call, no platform header | build EXIT=0 (Qt 6.12.0 here; CI's Qt 5.15/MSVC path uses the same C++20 subset) |

## Commands and exits

Round 2 logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-44.r2/logs`.

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target zene NoteNoOpEditUndoStepTest -j4` (baseline at HEAD) | 0 | build-1.log |
| 2 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` — 1/1 test passed | 0 | test-1-green-baseline.log |
| 3 | `git diff 82014dbf3e^ 82014dbf3e -- src/core/ControlCommandsNotes.cpp > qa-mirror.patch` | 0 | qa-mirror.patch |
| 4 | `git apply -R qa-mirror.patch` (revert ONLY the mirror guard) | 0 | — |
| 5 | `cmake --build build --target NoteNoOpEditUndoStepTest -j4` | 0 | build-2-mirror-reverted.log |
| 6 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` — **13 passed, 1 failed**: `aNoOpMoveDoesNotMirrorDivergentLinkedContent`, `topStepSerial` 5 vs 3 at `tests/src/core/NoteNoOpEditUndoStepTest.cpp:346` | 8 | test-2-mirror-red.log |
| 7 | `git apply qa-mirror.patch` (restore the guard) | 0 | — |
| 8 | `git diff 8e48d6bd35..82014dbf3e -- src/core/ControlCommandsNotes.cpp > fix.patch` (both product hunks) | 0 | fix.patch |
| 9 | `git apply -R fix.patch` | 0 | — |
| 10 | `cmake --build build --target NoteNoOpEditUndoStepTest -j4` | 0 | build-3-all-reverted.log |
| 11 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` — **11 passed, 3 failed**: `:318` serial 3 vs 0, `:346` serial 6 vs 4, `:372` redo 0 vs 1 | 8 | test-3-red-all-reverted.log |
| 12 | `git apply fix.patch` | 0 | — |
| 13 | `cmake --build build --target zene NoteNoOpEditUndoStepTest -j4` | 0 | build-4-reapplied.log |
| 14 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` — 1/1 passed | 0 | test-4-green-reapplied.log |
| 15 | `cmake --build build --target zene ControlNoteNoOpUndoTest NoteNoOpEditUndoStepTest NoteEditingCommandsTest NoteCommandTransactionsTest ControlEditCommandsTest ClipLinkTest ReversibilityUndoTest ReversibilityContractTest NoteSelectionIdentityTest -j4` | 0 | build-5-family.log |
| 16 | family `ctest -R '^(ControlNoteNoOpUndoTest\|NoteNoOpEditUndoStepTest\|NoteEditingCommandsTest\|NoteCommandTransactionsTest\|ControlEditCommandsTest\|ClipLinkTest\|ReversibilityUndoTest\|ReversibilityContractTest\|NoteSelectionIdentityTest)$' --output-on-failure` — 9/9 passed (`ClipLinkTest` included) | 0 | test-5-family.log |
| 17 | `python3 …/feature_check.py <worktree>` — every row PASS | 0 | feature-check.log |
| 18 | `git status --short` — empty; `ls -d Testing` — no such directory | 0 | (terminal output, no log) |

The failing output that proves the round-2 regression catches the mirror defect
(`test-2-mirror-red.log`, the guard alone reverted):

```
FAIL!  : NoteNoOpEditUndoStepTest::aNoOpMoveDoesNotMirrorDivergentLinkedContent() Compared values are not the same
   Actual   (journal()->topStepSerial()): 5
   Expected (serial)                    : 3
   Loc: [../../tests/src/core/NoteNoOpEditUndoStepTest.cpp(346)]
Totals: 13 passed, 1 failed, 0 skipped, 0 blacklisted, 2911ms
TEST_EXIT=8
```

Round 1's evidence, kept for the record (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-44.r1/logs`):
the checkpoint gate's RED/GREEN cycle is `test-9-red-reverted.log` (EXIT=8) and
`test-10-green-reapply.log` (EXIT=0); the first RED found a cap-sensitive sibling counter
(`test-1-red.log`, EXIT=8), and `feature-check.log` recorded the first gate run's
`file-length` failure (EXIT=1) that moved the slots to `NoteNoOpEditUndoStepTest.cpp`.

## Definition-of-done notes

- **Verdict REAL.** The unconditional checkpoint is quoted above at
  `src/core/ControlCommandsNotes.cpp:279` (pre-fix) and the unconditional mirror at `:297`
  (pre-round-2); the RED runs measured both on that code.
- **One honest undo step.** A real move still pushes exactly one journal step
  (`undoDepth() + 1`) and one `control.undo` restores it; a no-op now pushes none, and no
  longer triggers the mirror's own checkpoint either. The registry's per-call merge
  (`mergeCheckpointsSince`) is untouched.
- **No collateral damage.** Only the `note.move` handler changed. The end-of-song refusal,
  the follow-up writes and the reply fields are unchanged; a real move still mirrors its
  linked group (`ClipLinkTest` passes); old projects, the save format and every serialised
  attribute are untouched; no limit or check was added, so no caller can be rejected by
  something new. The behaviour that changed is exactly the finding's: a move to the tick the
  note already holds changes nothing — not the note, not its group, not the undo stack.
- **No new command.** Nothing was added to the registry, so the ControlCommandsSnapshot
  canary is untouched.
- **Realtime.** The changed code runs on the command thread, not in `processImpl` /
  `renderPeriod` / a play handle: no allocation, lock, wait or log was added anywhere, and
  the change removes calls rather than adding them.
- **Registration.** No product file was added, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` need no entry; the edited test file is already listed
  in `tests/fork-sources.txt:3013` and `tests/all-sources.txt:3208` (fork-sources and
  all-sources-reproduce gates PASS).
- **Working tree.** `git status --short` is empty and the worktree holds no `Testing/`
  directory; the pre-existing untracked `Testing/` the review named is gone, and nothing
  this run created lives outside `build/` and the log folder.

## Other findings (not fixed here)

- `note.resize` and `note.velocity_set` (the siblings) still call
  `ClipLinks::mirrorContent` unconditionally, so a no-op resize/velocity-set on a group with
  a divergent member still repairs it and pushes the mirror's checkpoint. `note.move` now
  guards that call; the two siblings are outside this finding and were left alone.
- `tests/src/core/ControlNoteNoOpUndoTest.cpp:103-106` `transactionCount()` reads
  `control.transactions`'s `count`, which is bounded (`MaxTransactionRecords`), so the count
  stops growing once the record is full. The file's last positive control
  (`transactionCount() == before + 1`) is therefore cap-sensitive: it failed in round 1's
  first RED run once the new tests added enough records, and passed again after they moved
  out. `count + evicted` (both are reported) would be cap-proof.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit
codes).** Two proofs, both logged in round 2. (a) The whole product change:
`git diff 8e48d6bd35..82014dbf3e -- src/core/ControlCommandsNotes.cpp > fix.patch` (EXIT=0),
`git apply -R fix.patch` (EXIT=0), `cmake --build build --target NoteNoOpEditUndoStepTest
-j4` (EXIT=0, build-3-all-reverted.log), `ctest -R '^NoteNoOpEditUndoStepTest$'
--output-on-failure` → **TEST_EXIT=8**, 11 passed / 3 failed, all three regression slots
(`test-3-red-all-reverted.log`); `git apply fix.patch` (EXIT=0), rebuild (EXIT=0,
build-4-reapplied.log), same ctest → **TEST_EXIT=0**, 1/1 passed
(`test-4-green-reapplied.log`). (b) The round-2 guard alone:
`git diff 82014dbf3e^ 82014dbf3e -- src/core/ControlCommandsNotes.cpp > qa-mirror.patch`
(EXIT=0), `git apply -R qa-mirror.patch` (EXIT=0), rebuild (EXIT=0,
build-2-mirror-reverted.log), ctest → **TEST_EXIT=8**, 13 passed / 1 failed, exactly
`aNoOpMoveDoesNotMirrorDivergentLinkedContent` (`test-2-mirror-red.log`); `git apply
qa-mirror.patch` (EXIT=0).

**ASK: the test is deterministic — name the seam.** The assertions read the engine's own
in-memory counters, all of which change only as a direct result of the calls the test makes:
`ProjectJournal::topStepSerial()` (one increment per checkpoint pushed),
`ProjectJournal::redoDepth()` (1 after `control.undo`, cleared only by a checkpoint),
`ProjectJournal::undoDepth()`, the `control.transactions` record count, `Song::isModified()`,
and the clips' note rows via `shape()`. The divergent-member case is made, not timed: the
test mutates one member's note key directly (`:339`) and compares the member's rows before
and after the no-op. No clock is read, nothing sleeps, no thread or process is started; the
undo-coalescing window is not exercised (no test depends on two same-command-same-target
calls being grouped), and the RED/GREEN runs show the expected outcomes with the default
window.

**ASK: the fix is at the cause and complete — every caller and sibling checked.** The cause
is the handler's own unconditional `clip->addJournalCheckPoint()` (and, in the same handler,
the unconditional group mirror). Both are now behind `changed`, which is where the two
siblings gate theirs: `note.resize` (`:379-381`, `:393`), `note.velocity_set` (`:448-450`,
`:460`), and the note transform verbs already covered by `NoteNoOpEditUndoStepTest` and
`ControlNoteNoOpUndoTest` (`note.scale`, `note.transform_where`, `note.slide_set`,
`note.transpose`, `note.velocity_offset`, `note.velocity_scale`). Callers of `note.move`: the
registry dispatch, the "Move..." menu action (`src/gui/CommandLists.cpp:321`) and the
multi-note `note.edit` family (`src/core/ControlCommandsNoteEdit.cpp`), whose nested
`note.move` calls merge into its outer step — a nested no-op now contributes neither a
checkpoint nor a mirror. The reversibility contract row
(`src/core/ControlReversibilityTableLive.cpp:208`) still describes a real move, which still
takes its checkpoint and records its inverse. No other path into this handler exists.

**ASK: no collateral damage.** No save format, serialised attribute or model getter/setter
was touched; `Note::setPos` is unchanged, so every saved project and every undo step recorded
before this change restores to the same state (`no-upstream-regression` and
`all-sources-reproduce` PASS). No limit or check was added — the end-of-song refusal that was
already there still runs before any write and still fires for a real move. A real move still
mirrors its linked group: `ClipLinkTest.cpp:313` moves a note on a linked clip and asserts
the member follows, and it passes in the family run (`test-5-family.log`, 9/9). The only
behaviour that changed is the finding's: a move to the tick the note already holds no longer
takes an undo step, clears the redo stack, records a transaction or rewrites its linked
group.

**ASK: ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. The
pre-fix code is quoted above (`src/core/ControlCommandsNotes.cpp:279` before round 1, `:297`
before round 2) and both RED runs measured the defects on it.

**ASK: sibling commands in the changed file — `roll.get_state`.** `roll.get_state`
(`registerRollGetState`, same file) is the only non-mutating command there: it declares no
`cmd.mutating = true`, takes no checkpoint and has no inverse, so there is nothing to gate
and it is unaffected. The file's other two mutating commands are consistent by construction:
`note.add` and `note.remove` always change the note list, so their unconditional checkpoint
is correct, and `note.resize` / `note.velocity_set` already use the gate this fix copies (the
mirror divergence their no-ops still have is listed under Other findings).

**ASK: `submit_check.py`.** Run after the report commit; its output and exit code are in
`submit-check.log` in this round's log folder.
