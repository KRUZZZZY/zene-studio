FIXED

QA follow-up: a no-op move now also avoids mirroring divergent linked clips;
the original description below predates that guard. The linked-clip regression
in `NoteNoOpEditUndoStepTest` covers this case.

# Cluster new-p22-44: `note.move` checkpointed even when the position was unchanged

**Verdict: FIXED.** The finding is real and it is exactly what it says: the `note.move`
handler took its `MidiClip` journal checkpoint before it knew whether the tick differed,
so a move to the note's current position pushed a step that undoes nothing, cleared the
redo stack and spent the journal's byte budget on state that was already there. The two
sibling commands in the same file (`note.resize`, `note.velocity_set`) already gate the
checkpoint on a `changed` flag; `note.move` was the one that did not. The fix is that
same gate, in that same shape, at the cause.

## Evidence (file:line, read this session)

- The defect, before the fix — `src/core/ControlCommandsNotes.cpp:279`:
  `clip->addJournalCheckPoint();` inside the `note.move` handler, unconditional. (The
  finding quotes line 269; the line moved by ten because the note-end limit check above
  it grew.)
- What a checkpoint costs — `src/core/ProjectJournal.cpp:260-279`
  (`ProjectJournal::addJournalCheckPoint`): it serialises the clip (`jo->saveState`),
  **clears the redo stack** (`m_redoCheckPoints.clear();`, line 271), pushes the step
  (`m_undoCheckPoints.push(step);`, line 275) and charges its bytes to the undo budget
  (`m_retainedBytes += bytes;`, line 276). None of that asks whether anything changed.
- The dispatcher does not undo the handler's own step for a no-op —
  `src/core/ControlRegistry.cpp:322-333` (`changedNothing`): it only reports "changed
  nothing" when `step == 0`, so a handler that pushed a step keeps it.
- The sibling rule the fix copies — `src/core/ControlCommandsNotes.cpp:379-381`
  (`note.resize`: `const bool changed = requestedLength != previous;` /
  `if (changed) { clip->addJournalCheckPoint(); }`) and `:448-450` (`note.velocity_set`,
  same shape); both also `markProjectEdited(changed)` and return early, before the
  `__transaction` payload, when nothing changed. The same rule is pinned for the other
  note verbs by `tests/src/core/NoteNoOpEditUndoStepTest.cpp` (cluster new-p14-41) and
  `tests/src/core/ControlNoteNoOpUndoTest.cpp` (new-p14-38 / new-p17-19).

## The fix (one file, product code)

`src/core/ControlCommandsNotes.cpp`, `registerNoteMove`:

| line | after the fix |
| --- | --- |
| 284 | `const bool changed = position != previousPos;` |
| 285 | `if (changed) { clip->addJournalCheckPoint(); }` |
| 298 | `markProjectEdited(changed);` (was `markProjectEdited(position != previousPos)`) |
| 315 | `if (!changed) { return ControlResult::success(result); }` before the inverse/`__transaction` block, exactly as `note.resize` (:393) and `note.velocity_set` (:460) do |

Everything else in the handler is untouched: the end-of-song refusal still runs before any
write, `setPos`, `rearrangeAllNotes`, `updateLength`, `dataChanged` and the linked-clip
mirror still run on every call (as they do for a no-op resize), and the reply still carries
`clip`, `note`, `previous_id` and `position`. A move that changes the tick still takes its
checkpoint and still records its inverse. No command was added or removed, no schema
changed, no header changed, so no other target needed rebuilding for an interface change.

## Regression test

`tests/src/core/NoteNoOpEditUndoStepTest.cpp` — three slots added to the file that exists
for exactly this rule:

- `aMoveToTheCurrentTickTakesNoUndoStep()` (:301) — no-op move: journal step serial
  unchanged, no transaction recorded, no `__transaction` in the reply, project stays clean,
  notes unchanged.
- `aNoOpMoveKeepsTheRedoStack()` (:329) — real move, undo (redo depth 1), then the no-op
  move: redo depth must still be 1 and `control.redo` must still put the move back.
- `aRealMoveStillTakesExactlyOneUndoStep()` (:358) — the positive control: a real move
  takes exactly one undo step (`undoDepth() + 1`) and one `control.undo` restores it.

Every assertion is about state that is already there when the call returns: no clock, no
sleep, no thread. `topStepSerial()`/`redoDepth()`/`undoDepth()` are the journal's own
seams; `control.transactions` is the registry's.

