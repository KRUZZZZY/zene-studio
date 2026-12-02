FIXED

# Cluster 4896 — Undoing `record.recovery_restore` discards the recovered frame count

## Verdict evidence (REAL)

- `src/core/ControlCommandsRecordingRecovery.cpp` (before the fix, `recoveryRestore`, lines 116-132) recorded
  the inverse as `record.journal_begin` with only `take`, `sample_rate` and `channels`. `journalBegin` builds a
  fresh `TakeJournal` with `framesOnDisk = 0` (`src/core/ControlCommandsRecording.cpp:141`) and takes
  project/track/start from its args, which the inverse did not carry. So one `control.undo` of a restore put
  the offer back as `in_progress` with `frames_journalled` 0 (`src/core/ControlRecordingSupport.cpp:75`).
- Earlier attempt (SKIPPED-SCOPE) said the count cannot be carried by `journalArgsSchema`
  (`src/core/ControlRecordingSupport.cpp:159`, `additionalProperties:false`). True, and a schema change would
  move the MCP command snapshot, so the fix does not go through `record.journal_begin` at all.
- RED: new case `undoOfARestoreKeepsTheRecoveredFramesAndMetadata` fails on the unfixed code:
  `Actual (offer.value("frames_journalled").toInt()): 0 / Expected (kFrames): 4410`
  (`logs/test-2-red.log`, EXIT=8).

## The fix

`src/core/ControlCommandsRecordingRecovery.cpp` — `recoveryRestore` now records ONE action step, the same
mechanism `record.recovery_place` already uses (`ControlCommandsRecordingPlace.cpp:122-142`): the undo writes
back the `TakeJournal` exactly as it was read (state `in_progress`, frame count, project, track, start ticks,
rate, channels); the redo writes the `restored` journal again. A failed write inside a step is reported with
`recordActionRestoreFailure`, so `control.undo` answers a typed `Refused` rather than "undone"
(`restoreJournalOrReport`). No command, no argument and no schema was added or changed; the
`record.journal_begin` guard from cluster 2073 is untouched.

Consistency edits for the same behaviour:
- `src/core/ControlReversibilityTableSnapshot.cpp:317-326` — the A16 row for `record.recovery_restore` now says
  the inverse is an action checkpoint holding the whole journal.
- the command description (`ControlCommandsRecordingRecovery.cpp`, `registerRecoveryRestore`) and its two
  copies, `tools/mcp-zene-control/zene_control/commands_snapshot.json` and `docs/CAPABILITIES-0.3.0.md`,
  no longer claim the inverse is `record.journal_begin`. Only description text changed, no id.
- `tests/src/core/JournalBeginGuardTest.cpp` case `undoOfARestoreStillPutsTheOfferBack` asserted
  `restored_by == record.journal_begin`; that was the mechanism, which changed on purpose. It still asserts
  `undone`, the journal back at `in_progress` and the take offered; the new case adds the frame count.

`record.journal_finish` records the same zero-frame inverse; see Other findings.

## Regression test

`tests/src/core/JournalBeginGuardTest.cpp::undoOfARestoreKeepsTheRecoveredFramesAndMetadata` (existing test
file, already registered). Through `ControlRegistry::invoke`: begin (track `Lead vocal`, 2 channels) →
`journal_update` 4410 frames → `record.recovery_restore` → `control.undo` → the offer reports
`frames_journalled` and `frames_recoverable` 4410, track and channels kept, state `in_progress`;
`control.redo` → state `restored`, no longer offered. No clock, sleep or thread: the frame count is an injected
value and the take is a 4410-frame WAV the test writes.

