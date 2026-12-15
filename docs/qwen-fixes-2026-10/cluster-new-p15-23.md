FALSE-POSITIVE

new-p15-23: FALSE-POSITIVE

# cluster new-p15-23 - Recovery placement retains a raw `Song*` in its redo action

The finding (historical `src/core/ControlCommandsRecordingPlace.cpp:108`) says the action captures the
current `Song*` and that, if the song is destroyed while the action stays in history, redo dereferences a
dangling pointer. On this branch the closure cannot outlive the `Song`: the journal that owns it is
destroyed before the `Song`, and every project replacement clears both stacks while the `Song` object
survives. No product file was changed.

## Where the code is today

- `src/core/ControlCommandsRecordingPlace.cpp:111` - `Song* song = Engine::getSong();`
- `src/core/ControlCommandsRecordingPlace.cpp:122-142` - the ONE step: the undo closure (`:123-128`) holds
  only `placed` / `offered` / `journalPath` and finds the track by its stable id, so the finding's sentence
  "the undo action captures the current `Song*`" is not accurate; the **redo** closure captures `song`
  (`:129`) and passes it to `landRecoveredTake()` (`:130`).
- `src/core/ControlReversibility.cpp:147-152` - `addUndoStep()` pushes that pair into
  `Engine::projectJournal()->addJournalAction(...)`. The journal owns the closure.

## Why the pointer cannot dangle

1. **One `Song` per process, created once and deleted once.** `include/Engine.h:71-74` (`getSong()` returns
   `s_song`); `src/core/Engine.cpp:73` (`s_song = new Song;`); `src/core/Engine.cpp:131`
   (`deleteHelper( &s_song );`). A search of `src/` and `include/` for `s_song =` finds no other assignment.
2. **The journal is destroyed BEFORE the `Song`.** `src/core/Engine.cpp:129`
   (`deleteHelper( &s_projectJournal );`) runs two statements before `:131`. Deleting the journal destroys
   the step and its `std::function`, so the closure is never *run* after the `Song` is gone. `Engine::destroy`
   also calls `s_song->clearProject()` first (`src/core/Engine.cpp:114`), which clears the stacks again.
3. **Every project replacement clears both stacks while the `Song` survives.** `Song::clearProject()`
   (`src/core/Song.cpp:1762`) ends with `Engine::projectJournal()->clearJournal();`
   (`src/core/Song.cpp:1934`), and `clearJournal()` clears `m_undoCheckPoints` **and** `m_redoCheckPoints`
   (`src/core/ProjectJournal.cpp:439-443`). Both replacement paths go through it: `Song::createNewProject`
   (`:1967`) and `Song::loadProject` (`:2167`). The contract is stated in the code itself:
   "The Song object survives project replacement" (`src/core/Song.cpp:1777`).
4. **The only thing that carries steps across a load carries them on the same `Song`.**
   `detachHistory()` / `reattachHistory()` (`src/core/ProjectJournalSnapshots.cpp:196`, `:214`) move the
   stacks out and back around a session snapshot restore (`src/core/SongUndoSnapshot.cpp:117`, `:143`) and a
   recipe-document rollback (`src/core/ControlCommandsDocuments.cpp:224`, `:244`). The `Song` object is not
   replaced by either, and each `DetachedHistory` is either a local of the call or a shared copy held by a
   step of the same journal, so none outlives `Engine::destroy`.
5. **A redo cannot even reach the step without a journal.** `control.redo` guards on the journal
   (`src/core/ControlCommandsControl.cpp:582`, `if (journal != nullptr && journal->canRedo())`), and
   `deleteHelper()` nulls the pointer it deletes (`include/Engine.h:134-139`).

## What the finding's trigger sequence actually does (driven this session)

`logs/probe-1.log` (scratch driver `logs/probe-redo-after-project-new.py`, the real `build/zene` driven
over the control socket through `tests/control_socket_harness.py`):

| Step | Reply |
| --- | --- |
| `record.recovery_place` | `placed: true`, `placed_track: trk-9`, `state: restored` |
| `control.undo` | `undone: true`, `undone_command: record.recovery_place`, `can_redo: true` |
| `control.redo` | `redone: true` (the closure runs against the live song) |
| `control.undo` | `can_redo: true` - the step is back on the redo stack |
| `project.new` | project replaced, `track_count: 4` |
| `control.redo` | `{can_redo: false, can_undo: false, redone: false}` - nothing placed, no crash |

