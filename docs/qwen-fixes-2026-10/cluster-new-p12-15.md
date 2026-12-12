FIXED

# Cluster new-p12-15 — chord.track_write could overflow converting song positions to clip positions

## Verdict and evidence

REAL. `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`). Before the fix `chordTrackWrite` passed
`startPosition().getTicks() + startTimeOffset().getTicks()` (both `tick_t`) as the note origin and
`writeTrackChords` computed `event.pos - clipNoteOrigin` in `tick_t`
(old `src/core/ControlCommandsChordWrite.cpp:116,159-160`). Both sides are reachable near the limit:
`chord.set` accepts `pos` up to `MaxSchemaInteger` = 2147483647 (`include/ControlChordSupport.h:61`,
`src/core/ControlChordSupport.cpp:261`), and `clip.slip` accepts negative offsets
(`tests/src/core/LinkedClipGroupEditsTest.cpp:186`). With event 2147483600 and slip -96 the difference is
2147483696, which wrapped negative; `appendNote` (`src/core/ChordProgression.cpp:145`) then clamped it to 0, so
the chord was written at the clip start instead of anywhere near where it belongs.

Fix (`src/core/ControlCommandsChordWrite.cpp`): `clipNoteOrigin()` and `clipLocalPos()` compute in `qint64`;
`checkChordPositions()` refuses (`ControlErrorKind::Refused`) a track with a sounding chord whose clip-local
position does not fit a `tick_t`. The check runs before `beginClipWrite`, so a refusal leaves the clip untouched
(no journal checkpoint, no `replace` clearing). `writeTrackChords` casts back to `tick_t` only after that check.
In-range positions, including negative ones (an event before the clip start, still clamped by `appendNote`),
behave exactly as before. Events whose chord name no longer resolves produce no notes and are not checked.
No new command, no audio-thread code. `chord.progression_generate` does not use a clip origin, so no sibling path.

Test: `ControlChordWriteTest::aClipLocalPositionThatOverflowsIsRefused` (`tests/src/core/ControlChordWriteTest.cpp`).
Event at 2147483600, clip at 0, slip -96, one pre-existing note; asserts the write is refused (`Refused`) and the
clip still holds only its original note.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-15.r1/logs)

Order note: I wrote the fix before the test, so the RED run is the step-4b reverse-patch run.

| Step | Command | EXIT |
|---|---|---:|
| Save and reverse product patch | `git diff -- src/core/ControlCommandsChordWrite.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| Build, fix reversed | `cmake --build build --target zene ControlChordWriteTest -j4 > $L/build-red.log 2>&1` | 0 |
| RED | `cd build/tests && ctest -R ControlChordWriteTest --output-on-failure > $L/test-red.log 2>&1` | 8 |
| Restore patch | `git apply $L/fix.patch` | 0 |
| Build with fix | `cmake --build build --target zene ControlChordWriteTest ControlChordCommandsTest ChordProgressionTest -j4 > $L/build-green.log 2>&1` | 0 |
| Chord family | `ctest -R Chord --output-on-failure > $L/test-green.log 2>&1` | 8 |
| GREEN | `ctest -R '^ControlChordWriteTest$' --output-on-failure > $L/test-green2.log 2>&1` | 0 |
| Gates | `python3 .../feature_check.py <worktree> > $L/gates.log 2>&1` | 0 |

RED log: `Totals: 9 passed, 1 failed`; failing slot `aClipLocalPositionThatOverflowsIsRefused`,
`'!written.ok' returned FALSE` at ControlChordWriteTest.cpp(313).
The Chord-family run exited 8 only because ChordTrackTest, ChordDetectTest and ChordProgressionPanelTest were
"Not Run" (executables not built, since I did not build them and did not touch their code); the 4 that were built
passed: ChordProgressionTest, ControlChordCommandsTest, ControlChordWriteTest, ControlChordProgression.

Gate table: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity, file-length all PASS; RESULT: PASS. (`tests/fork-sources.txt:1757` already lists the file.)

## Other findings

- `layOutChord` can still produce `pos + length` beyond `INT32_MAX` for a chord that begins near the limit
  (Block note length is up to `span`); not changed here.

Delegation: Haiku ran every build, ctest (red, green, green again) and feature_check in both rounds; I wrote the code and report and checked gates.log and git status myself.

## Round 2 (complexity ratchet)

Round 1 was sent back: `chordTrackWrite` had CCN 11 (new over target). It is now split into `readTrackWriteArgs`,
`vetTrackWrite` (resolve clip, 64-bit origin, `checkChordPositions`) and `trackWriteResult` in
`src/core/ControlCommandsChordWrite.cpp`; behaviour and argument-error order (pattern, velocity, length) are unchanged.
Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-15.r2/logs` (`$L`); the patch is the whole product diff against base 3f0657056d.

