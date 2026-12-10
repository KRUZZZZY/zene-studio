FIXED

# cluster new-p14-60: the reported inverse for a stopped seek cannot restore both prior positions

## Decision and evidence

REAL. Luna's report held up on this branch:

- `src/core/ControlCommandsTransport.cpp:49-58` (`setTransportPosition`): while stopped (`PlayMode::None`) a seek writes BOTH timelines - `song->setPlayPos(ticks)` (the current mode, stopped) and `song->setPlayPos(ticks, Song::PlayMode::Song)`.
- `src/core/ControlCommandsTransport.cpp:233-245`: the recorded undo closure correctly captures both prior positions (`previousStopped`, `previousSong`) and restores them separately. The journal step was always honest.
- `src/core/ControlCommandsTransport.cpp:252-254` (before the fix): the reported inverse was `{op: "transport.seek", args: {ticks: previous}}` - a single value. Replaying it calls `setTransportPosition(previous)`, which sets BOTH timelines to that one tick, so when the stopped and Song positions differed before the seek, one prior position is lost, despite the record being marked `reversible: true`.

Reproduction (RED, before the fix): with the stopped timeline at 192 and the Song timeline at 384, a seek to 777 followed by replaying the reported inverse left the Song position at 192 instead of 384 (`014`/`015` logs below; the focused run at `003-red-focused.log` showed the same failure).

## The fix

`src/core/ControlCommandsTransport.cpp:248-272`. The reported inverse is now `control.undo` with empty args - the operation that runs the recorded action step, which restores each prior position separately. This follows the existing precedent for inverses no single command can express: `src/gui/ControlCommandsViewMemory.cpp:162-168` (`entryPayload`) and `src/core/ControlChordSupport.cpp:116` both report `control.undo`. The transaction's before-state now also records both prior positions (`position_ticks`, `song_position_ticks`, `stopped_position_ticks`) so an audit reader sees what the step restores.

The reversibility contract row is updated to match: `src/core/ControlReversibilityTableAction.cpp:106-115` (`transport.seek` row) now states that a stopped seek moves both timelines and that the reported inverse is `control.undo`.

No new control command was added (the inverse replays an existing one), the seek itself is unchanged (same handler, same undo step, one honest step), and nothing on the audio path is touched. When the journal is not journalling the step is never pushed (`ProjectJournal::addJournalAction`, `src/core/ProjectJournal.cpp:314-317` refuses) - the same pre-existing limitation as every other `control.undo`-inverse command; a later `control.undo` then refuses typed rather than restoring the wrong position.

Sibling check: `transport.set_tempo` (same file) reports a `transport.set_tempo` inverse with one scalar - its replay genuinely restores, so it is not affected. No other command moves two timelines in one call.

## Regression test

`tests/src/core/UndoHonestyStateTest.cpp`, new slot `stoppedSeekInverseRestoresBothPriorPositions`. It sets the stopped timeline to 192 and the Song timeline to 384 (distinct priors), seeks to 777 while stopped, checks both timelines moved, reads the newest `control.transactions` record, replays its reported inverse through the registry exactly as a client would, and asserts both prior positions come back. Deterministic: no timing, sleeps or races. The slot then seeks to 0 and undoes twice to leave the shared fixture as it found it.

The test first lived in `UndoHonestyTest.cpp`; the gate measured that file at 523 lines once the slot was added (over the 500-line file-length ratchet), so it was relocated to the existing split companion `UndoHonestyStateTest.cpp` (its header records the same split discipline). No new file, so no registration change in `tests/fork-sources.txt` / `tests/all-sources.txt` (both already list the file, verified this session). The earlier RED evidence at `003-red-focused.log` predates the relocation; the RED/GREEN proof after relocation is `014`-`017`.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-60.r1/logs/`.

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target UndoHonestyTest -j4` (RED build, test first) | 0 | `001-red-build.log` |
| 2 | `ctest -R "^UndoHonestyTest$" --output-on-failure` from `build/tests` | 8 (Failed) | `002-red-test.log` |
| 3 | `./UndoHonestyTest stoppedSeekInverseRestoresBothPriorPositions` | 1 (FAIL: Song pos 192 != 384) | `003-red-focused.log` |
| 4 | `cmake --build build --target zene UndoHonestyTest -j4` (GREEN build) | 0 | `004-green-build.log` |
| 5 | `ctest -R "^UndoHonestyTest$" --output-on-failure` | 0 | `005-green-test.log` |
| 6 | `ctest -R ReversibilityContractTest\|...\|VideoTrackTest` (first family run: 6 executables not yet built, all "Not Run") | 8 | `006-family-test.log` |
| 7 | `cmake --build build --target ReversibilityContractTest ReversibilityUndoTest UndoBoundsTest UndoHistoryOptionsTest TrackFolderTest VideoTrackTest -j4` | 0 | `007-family-build.log` |
| 8 | same family `ctest -R ...` | 0 (6/6 passed) | `008-family-test.log` |
| 9 | `python3 .../feature_check.py <worktree>` | 1 (`file-length` FAIL: NEW UndoHonestyTest.cpp 523 lines) | `009-feature-check.log` |
| 10 | `cmake --build build --target UndoHonestyStateTest -j4` (after relocating the slot) | 0 | `010-relocate-build.log` |
| 11 | `ctest -R "^UndoHonestyStateTest$"` | 0 | `011-relocate-test.log` |
| 12 | `./UndoHonestyStateTest stoppedSeekInverseRestoresBothPriorPositions` | 0 | `012-green-focused.log` |
| 13 | `python3 .../feature_check.py <worktree>` | 0 (all PASS) | `013-feature-check.log` |
| 14 | `git diff -- <product files> > logs/fix.patch && git apply -R logs/fix.patch` | 0 | (no log; exit printed this session) |
| 15 | rebuild `UndoHonestyStateTest` without the fix; `./UndoHonestyStateTest stoppedSeekInverseRestoresBothPriorPositions` | BUILD 0, RED 1 (FAIL: Song pos 192 != 384) | `014-red-proof-build.log`, `015-red-proof-test.log` |
| 16 | `git apply logs/fix.patch` | 0 | (no log; exit printed this session) |
| 17 | rebuild `zene UndoHonestyStateTest`; focused run | BUILD 0, GREEN 0 | `016-green-proof-build.log`, `017-green-proof-test.log` |
| 18 | `ctest -R "^UndoHonestyStateTest$"` (final binary) | 0 | `018-green-final-test.log` |
| 19 | `python3 .../submit_check.py <worktree> new-p14-60` | see Self-check below | `019-submit-check.log` |

Procedure 4b proof: rows 14-17 above. Without the product change the test FAILS (EXIT 1, `015`); with it re-applied the test PASSES (EXIT 0, `017`). The test file was not touched during the proof.

## Files changed

- `src/core/ControlCommandsTransport.cpp` - reported inverse `control.undo`; before-state carries both prior positions; mechanism text updated.
- `src/core/ControlReversibilityTableAction.cpp` - `transport.seek` contract row updated to match.
- `tests/src/core/UndoHonestyStateTest.cpp` - regression slot `stoppedSeekInverseRestoresBothPriorPositions` plus its `newestRecord()` helper.

No collateral damage: saved projects are untouched (no serialization change; the transaction record is in-memory audit data), the seek's behaviour and its undo step are unchanged, and no command was added. The only behaviour change is what the reported inverse replays - and for the case where both prior positions were equal, replaying `control.undo` restores that same value on both timelines, exactly as the old inverse did.

## Self-check

To be completed after `submit_check.py` (`019-submit-check.log`); answered from its output.