Track count before / after that last redo: `4 / 4`; the take's journal is still `in_progress`. The action
the finding wants to redo does not exist any more once the project is replaced, because
`Song::clearProject()` cleared it.

## Test matrix (written before the verdict; no product edit, so no RED/GREEN pair)

| Path | Coverage | Result |
| --- | --- | --- |
| Normal: place, undo, redo, undo is one honest step | `RecordingRecoveryMenuTest::aPlaceUndoRedoIsOneStep` (`tests/src/gui/RecordingRecoveryMenuTest.cpp`) and `ControlRecordingRecovery` (`tests/control-recording-recovery.py`, socket) | PASS (`test-2.log`, `test-4.log`) |
| Failure: a redo that cannot place declines and leaves the step on the redo stack | `RecordingRecoveryMenuTest::aRedoThatCannotPlaceKeepsTheOffer` (`tests/src/gui/RecordingRecoveryMenuTest.cpp:423-466`, seam `control::setRecoveredTakeFailsForTest`) | PASS |
| Failure: a first placement that cannot land records no undo step | `RecordingRecoveryMenuTest::aPlaceThatCannotLandRecordsNoUndoStep` (`:544-570`) | PASS |
| Reconfiguration: replace the project while the action is on the redo stack, then redo | `logs/probe-redo-after-project-new.py` (scratch, real binary) | PASS - redo reports `redone: false`, nothing placed |
| Reconfiguration by code: the stacks are cleared on replacement | `src/core/Song.cpp:1934`, `src/core/ProjectJournal.cpp:439-443`, `src/core/Song.cpp:1967`, `:2167` | code evidence above |
| Exhaustion: no journal at all (after `Engine::destroy`) | `src/core/ControlCommandsControl.cpp:582`, `include/Engine.h:134-139` | code evidence above |
| Audio thread | The step is pushed from a command handler and replayed from `ProjectJournal::redo()` on the UI/agent thread; nothing here runs per period (`include/ProjectJournal.h` "GUI/agent-side only") | no change |
| Platform build | No product code changed; the affected targets build and run on this Linux configuration | `build-1.log`, `build-2.log` EXIT=0 |

A test asserting pointer identity would pass with and without any such "fix", and a "resolve the active
song again before redo" guard would add a branch that only a test seam can reach (the app never has a null
`Engine::getSong()` while a journal exists), so no test was added: it would prove nothing about a dangling
pointer that cannot occur.

## Commands, logs and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-23.r1/logs`

