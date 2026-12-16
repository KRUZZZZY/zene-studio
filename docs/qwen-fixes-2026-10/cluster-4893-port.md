FIXED

# Cluster 4893-port — `record.journal_update` cannot undo an update that advances the frame count

## Verdict evidence (REAL)

- `journalUpdate` still has the intended forward monotonicity refusal:
  `src/core/ControlCommandsRecording.cpp:261-267` refuses every `frames_on_disk` below the journal's
  own with `ControlErrorKind::Refused` and "'frames_on_disk' would move BACKWARDS".
- Before this fix, the recorded inverse was the paired command `record.journal_update` carrying
  `before.frames_journalled` - the previous, SMALLER count (`commandTransaction(...,
  "record.journal_update", inverseArgs)`, removed by this commit). `control.undo` dispatched that
  paired command through the registry, so the undo of a 100 -> 200 update replayed
  `record.journal_update` with 100 and was refused at :261-267. The journal kept 200 and
  `control.undo` answered a refusal instead of "undone".
- RED proof on the unfixed code (`logs/test-1-red.log`, EXIT=8):
  `FAIL! JournalBeginGuardTest::undoOfAnUpdatePutsThePreviousFrameCountBack()
  'undone.ok' returned FALSE. ('frames_on_disk' would move BACKWARDS (100 < 200) ...)`.
- The A16 snapshot row said the inverse was that paired command with the previous `frames_on_disk`
  (`src/core/ControlReversibilityTableSnapshot.cpp`, before this fix); it is updated below. The
  forward refusal itself is intended behaviour and is NOT weakened.

## The fix (semantic port onto the target)

The target's `record.journal_begin` overwrite checkpoint and `record.recovery_restore` action
checkpoint (`ControlCommandsRecording.cpp:91-118`,
`ControlCommandsRecordingRecovery.cpp:106-159`, and their two snapshot rows) are kept intact.

- `src/core/ControlCommandsRecording.cpp:230-235`: `rewriteJournalOrReport` writes the whole
  `TakeJournal` and reports a failed write through `recordActionRestoreFailure`, so `control.undo`
  answers a typed `Refused` instead of claiming "undone" - the same shape the target's
  `record.recovery_restore` records for the same side file.
- `src/core/ControlCommandsRecording.cpp:269-298`: `journalUpdate` copies the journal exactly as it
  was read (`previous`), writes the advanced frame count, then records ONE `addUndoStep`: undo
  rewrites `previous` (state, frame count, project, track, start position, rate, channels), redo
  writes the advanced journal again. The transaction uses
  `transactionPayload(before, "control.undo", ..., true, ...)`, so the reported inverse is the
  executable `control.undo` operation (no `applies: command` dispatch). No command, argument or
  schema was added; the forward `frames < journal.framesOnDisk` refusal is unchanged.
