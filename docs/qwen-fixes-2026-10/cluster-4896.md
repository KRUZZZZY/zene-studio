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

GATES_PLACEHOLDER

## Self-check

SELFCHECK_PLACEHOLDER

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