| Evidence | Command | Result |
| --- | --- | --- |
| Build the area test, the journal test and `zene` | `cmake --build build --target RecordingRecoveryMenuTest JournalBeginGuardTest zene -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Recording/journal family, before the missing targets were built | `cd build/tests && ctest -R 'Recording\|Journal' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | `EXIT=8` - 8 tests "Not Run" (binaries not built), 4 passed |
| Build the 8 unbuilt family targets | `cmake --build build --target ControlRecordingRoutesTest RecordingInputPathTest RecordingCrashLossTest RecordingRealtimeTest JournallingObjectRestoreTest RecordingPassTest RecordingLatencyTest TwoTrackRecordingHarness -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Recording/journal family again | `cd build/tests && ctest -R 'Recording\|Journal' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` | `EXIT=8` - 11 of 12 passed; `RecordingCrashLossTest` failed (see Other findings) |
| That failure in isolation | `cd build/tests && ctest -R '^RecordingCrashLossTest$' --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` | `EXIT=8` - same sub-case: `lost 9216 frames, above the stated bound 8896` |
| The five tests this finding is about | `cd build/tests && ctest -R '^(RecordingRecoveryMenuTest\|JournalBeginGuardTest\|ControlRecordingRecovery\|ControlUndoStructuralTranscript\|ControlDryRunJournal)$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | `EXIT=8` - 4 of 5 passed; `ControlUndoStructuralTranscript` failed on `plugin.load returned no instance id` (see Other findings). `RecordingRecoveryMenuTest`, `JournalBeginGuardTest`, `ControlRecordingRecovery` passed |
| Trigger sequence over the socket | `QT_QPA_PLATFORM=offscreen python3 .../logs/probe-redo-after-project-new.py build/zene tests > .../logs/probe-1.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS` (table above) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS` (8 rows) |
| Gates again with this report in the tree | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS` (8 rows, `1 changed files`) |
| Commit this report | `git add docs/qwen-fixes-2026-10/cluster-new-p15-23.md && git commit -m "docs(fixes): record cluster new-p15-23 as FALSE-POSITIVE (recovery redo Song* cannot dangle)"` | `EXIT=0`, `41aa6eb2f` |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-23 > .../logs/submit-1.log 2>&1; echo EXIT=$?` | `EXIT=0`, `RESULT: PASS - submit` |
| Correct one test name and extend this table (`commit-2.log`) | `git add docs/qwen-fixes-2026-10/cluster-new-p15-23.md && git commit -m "docs(fixes): correct the test name and command table in cluster new-p15-23 (FALSE-POSITIVE)"` | `EXIT=0`, `87c1cac7e` |

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
No product change: the verdict is FALSE-POSITIVE, so step 4b does not apply and there is no RED/GREEN pair.
What stands in its place is the driven trigger sequence (`probe-1.log`, `EXIT=0`) and the code evidence in
the section above. Reported honestly: no new test was written and none of the figures above come from a
reverted-build run.

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No test was added. The existing tests this rests on are deterministic: `RecordingRecoveryMenuTest` injects
the frame counts (`kFrames`, `kRate`) and the failure seam `control::setRecoveredTakeFailsForTest`, and the
probe injects a fixed 2400-frame WAV and drives named commands in order; neither sleeps nor waits on a
clock. The one timing-shaped test in the family, `RecordingCrashLossTest`, is discussed under Other
findings and is not used as evidence here. Local TSan does not run on this box; nothing in this job adds a
thread, a lock or a shared write.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
Nothing was changed. The sibling `record.recovery_restore` (`src/core/ControlCommandsRecordingRecovery.cpp:128-131`)
records its step with value captures only, and both halves of `record.recovery_place` were checked: the undo
half resolves the track through `resolveTrack(*placed, ...)` by stable id (`:125`), the redo half is the one
that carries `song` and is the subject above. No other command in the family captures a `Song*`.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
No product code, no data format, no command and no limit changed (`git status` clean, `git diff` of the
branch against its base is the report file only). The gates pass (`gates-1.log`, `EXIT=0`).

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
`src/core/Engine.cpp:73` and `:131` (one `Song`, one delete), `src/core/Engine.cpp:129` (journal deleted
before it), `src/core/Song.cpp:1777` (the stated contract: "The Song object survives project replacement"),
`src/core/Song.cpp:1762`/`:1934` and `src/core/ProjectJournal.cpp:439-443` (a replacement clears both
stacks), `src/core/Song.cpp:1967`/`:2167` (both replacement paths), and `src/core/ControlCommandsControl.cpp:582`
(no journal, no redo). Runtime confirmation: `probe-1.log`.

## Other findings

Not fixed here, not part of this finding, listed with the evidence I saw:

- `RecordingCrashLossTest::sigkillAtControlledPointsLosesLessThanTheBound(0.5 s in, 2 ms grace)` fails on
  this box, in isolation too: `lost 9216 frames, above the stated bound 8896` (`test-2.log`, `test-3.log`).
  No file in this job touches it and the working tree is clean, so the failure predates this job; it looks
  load-sensitive (the same case reported `14336` frames in one run and `9216` in another).
- `ControlUndoStructuralTranscript` fails on `plugin.load returned no instance id` (`test-4.log`): the
  test's device is not loadable in this build tree. Unrelated to the recovery step.
- `ProjectJournal::redo()` calls `Engine::getSong()->setModified()` without a null check
  (`src/core/ProjectJournal.cpp:225`). Not reachable through `control.redo` today (the handler requires a
  non-null journal, and a journal exists only while a `Song` does), but it is the same shape of assumption
  the finding describes - noted, not changed.
- After a redo, the next `control.undo` reports `unrecorded_edit: true` with the step's new serial
  (`probe-1.log`, step 4). That follows the documented fresh-serial rule for a replayed step; noted only,
  not investigated here.