- `src/core/ControlCommandsRecording.cpp:371-378` (description),
  `docs/CAPABILITIES-0.3.0.md:1137`, and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json:26649`: `record.journal_update` now
  documents the recorded undo step instead of "Reversible (paired command)"; the unrelated target
  text in those files was preserved.
- `src/core/ControlReversibilityTableSnapshot.cpp:281-294`: section comment now states all three
  action-checkpoint journal exceptions accurately: `record.journal_begin` writing over an existing
  journal, `record.journal_update` (a smaller count is refused by forward monotonicity), and
  `record.recovery_restore` (the paired begin cannot carry the recovered count/metadata).
- `src/core/ControlReversibilityTableSnapshot.cpp:315-325`: `record.journal_update` mechanism now
  describes the action checkpoint, the one-undo count restore, redo, and the untouched forward
  refusal.

## Regression test

`tests/src/core/JournalBeginGuardTest.cpp` (existing registered test; `tests/fork-sources.txt`), two
new slots driven through `ControlRegistry::invoke`:

- `undoOfAnUpdatePutsThePreviousFrameCountBack` (`:395-445`): begin with track `Lead vocal` ->
  update 100 -> update 200 -> read `control.transactions` (last record `command ==
  record.journal_update`, `inverse.op == control.undo`) -> ONE `control.undo` -> `undone`,
  `undone_commands == 1`, `frames_journalled`/`frames_recoverable` 100, `track` still
  `Lead vocal`, state `in_progress` -> `control.redo` -> 200 again.
- `aFailedJournalWriteDuringUndoIsRefusedNotSilent` (`:447-469`): begin -> update 100 -> update 200,
  replace the sidecar path with a DIRECTORY (a write `QSaveFile` cannot open on any supported
  platform) -> `control.undo` returns `Refused`, names the sidecar and says "NOT restored". No
  clock, sleep, thread or timing.

| path | covered |
| --- | --- |
| normal | 100 -> 200 advance, one undo back to 100, redo to 200, reported inverse `control.undo` |
| failure | undo journal write fails (directory at sidecar path) -> typed `Refused`, not "undone" |
| exhaustion | none: one small side file, no pool/ring/bounded list |
| reconfiguration | redo after undo; journal re-read through `record.recovery_get_state` |
| audio thread | control-thread handler and void undo/redo file callbacks only; nothing added on the audio thread |
| platforms | Qt Core only (`QSaveFile`, `QDir`, `QFile`); no Qt-6-only API, no POSIX-only permission test |

## Commands and exit codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4893-port.r3/logs/`.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target JournalBeginGuardTest -j4` (RED test) | `build-1-red.log` | 0 |
| 2 | `cd build/tests && ctest -R '^JournalBeginGuardTest$' --output-on-failure` RED: 12 passed, 2 failed | `test-1-red.log` | 8 |
| 3 | `cmake --build build --target zene JournalBeginGuardTest -j4` (fix) | `build-2-green.log` | 0 |
| 4 | `cd build/tests && ctest -R '^JournalBeginGuardTest$' --output-on-failure` GREEN | `test-2-green.log` | 0 |
| 5 | `git diff -- src/core/ControlCommandsRecording.cpp src/core/ControlReversibilityTableSnapshot.cpp > logs/fix.patch && git apply -R logs/fix.patch` | `fix.patch` | 0 |
| 6 | `cmake --build build --target zene JournalBeginGuardTest -j4` (reverted) | `build-3-reverted.log` | 0 |
| 7 | `cd build/tests && ctest -R '^JournalBeginGuardTest$' --output-on-failure` REVERTED: 12 passed, 2 failed (`undone.ok` backwards refusal; errorKind 1 != Refused 5) | `test-3-reverted.log` | 8 |
| 8 | `git apply logs/fix.patch` (restore) | | 0 |
| 9 | `cmake --build build --target zene JournalBeginGuardTest -j4` (restored) | `build-4-restored.log` | 0 |
| 10 | `cd build/tests && ctest -R '^JournalBeginGuardTest$' --output-on-failure` RESTORED: passed | `test-4-restored.log` | 0 |
| 11 | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest ReversibilityUndoDeviceTest RecordingRecoveryMenuTest ControlRecordingRoutesTest JournallingObjectRestoreTest UndoBoundsTest -j4` | `build-5-family.log` | 0 |
| 12 | `cd build/tests && ctest -R '^(JournalBeginGuardTest\\|ReversibilityContractTest\\|ReversibilityUndoTest\\|ReversibilityUndoDeviceTest\\|RecordingRecoveryMenuTest\\|ControlRecordingRoutesTest\\|JournallingObjectRestoreTest\\|UndoBoundsTest\\|ControlRecordingRecovery\\|ControlCommandsSnapshot)$' --output-on-failure` 10/10 passed | `test-5-family.log` | 0 |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4893-port` all 8 gates PASS | `gates-1.log` | 0 |

## State sequence

`JournalBeginGuardTest::undoOfAnUpdatePutsThePreviousFrameCountBack` drove:
`in_progress @0 journalled` -> `in_progress @100` (first update) -> `in_progress @200` (second
update; transaction `command=record.journal_update`, `inverse.op=control.undo`) ->
`in_progress @100` after one `control.undo` -> `in_progress @200` after `control.redo`.
`aFailedJournalWriteDuringUndoIsRefusedNotSilent` drove `in_progress @200` -> failed undo write
(`Refused`, journal not restored).

## Self-check

1. **Regression test fails without the product fix and passes with it.** Reverted product hunks
   `logs/fix.patch` (`git apply -R`, EXIT=0), rebuilt (`build-3-reverted.log`, EXIT=0), test FAILED
   EXIT=8: `undoOfAnUpdatePutsThePreviousFrameCountBack` got `'frames_on_disk' would move BACKWARDS
   (100 < 200)` and `aFailedJournalWriteDuringUndoIsRefusedNotSilent` got errorKind 1 instead of
   Refused 5 (`test-3-reverted.log`). Restored (`git apply`, EXIT=0), rebuilt
   (`build-4-restored.log`, EXIT=0), test passed EXIT=0 (`test-4-restored.log`). Same failure on
   the pre-fix RED run (`test-1-red.log`, EXIT=8).
2. **Every finding verdict backed by evidence seen this session.** Code at
   `src/core/ControlCommandsRecording.cpp:261-267` (forward refusal) and :269-298 (new action
   checkpoint); red/green logs above.
3. **Test determinism.** No clock, sleep, timer, thread or timing; deterministic frame counts
   (100, 200) plus a directory at the sidecar path for the write-failure seam.
4. **Fix at the cause and complete.** One action step rewrites the exact journal read; `record.journal_update`
   forward refusal preserved; `journal_begin` and `recovery_restore` product code/rows preserved;
   family tests including `ControlRecordingRecovery` and `ControlCommandsSnapshot` pass 10/10.
5. **No collateral damage.** No command/id/schema added; `ControlCommandsSnapshot` passed; only
   journal_update description text and the snapshot section/row updated. Target docs/schema unrelated
   text preserved.
6. **Realtime / undo / commands.** Handler and undo/redo callbacks run on the control thread and only
   do side-file I/O; nothing added on the audio thread. Undo is one `addUndoStep`, asserted
   `undone_commands == 1`. No new control command.
7. **Registration and gates.** Existing test file already registered; `feature_check.py` all 8 gates
   PASS (`gates-1.log`, EXIT=0), including complexity and file-length with no new item.
8. **Reported inverse is executable.** `transactionPayload(..., "control.undo", ...)` at
   `src/core/ControlCommandsRecording.cpp:292`; test asserts `inverse.op == control.undo` at
   `tests/src/core/JournalBeginGuardTest.cpp:436-438`. (Verdict is FIXED, not ALREADY-FIXED or
   FALSE-POSITIVE; the REAL evidence is above.)
9. **Sibling commands in changed command files.** `src/core/ControlCommandsRecording.cpp` holds
   only the `record.journal_begin` / `record.journal_update` / `record.journal_finish` handlers;
   `journal_begin` (:91-221) and `journal_finish` (:304-331) were not changed, and only
   `journal_update` (:237-299) changes its inverse mechanism. The `browser.*` commands
   (`browser.browse`, `browser.categories`, `browser.category.clear`, `browser.category.set`,
   `browser.collection_remove`, `browser.collection_run`, `browser.collection_save`,
   `browser.collections`, `browser.history`, `browser.history_go`, `browser.index_query`,
   `browser.index_status`, `browser.load`, `browser.peaks`, `browser.peaks_start`) live in
   separate browser command files not touched here; in
   `tools/mcp-zene-control/zene_control/commands_snapshot.json` only the `record.journal_update`
   description line (:26649) changed, and `ControlCommandsSnapshot` passed (`test-5-family.log`,
   EXIT=0), proving the command id surface is unchanged.
10. **Completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
    /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4893-port 4893-port`
    returned `RESULT: PASS - submit`, EXIT=0 (`logs/submit-check-1.log`).

## Other findings

- Pre-existing, not changed here: `record.recovery_restore`'s result schema does not declare
  `project` / `start_ticks` though journal read-back emits them; `record.recovery_restore` and
  `record.recovery_place` still report a descriptive phrase as `inverse.op`; target `docs/CAPABILITIES-0.3.0.md`
  and `tools/mcp-zene-control/zene_control/commands_snapshot.json` already differ from the binary's
  `record.journal_begin` / `record.recovery_restore` descriptions in this branch. These are outside
  cluster 4893-port and were left untouched.