| Step | Command | EXIT |
|---|---|---:|
| Build with fix | `cmake --build build --target zene ControlChordWriteTest -j4 > $L/build-green.log 2>&1` | 0 |
| GREEN | `cd build/tests && ctest -R '^ControlChordWriteTest$' --output-on-failure > $L/test-green.log 2>&1` | 0 |
| Reverse whole product change | `git diff 3f0657056d -- src/core/ControlCommandsChordWrite.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| Build, reversed | `cmake --build build --target zene ControlChordWriteTest -j4 > $L/build-red.log 2>&1` | 0 |
| RED | `ctest -R '^ControlChordWriteTest$' --output-on-failure > $L/test-red.log 2>&1` | 8 |
| Restore | `git apply $L/fix.patch` | 0 |
| Rebuild | `cmake --build build --target zene ControlChordWriteTest -j4 > $L/build-green2.log 2>&1` | 0 |
| GREEN again | `ctest -R '^ControlChordWriteTest$' --output-on-failure > $L/test-green2.log 2>&1` | 0 |
| Gates | `python3 .../feature_check.py <worktree> > $L/gates.log 2>&1` | 0 |

RED: `Totals: 9 passed, 1 failed`; `aClipLocalPositionThatOverflowsIsRefused() '!written.ok' returned FALSE` (ControlChordWriteTest.cpp:313).
Gates: all eight PASS (complexity: no new item in your files), RESULT: PASS.

## Self-check

- RED/GREEN: with the product patch reversed, `ctest -R ControlChordWriteTest` EXIT=8 (`aClipLocalPositionThatOverflowsIsRefused`
  fails, `test-red.log`); with it restored, `ctest -R '^ControlChordWriteTest$'` EXIT=0 (`test-green2.log`). The test builds
  against code on the branch base (only existing commands: chord.set, clip.slip, chord.track_write), so the red is a behaviour failure.
- Deterministic: fixed injected values (event pos 2147483600, slip -96); no timing, sleeps or threads.
- Cause and completeness: the only two `tick_t` operations on the origin (sum of start and slip offset, and event.pos minus origin)
  are now 64-bit; the narrowing cast happens once, after the range check. `chord.progression_generate` takes its positions from the
  request (`tick`, validated in ChordProgression.cpp:288 ff.) and never uses a clip origin, so it has no such conversion.
- Collateral: in-range positions (including negative, clamped by `appendNote`) are unchanged, as the existing slip/arrangement tests
  still pass; the refusal fires only for a position that could not be represented anyway. No saved-data or format change.
  No other caller legitimately exceeds it, since the value feeds a `TimePos` of `tick_t` width.
- Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
- Siblings: chord.clear, chord.detect, chord.detect_to_track, chord.follow_set, chord.get_state, chord.progression_list, chord.remove
  and chord.set do not convert song to clip positions (chord.set/remove edit the song-time chord track; unchanged).
  chord.progression_generate: see above, unaffected. chord.track_write is the changed command.
