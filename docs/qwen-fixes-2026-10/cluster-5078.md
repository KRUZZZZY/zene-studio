FIXED

# Cluster 5078 - MPE cannot play the same key on two member channels at once

## Verdict: REAL

`InstrumentTrack` kept its live MIDI-input notes in `m_notes[key]` (one slot per key, include/InstrumentTrack.h).
- Note-on dropped a second voice on a held key whatever its channel (`src/tracks/InstrumentTrack.cpp` `processInEvent`, `MidiNoteOn`: `m_notes[key] == nullptr` guard).
- A note-off resolved the slot by key alone (`releaseLiveNote`), so channel 2's note-off released channel 1's voice.
- Key pressure and note panning (`MidiKeyPressure`, `MidiNotePanning`) resolved by key alone as well.

## Fix

- `m_notes` is now `[MpeExpression::ChannelCount][NumKeys]`.
- New private helpers in `src/tracks/InstrumentTrackNotes.cpp`:
  - `liveNote(channel, key)` returns that channel's own note when MPE is on and the channel is a member channel. Every other message keeps the old one-voice-per-key rule (`anyLiveNote`), so MPE off, and the master channel, behave exactly as before. A note that started under MPE is still found after MPE is switched off, so nothing sticks.
  - `forgetLiveNote(note)` clears a handle from every row. `~NotePlayHandle` calls it, so a retired handle can never leave a dangling slot.
  - `playingNote(key)` (public readback, now out of line) returns the first live note on the key.
- Callers moved to the identity lookup: note-on, `releaseLiveNote`, `MidiKeyPressure`, `MidiNotePanning`, `silenceAllNotes` and the constructor (clear every row), `retunePlayingNotes` (walk every row), `~NotePlayHandle`.
- Siblings checked: `m_notes` has no other user (fff over src/ include/). `trackMpeInputEvent`/`publishLiveMpeExpression`/`applyLiveMpeExpression` already key expression by the note's own channel, so no change there. Touch input and the on-screen keyboard send channel 0, which is not an MPE member channel, so the one-voice-per-key contract in docs/050-features/Q050-321.1.md is unchanged.
- Audio thread: the added work is a scan of 16 pointers; no allocation, lock, wait or log. No new control command, no saved-data change (`m_notes` is never serialized).
- TSan does not run on this box. The race design is unchanged: only the MIDI input thread fills a slot, and the render thread's retirement clears slots under the engine model lock exactly as before.

## Regression test