The first attempt put the same three slots in `tests/src/core/ControlNoteNoOpUndoTest.cpp`;
`file-length` failed it (`NEW: new file over 500 lines: ...
ControlNoteNoOpUndoTest.cpp (541)`), so the slots moved to the sibling file, whose subject
is the same rule. That file is back to its committed state (no edit from this cluster).

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | `note.move` to a different tick: one step, inverse recorded, one undo restores | `aRealMoveStillTakesExactlyOneUndoStep` PASS (both with and without the fix) |
| failure | `note.move` to the current tick: no step, no transaction, clean project | `aMoveToTheCurrentTickTakesNoUndoStep` FAIL before the fix, PASS after |
| exhaustion | a no-op must not spend the journal's byte budget or evict older steps | same test, `topStepSerial()` unchanged; the checkpoint's `m_retainedBytes` charge is at `ProjectJournal.cpp:276` |
| reconfiguration | redo stack after an undo; a no-op must not clear it | `aNoOpMoveKeepsTheRedoStack` FAIL before the fix (0 vs 1), PASS after |
| audio thread | not reached: the handler is control-surface code (registry dispatch), not `processImpl`/`renderPeriod`; the change adds a `bool` and removes a call on the command thread | reasoned, local TSan does not run on this box |
| platforms | Qt Test only, no new API, no Qt-6-only call, no platform header; builds with the target's existing flags | build EXIT=0 (Qt 6.12.0 here; CI's Qt 5.15/MSVC path uses the same C++20 subset) |

## Commands and exits (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-44.r1/logs`)

| # | command | exit | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ControlNoteNoOpUndoTest -j4` | 0 | build-1.log |
| 2 | `ctest -R '^ControlNoteNoOpUndoTest$' --output-on-failure` (first RED; also caught a capped-count helper) | 8 | test-1-red.log |
| 3 | `cmake --build build --target ControlNoteNoOpUndoTest -j4` | 0 | build-2.log |
| 4 | `ctest -R '^ControlNoteNoOpUndoTest$' --output-on-failure` (RED, exactly the 2 new no-op tests) | 8 | test-2-red.log |
| 5 | `cmake --build build --target zene ControlNoteNoOpUndoTest -j4` (fix applied) | 0 | build-3.log |
| 6 | `ctest -R '^ControlNoteNoOpUndoTest$' --output-on-failure` (GREEN) | 0 | test-3-green.log |
| 7 | `cmake --build build --target zene NoteNoOpEditUndoStepTest NoteEditingCommandsTest NoteCommandTransactionsTest ControlEditCommandsTest ClipLinkTest ReversibilityUndoTest ReversibilityContractTest NoteSelectionIdentityTest -j4` | 0 | build-4-family.log |
| 8 | `ctest -R '^(ControlNoteNoOpUndoTest\|NoteNoOpEditUndoStepTest\|NoteEditingCommandsTest\|NoteCommandTransactionsTest\|ControlEditCommandsTest\|ClipLinkTest\|ReversibilityUndoTest\|ReversibilityContractTest\|NoteSelectionIdentityTest)$' --output-on-failure` — 9/9 passed | 0 | test-4-family.log |
| 9 | `git diff -- src/core/ControlCommandsNotes.cpp > …/fix.patch` | 0 | (fix.patch, 38 lines) |
| 10 | `git apply -R …/fix.patch` | 0 | — |
| 11 | `cmake --build build --target zene ControlNoteNoOpUndoTest -j4` | 0 | build-5-revert.log |
| 12 | `ctest -R '^ControlNoteNoOpUndoTest$' --output-on-failure` (RED with the fix reverted) | 8 | test-5-red-reverted.log |
| 13 | `git apply …/fix.patch` | 0 | — |
| 14 | `cmake --build build --target zene ControlNoteNoOpUndoTest -j4` | 0 | build-6-reapply.log |
| 15 | `ctest -R '^ControlNoteNoOpUndoTest$' --output-on-failure` (GREEN again) | 0 | test-6-green-reapply.log |
| 16 | `python3 …/feature_check.py <worktree>` — first run, `file-length` FAIL on the test file's own 500-line ratchet | 1 | feature-check.log |

The test then moved to `NoteNoOpEditUndoStepTest.cpp`, and the proof was re-run there:

| # | command | exit | log |
| --- | --- | --- | --- |
| 17 | `cmake --build build --target zene NoteNoOpEditUndoStepTest -j4` | 0 | build-7-moved.log |
| 18 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` (one positive-control assertion used the wrong seam, fixed) | 8 | test-7-green-moved.log |
| 19 | `cmake --build build --target NoteNoOpEditUndoStepTest -j4` + `ctest -R '^NoteNoOpEditUndoStepTest$'` (GREEN, final test) | 0 / 0 | build-8-fixedpos.log, test-8-green-moved.log |
| 20 | `git diff -- src/core/ControlCommandsNotes.cpp > …/fix.patch` then `git apply -R …/fix.patch` | 0 / 0 | — |
| 21 | `cmake --build build --target zene NoteNoOpEditUndoStepTest -j4` | 0 | build-9-revert.log |
| 22 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` (RED: 2 failed, exactly the new no-op tests) | 8 | test-9-red-reverted.log |
| 23 | `git apply …/fix.patch` | 0 | — |
| 24 | `cmake --build build --target zene NoteNoOpEditUndoStepTest -j4` | 0 | build-10-reapply.log |
| 25 | `ctest -R '^NoteNoOpEditUndoStepTest$' --output-on-failure` (GREEN) | 0 | test-10-green-reapply.log |
| 26 | `cmake --build build --target zene ControlNoteNoOpUndoTest NoteNoOpEditUndoStepTest … -j4` (family, final tree) | 0 | build-11-family.log |
| 27 | family `ctest -R '^(ControlNoteNoOpUndoTest\|NoteNoOpEditUndoStepTest\|…)$'` — 9/9 passed | 0 | test-11-family.log |
| 28 | `python3 …/feature_check.py <worktree>` — every row PASS | 0 | feature-check-2.log |

The RED output that proves the test catches the defect (`test-9-red-reverted.log`):

```
FAIL!  : NoteNoOpEditUndoStepTest::aMoveToTheCurrentTickTakesNoUndoStep() Compared values are not the same
   Actual   (project->topStepSerial()): 3
   Expected (serialBefore)            : 0
FAIL!  : NoteNoOpEditUndoStepTest::aNoOpMoveKeepsTheRedoStack() Compared values are not the same
   Actual   (project->redoDepth()): 0
   Expected (1)                   : 1
Totals: 11 passed, 2 failed, 0 skipped, 0 blacklisted, 601ms
TEST_EXIT=8
```

and the same run with the fix applied (`test-10-green-reapply.log`): `1/1 Test #352:
NoteNoOpEditUndoStepTest ... Passed`, `TEST_EXIT=0`.

## Definition-of-done notes

- **Verdict REAL.** The unconditional checkpoint is quoted above at
  `src/core/ControlCommandsNotes.cpp:279` (pre-fix), and the RED run measured the extra
  step on that code.
- **One honest undo step.** A real move still pushes exactly one journal step
  (`aRealMoveStillTakesExactlyOneUndoStep`, `undoDepth() + 1`) and one `control.undo`
  restores the note; a no-op now pushes none. The registry's per-call merge
  (`mergeCheckpointsSince`) is untouched.
- **No collateral damage.** Only the `note.move` handler changed. The end-of-song refusal,
  the follow-up writes and the reply fields are unchanged; old projects, the save format
  and every serialised attribute are untouched; no limit or check was added, so no caller
  can be rejected by something new. The only behaviour that changed is the one the finding
  names.
- **No new command.** Nothing was added to the registry, so the ControlCommandsSnapshot
  canary is untouched.
- **Realtime.** The changed code runs on the command thread, not in `processImpl` /
  `renderPeriod` / a play handle: no allocation, lock, wait or log was added anywhere, and
  the change removes a call rather than adding one.
- **Registration.** No product file was added, so `tests/fork-sources.txt` and
  `tests/upstream-modifications.txt` need no entry; the edited test file is already listed
  in `tests/fork-sources.txt:3013` and `tests/all-sources.txt:3208` (fork-sources and
  all-sources-reproduce gates PASS).

## Other findings (not fixed here)

- `tests/src/core/ControlNoteNoOpUndoTest.cpp:103-106` `transactionCount()` reads
  `control.transactions`'s `count`, which is bounded (`MaxTransactionRecords`), so the
  count stops growing once the record is full. The file's last positive control
  (`transactionCount() == before + 1`) is therefore cap-sensitive: it failed in this
  cluster's first RED run once the new tests added enough records, and passed again after
  they moved out. `count + evicted` (both are reported) would be cap-proof. Left as is:
  it is not this cluster's defect and changing another file's test helper here would
  widen the diff.
- `note.move`, like `note.resize` and `note.velocity_set`, still calls
  `ClipLinks::mirrorContent` on a no-op. `ClipLinks::mirrorContent` early-returns unless a
  member is already divergent (`src/core/ClipLinks.cpp:240-244`), so a healthy project is
  unaffected, but on a project whose linked member has drifted a no-op move still repairs
  the group and can push a mirror checkpoint. Same behaviour in the two siblings; a
  separate finding if it matters.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit
codes).** Proven twice, the second time on the final test file:
`git diff -- src/core/ControlCommandsNotes.cpp > fix.patch` (EXIT=0) then
`git apply -R fix.patch` (EXIT=0); `cmake --build build --target zene
NoteNoOpEditUndoStepTest -j4` (EXIT=0, build-9-revert.log); `ctest -R
'^NoteNoOpEditUndoStepTest$' --output-on-failure` → **TEST_EXIT=8**, two failures, both the
new no-op slots (`test-9-red-reverted.log`: `topStepSerial` 3 vs 0 at line 318, `redoDepth`
0 vs 1 at line 349). `git apply fix.patch` (EXIT=0); rebuild (EXIT=0, build-10-reapply.log);
same ctest → **TEST_EXIT=0**, 1/1 passed (`test-10-green-reapply.log`). The same cycle is
logged on the earlier location as test-5-red-reverted.log (EXIT=8) and
test-6-green-reapply.log (EXIT=0).

**ASK: the test is deterministic — name the seam.** The assertions read the engine's own
in-memory counters, all of which change only as a direct result of the calls the test makes:
`ProjectJournal::topStepSerial()` (one increment per checkpoint pushed),
`ProjectJournal::redoDepth()` (1 after `control.undo`, cleared only by a checkpoint),
`ProjectJournal::undoDepth()` (+1 per undo step), the `control.transactions` record count,
`Song::isModified()`, and the clip's note rows via `shape()`. No clock is read, nothing
sleeps, no thread or process is started, and no value is injected because nothing is
time-dependent: the only clock in this area (the undo-coalescing window) is not exercised —
the tests never depend on two same-command-same-target calls being grouped, and the RED/GREEN
runs show the expected outcomes with the default window.

**ASK: the fix is at the cause and complete — every caller and sibling checked.** The cause
is the handler's own unconditional `clip->addJournalCheckPoint()`, and the gate is now in the
handler (the same place the two siblings gate theirs): `note.resize`
(`ControlCommandsNotes.cpp:379-381`, `:393`), `note.velocity_set` (`:448-450`, `:460`), and
the note transform verbs already tested by `NoteNoOpEditUndoStepTest` and
`ControlNoteNoOpUndoTest` (`note.scale`, `note.transform_where`, `note.slide_set`,
`note.transpose`, `note.velocity_offset`, `note.velocity_scale`). Callers of `note.move`:
the registry dispatch, the "Move..." menu action (`src/gui/CommandLists.cpp:321`) and the
multi-note `note.edit` family (`src/core/ControlCommandsNoteEdit.cpp`), whose nested
`note.move` calls merge into its outer step — a nested no-op now simply contributes no
checkpoint, which is consistent with the no-op rule. The reversibility contract row
(`src/core/ControlReversibilityTableLive.cpp:208`) still describes a real move, which still
takes its checkpoint and records its inverse. No other path into this handler exists.

**ASK: no collateral damage.** No save format, serialised attribute or model getter/setter
was touched; `Note::setPos` is unchanged, so every saved project and every undo step recorded
before this change restores to the same state (the `no-upstream-regression` and
`all-sources-reproduce` gates PASS). No limit or check was added — the end-of-song refusal
that was already there still runs before any write and still fires for a real move
(`ControlEditCommandsTest` and `NoteEditingCommandsTest` pass). The only behaviour that
changed is the one the finding names: a move to the tick the note already holds no longer
takes an undo step, clears the redo stack or records a transaction. The 9-test family run
(`test-11-family.log`, EXIT=0) covers the note commands, transactions, reversibility and
linked clips.

**ASK: ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. The
pre-fix code is quoted above (`src/core/ControlCommandsNotes.cpp:279` before the change) and
the RED run measured the extra step on it.

**ASK: sibling commands in the changed file — `roll.get_state`.** `roll.get_state`
(`registerRollGetState`, same file) is the only non-mutating command there: it declares no
`cmd.mutating = true`, takes no checkpoint and has no inverse, so there is nothing to gate
and it is unaffected. The file's other two mutating commands are consistent by construction:
`note.add` and `note.remove` always change the note list, so their unconditional checkpoint
is correct, and `note.resize` / `note.velocity_set` already use the gate this fix copies.

## Verification of every claim in this section

`submit-check-1.log` (EXIT=0, `RESULT: PASS - submit`) lists these items as ASK; the log
files named above are the evidence for each answer.

