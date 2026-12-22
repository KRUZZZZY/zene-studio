FIXED

# Cluster new-p17-68: chased notes follow the chord at their original start

## Verdict evidence

REAL, reproduced and fixed. Before the fix, `InstrumentTrack::decorateNoteHandle`
read the chord at the note's stored onset:

- `src/tracks/InstrumentTrackNotes.cpp:95` (pre-fix): `chordfollow::apply(*handle, *this, songOffset.getTicks() + currentNote->pos().getTicks())`
- `include/ChordFollow.h:43-50`: `apply` snaps the handle to `ChordTrack::followedKey(trackId, key, songTick)` at the tick it is given.
- `src/tracks/InstrumentTrackNotes.cpp:186-197` (`noteStartsNow`): a note chased on a start/jump/loop/unmute, or sounding from under the clip's trimmed start, has `pos() < curStart` and still starts sounding from `curStart` (the playhead).
- `src/tracks/InstrumentTrackNotes.cpp:284` (pre-fix `triggerNote`): `songOffset = trigger.songTick - curStart`, so `songOffset + note.pos()` for a chased note is the song tick of its original onset, not the tick playing now.

So seeking into a sustained note after the chord changed followed the old chord. The RED regression below shows it: key 61 chased to tick 240 snapped to 60 (C major at tick 0) instead of 62 (G major at tick 240).

## Fix

The chord tick is now the tick the note actually starts sounding at, computed where the sounding start is known and passed into the decoration:

- `src/tracks/InstrumentTrackNotes.cpp` (`triggerNote`): `chordTick = songOffset.getTicks() + std::max(note.pos().getTicks(), curStart.getTicks())`. For a normal note `pos() == curStart`, so this is exactly the old onset tick. For a chased or clip-start note it is `songOffset + curStart == trigger.songTick`, the current song tick. The `max` also keeps any hypothetical `pos() > curStart` caller on its own onset.
- `src/tracks/InstrumentTrackNotes.cpp` (`decorateNoteHandle`): `chordfollow::apply(*handle, *this, chordTick)`; the song-global parent offset (`setSongGlobalParentOffset(songOffset)`) is unchanged, so clip detuning is unaffected.
- `include/InstrumentTrack.h:221-224`: `decorateNoteHandle` gains the `chordTick` parameter (declaration and definition changed together; the only caller is `triggerNote` at `InstrumentTrackNotes.cpp:302`).

Siblings checked: `chordfollow::apply` / `followedKey` have this one playback caller (`src/tracks/InstrumentTrackNotes.cpp` only, by fff search). All `noteStartsNow` branches (start, jump/loop chase via `MidiPlayback::chasingNow`, track/clip unmute chase in `InstrumentTrack::play` at `src/tracks/InstrumentTrack.cpp:1083`, and the trimmed clip-start case) funnel through `triggerNote`, so all of them now read the sounding-start chord. Single-clip/pattern playback (`songGlobal == false`) still applies no chord follow, unchanged. Live MIDI input (`InstrumentTrack.cpp:602` acquire path) applies no chord follow, unchanged, and is not a chased clip note. Stacked/arpeggio voices are derived from the decorated handle, so they inherit the corrected key.

Realtime: `std::max` on two integers passed by value; no allocation, lock, log or Qt call added on the audio thread. Undo/commands: none added or changed. Save/load: untouched; no persisted format change.

## Regression test

`tests/src/core/NotePlaybackTest.cpp` / `NotePlaybackTestParts2.h`, new slot `NotePlaybackTest::chasedNoteFollowsTheChordAtThePlayhead()`:

- One note, key 61 at tick 0, length 384, on a track set to follow chords.
- Chord track: C major at tick 0 (length 192), G major at tick 192 (length 192). Key 61 snaps to 60 under C major and to 62 under G major.
- Chase enabled through the existing `transport.midi_options` command (undone at the end, as in `chaseSoundsANotePlaybackStartsInside`).
- Playing from tick 0 must sound 60 (normal path, unchanged); playing from tick 240 (inside the note, after the chord change) must sound 62. Without the fix the chased case sounds 60.
- Deterministic: no sleeps, threads or wall-clock time; it reuses the existing `oneNote`/`playFrom`/`handleKeys` harness and renders fixed periods through the dummy engine. Chord-track state is cleared and chase is undone before the assertions, so a failure cannot leak state into later slots.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-68.r1/logs/`. Builds were `cmake --build build --target <t> -j4 > <log> 2>&1; echo EXIT=$?`; tests were run from `build/tests` as `ctest -R <t> --output-on-failure > <log> 2>&1; echo EXIT=$?` (never piped).

| # | Command | Log | EXIT | Result |
|---|---|---|---|---|
| 1 | build `NotePlaybackTest` (test only, RED) | build-1.log | 0 | built |
| 2 | `ctest -R "^NotePlaybackTest$"` (RED) | test-1.log | 8 | `chasedNoteFollowsTheChordAtThePlayhead` FAIL: Actual (chased) 60, Expected 62 (Parts2.h:264); normal-path 60 passed |
| 3 | build `NotePlaybackTest` (with fix) | build-2.log | 0 | built |
| 4 | `ctest -R "^NotePlaybackTest$"` (GREEN) | test-2.log | 0 | 100% passed |
| 5 | `git diff -- include/InstrumentTrack.h src/tracks/InstrumentTrackNotes.cpp > .../logs/fix.patch` | fix.patch | 0 | 64-line product patch |
| 6 | `git apply -R .../logs/fix.patch` (step 4b revert) | - | 0 | product files back to unfixed; only test files modified |
| 7 | build `NotePlaybackTest` (fix reverted) | build-3.log | 0 | built |
| 8 | `ctest -R "^NotePlaybackTest$"` (fix reverted, step 4b) | test-3.log | 8 | `chasedNoteFollowsTheChordAtThePlayhead` FAIL again |
| 9 | `git apply .../logs/fix.patch` (re-apply) | - | 0 | fix restored |
| 10 | build `NotePlaybackTest` (fix re-applied) | build-4.log | 0 | built |
| 11 | `ctest -R "^NotePlaybackTest$"` (fix re-applied) | test-4.log | 0 | 100% passed |
| 12 | build `zene ChordTrackTest ArticulationPlaybackTest` (header change rebuild) | build-5.log | 0 | built |
| 13 | `ctest -R "^(ChordTrackTest\|ArticulationPlaybackTest)$"` | test-5.log | 0 | both families pass |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gates-1.log | 0 | all 8 gates PASS; complexity and file-length "no new item in your files" |

Registration: `include/InstrumentTrack.h` is an inherited file already listed in `tests/upstream-modifications.txt`; `src/tracks/InstrumentTrackNotes.cpp` is a fork-new split file already in `tests/fork-sources.txt`; the test files are existing test files. The fork-sources/all-sources gates pass (row 14), so no registration list change was needed.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-68` (`submit-check-1.log`): EXIT=0, RESULT: PASS - submit (commits on the branch, working tree clean, report present, tests added or changed, gates PASS), with the five ASK items below answered here. The ALREADY-FIXED/FALSE-POSITIVE item does not apply: the verdict is FIXED on a reproduced real defect (RED above), so no such proof is needed.

- Regression fails reverted and passes with the change: yes - rows 8 (EXIT=8, chased 60 vs expected 62) and 11 (EXIT=0) above, plus the initial RED row 2 (EXIT=8).
- Deterministic: yes - fixed ticks, keys and render periods via the existing `playFrom` harness; no sleeps, threads, or wall-clock timing; chase on/off goes through the existing control command and is undone.
- Fix at the cause and complete: yes - the sounding-start tick is computed in `triggerNote`, the single caller of `decorateNoteHandle`, covering every `noteStartsNow` branch (normal start unchanged because `pos == curStart` there); the only `chordfollow::apply` call site is the one changed. Normal notes read exactly the same chord tick as before (`songOffset + pos`), pinned by the atStart assertion (60).
- No collateral damage: save/load and the song-global detune offset are untouched; single-clip preview and live input behaviour are unchanged; `ChordTrackTest` and `ArticulationPlaybackTest` still pass (row 13) and `zene` rebuilds (row 12).
- Realtime/undo: integer `std::max` and a by-value `tick_t` only; no allocation, lock, wait or log on the audio thread; no control command added; no undo step added.