| path | covered |
| --- | --- |
| normal | restore, undo, redo as above |
| failure | a failed journal write inside a step is reported through `recordActionRestoreFailure` (not driven by a test: the side file's directory cannot be made unwritable portably; unverified) |
| exhaustion | none: one small side file, no pool or ring |
| reconfiguration | `undoOfARestoreStillPutsTheOfferBack` (existing), restore then undo |
| audio thread | control handler and undo callbacks only; nothing added on the audio thread |
| platforms | Qt Core only, no Qt-6-only API |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4896.r1/logs/`)

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target JournalBeginGuardTest -j4` (first test version) | `build-1.log` | 0 |
| 2 | `ctest -R '^JournalBeginGuardTest$'` — failed for the wrong reason (`record.recovery_restore` resultSchema lacks `project`/`start_ticks`); test narrowed to `track`/`channels` | `test-1-red.log` | 8 |
| 3 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-2.log` | 0 |
| 4 | `ctest -R '^JournalBeginGuardTest$'` RED: 8 passed, 1 failed (frames 0 vs 4410) | `test-2-red.log` | 8 |
| 5 | `cmake --build build --target zene JournalBeginGuardTest ReversibilityContractTest ReversibilityUndoTest RecordingRecoveryMenuTest ControlRecordingRoutesTest -j4` | `build-3.log` | 0 |
| 6 | `ctest -R '^JournalBeginGuardTest$'` GREEN | `test-3-green.log` | 0 |
| 7 | `ctest -R '^(RecordingRecoveryMenuTest\|ControlRecordingRoutesTest\|ReversibilityContractTest\|ReversibilityUndoTest\|ControlRecordingRecovery\|ControlCommandsSnapshot)$'` 6/6 passed | `test-4-family.log` | 0 |

Step 4b:

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 8 | `git diff -- src/core/ControlCommandsRecordingRecovery.cpp src/core/ControlReversibilityTableSnapshot.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 9 | `git apply -R logs/fix.patch` | | 0 |
| 10 | `cmake --build build --target JournalBeginGuardTest -j4` | `build-4-reverted.log` | 0 |
| 11 | `ctest -R '^JournalBeginGuardTest$'` REVERTED: 8 passed, 1 failed, `frames_journalled` 0 vs 4410 | `test-5-reverted.log` | 8 |
| 12 | `git apply logs/fix.patch` | | 0 |
| 13 | `cmake --build build --target zene JournalBeginGuardTest -j4` | `build-5-restored.log` | 0 |
| 14 | `ctest -R '^JournalBeginGuardTest$'` RESTORED | `test-6-restored.log` | 0 |

### Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` could NOT run:
`logs/gates-1.log` and `logs/gates-2.log` (EXIT=1 both, before and after the commit) end with
`bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`
(the script's own baseline checkout is refused by the lane guard, exit status 97). I did not work around it.
`logs/submit-1.log` (EXIT=1) shows the same gate as its only FAIL. So the gate table is unverified by the
tool. By hand: no product file was added (no `fork-sources.txt` entry needed); the changed product files are
fork files already listed; the new function `restoreJournalOrReport` has CCN 2 and `recoveryRestore` stays
under 10; `ControlCommandsRecordingRecovery.cpp` is 325 lines and the test file 375 (`wc -l`), both under 500.
Status: BLOCKED for this gate, verdict FIXED stands on the test evidence.

## Self-check

1. **Test fails reverted, passes with the fix.** Yes: reverted EXIT=8 (`test-5-reverted.log`), restored EXIT=0
   (`test-6-restored.log`); table rows 11 and 14.
2. **Deterministic.** The seam is `ControlRegistry::invoke` (the socket's and the menu's entry point); injected
   values are the 4410-frame WAV and `frames_on_disk` 4410. No clock, sleep, timer or thread.
3. **At the cause, siblings checked.** The cause was the inverse's argument set. `record.recovery_place`
   already uses the same action-step design. `record.journal_finish` has the same zero-frame inverse but is a
   different command (Other findings 2). `record.journal_begin`'s guard allows a `restored` tombstone
   (`ControlCommandsRecording.cpp:122-133`); with the new inverse nothing dispatches it any more, which is
   harmless.
4. **No collateral damage.** The family run (`test-4-family.log`, 6/6: RecordingRecoveryMenuTest,
   ControlRecordingRoutesTest, ReversibilityContractTest, ReversibilityUndoTest, ControlRecordingRecovery,
   ControlCommandsSnapshot) passed. No command or schema was added or changed (only description text and the
   A16 row text), so the command-id canary is unmoved. Journal side files are not project data; old projects
   load as before.
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; RED proves the defect.
6. **Sibling commands in the changed files** (`record.recovery_get_state`, `record.recovery_discard`,
   `record.recovery_place`, `record.journal_*`; the `browser.*` list is the check's own sibling heuristic over
   a whole-train diff, not neighbours of this change): unchanged except `record.recovery_restore`; the family
   run above covers them.
7. **Realtime.** Handler and undo callbacks are control-thread file I/O; nothing runs per audio period.
8. **Undo stays one honest step.** One `addUndoStep` per restore; a failed step write is reported (`Refused`),
   not claimed as undone.

## State sequence

`JournalBeginGuardTest::undoOfARestoreKeepsTheRecoveredFramesAndMetadata`: absent → `in_progress` (4410 frames
journalled) → `restored` (restore) → `in_progress` with 4410 frames (undo) → `restored` (redo).

## Other findings (not fixed here)

1. `record.recovery_restore`'s `resultSchema` (and `record.recovery_place`'s) does not declare `project` or
   `start_ticks`, though `journalStateJson` (`src/core/ControlRecordingSupport.cpp:88-96`) emits them. Under the
   suite's result check a journal that carries them cannot be restored (`unexpected property 'project'`,
   seen in `logs/test-1-red.log`). Fixing it edits the command schema, so it is a separate unit.
2. `record.journal_finish`'s inverse is still `record.journal_begin` with take/rate/channels only
   (`src/core/ControlCommandsRecording.cpp:237-249`), so undoing a clean stop recreates the journal at zero
   frames. Same shape, lower harm; cluster 2073 already noted it.

Delegation: Haiku ran the RED build and test (twice) and the GREEN build, family tests and the 4b
revert/re-apply sequence; I read its logs' results and the diff myself.