`tests/src/core/MpeSameKeyChannelsTest.cpp` (new file, registered in tests/CMakeLists.txt, tests/fork-sources.txt, tests/all-sources.txt). It builds against the branch base (only `playingNote()`, `midiChannel()`, `isReleased()`, which exist there). It is deterministic: no timing, no sleeps.
- `secondChannelVoiceIsNotDropped`, `noteOffOnOtherChannelLeavesTheFirstVoice`, `noteOffOnIdleChannelReleasesNothing`: MPE on, key 60 on channels 1 and 2.
- `noteStartedUnderMpeIsReleasedAfterMpeIsOff`, `withMpeOffOneVoicePerKeyAsBefore`: collateral-damage guards; they pass with and without the fix.
Not tested: key-pressure and panning by channel (the second channel's handle is only reachable through the new lookup), covered by the same `liveNote()` path by reading.

## Commands (all logs in /home/kruzzzzy/.config/kads/zene/state/runs/5078.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target MpeSameKeyChannelsTest -j4` (build-3-red.log, after `build-2-zene.log` regenerated the tree) | 0 |
| RED test | `cd build/tests && ctest -R '^MpeSameKeyChannelsTest$' --output-on-failure` (test-1-red.log): 3 failed, 2 passed | 8 |
| GREEN build | `cmake --build build --target zene MpeSameKeyChannelsTest -j4` (build-4-green.log) | 0 |
| GREEN test | same ctest (test-2-green.log) | 0 |
| Family build | `cmake --build build --target MpeInputPathTest MpePlaybackTest MpeSynthExpressionTest MpeExpressionTest MpeNoteStorageTest MidiInputTransformTest RackZoneFeedRunTest TouchInstrumentSurfaceTest -j4` (build-5-family.log) | 0 |
| Family test | `ctest -R '^(MpeSameKeyChannelsTest\|MpeInputPathTest\|MpePlaybackTest\|MpeSynthExpressionTest\|MpeExpressionTest\|MpeNoteStorageTest\|MidiInputTransformTest\|RackZoneFeedRunTest\|TouchInstrumentSurfaceTest)$'` (test-3-family.log): 9 of 9 passed | 0 |
| 4b revert | `git diff -- include/InstrumentTrack.h src/core/NotePlayHandle.cpp src/tracks/InstrumentTrack.cpp src/tracks/InstrumentTrackNotes.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene MpeSameKeyChannelsTest -j4` (build-6-reverted.log) | 0 |
| 4b test, fix reverted | `ctest -R '^MpeSameKeyChannelsTest$'` (test-4-reverted.log) | 8 (FAILS, as required) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b rebuild + test | build-7-reapplied.log / test-5-reapplied.log | 0 / 0 (PASSES) |
| Gates | `python3 .../feature_check.py <worktree>` (gates-2.log): fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS (the first run, gates-1.log, exit 1, was only because the new test file was not yet tracked by git) | 0 |

## Other findings

- `InstrumentTrack.cpp` (1.5k lines) and `InstrumentTrack.h` (600+ lines) are far over the file-length limit already; this fix only adds to InstrumentTrackNotes.cpp and a few header lines.

Delegation: none. Haiku was unavailable this session (plan limit) and I did not use the DeepSeek worker: the builds and test runs were short enough to run directly, and I wrote them to the log folder myself.

## Self-check

- **Fails without the fix, passes with it.** With the four product files reverted (`git apply -R fix.patch`), `ctest -R '^MpeSameKeyChannelsTest$'` EXIT=8 (3 of 5 cases fail at `expectHeldOn`/`playingNote != nullptr`, test-4-reverted.log); reapplied, EXIT=0 (test-5-reapplied.log). The test builds in both states (build exits 0), so the red run fails on its behaviour assertions, not on a missing API.
- **Deterministic.** No timing, sleeps, threads or rendering: the test calls `InstrumentTrack::processInEvent` directly with fixed `MidiEvent`s on the test thread and reads `playingNote()` / `midiChannel()` / `isReleased()`; `MpeExpression::setEnabled` is the only global and `cleanup()` resets it.
- **Cause and completeness.** The cause is the key-only `m_notes[key]` identity. Every reader and writer of `m_notes` was moved to the channel-and-key lookup: note-on, note-off, key pressure, panning, `silenceAllNotes`, the constructor, `retunePlayingNotes`, `~NotePlayHandle`. fff over src/ and include/ finds no other user. The expression path (`publishLiveMpeExpression`/`applyLiveMpeExpression`) already keys on the note's own channel.
- **No collateral damage.** `m_notes` is runtime state, never saved, so old projects load as before. With MPE off, on a non-member channel (including the master channel and the keyboard/touch channel 0) the old rule applies unchanged (`withMpeOffOneVoicePerKeyAsBefore` passes before and after). A note started under MPE is still released after MPE is switched off (`noteStartedUnderMpeIsReleasedAfterMpeIsOff`). No limit or check was added. The related suites pass: MpeInputPathTest, MpePlaybackTest, MpeSynthExpressionTest, MpeExpressionTest, MpeNoteStorageTest, MidiInputTransformTest, RackZoneFeedRunTest, TouchInstrumentSurfaceTest (test-3-family.log, EXIT=0).
- **Verdict is not ALREADY-FIXED or FALSE-POSITIVE.** Not applicable: the verdict is FIXED.
