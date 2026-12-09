FIXED

## Verdict
REAL, fixed. Standard (non-MPE) MIDI note-offs carrying a positive release velocity had it dropped.

## Evidence (pre-fix)
- `src/tracks/InstrumentTrack.cpp:410` (pre-fix `captureMpeReleaseVelocity`) returned -1 unless `MpeExpression::isEnabled()` and the channel was an MPE member channel, so `releaseLiveNote()` never called `setReleaseVelocity()` for an ordinary note-off. The note therefore kept release velocity unset (-1) and playback sent 0 instead of the velocity the keyboard sent.
- The existing test slot `noteOffVelocityIsCapturedOnTheReleasedNote` even asserted this dropped behaviour ("With MPE disabled the same stream captures nothing", expecting -1/0 at old lines 239-246).

## Fix
- `src/tracks/InstrumentTrack.cpp:410` `captureReleaseVelocity()` (renamed from `captureMpeReleaseVelocity`): drops the MPE-enabled and member-channel gates; still returns -1 for non-note-off events and for velocity <= 0, and converts a positive velocity with the existing exact-inverse `Note::releaseVelocityFromMidi(velocity, midiPort()->baseVelocity())` (`:431`).
- `include/InstrumentTrack.h:461-468`: declaration and docs renamed/updated to match (declaration and definition changed together).
- Channel/note identity retained in the caller, unchanged: `src/tracks/InstrumentTrack.cpp:537` stamps only when `note->midiChannel() == event.channel()`, on the live note resolved under the engine guard (`:530-542`); a note-off for an unheld key returns before any of this (`playingNote()` check in `releaseLiveNote`) and stamps nothing on a clip note.

## Siblings / other paths checked
- Note-on velocity 0 fall-through into the MidiNoteOff case in `processInEvent`: velocity is 0, so still no capture (asserted by the pre-existing zero-on leg, passing).
- Layers: `InstrumentLayers::forwardInEvent` forwards the same event to nested layer tracks' `processInEvent` (`src/core/InstrumentLayers.cpp:492`), so layer notes get the same capture; the synthetic stolen-note note-off at `:519` carries velocity 0 and captures nothing, as before.
- Input transform: `handleInputTransform` re-enters `processInEvent` with the transformed event (`src/tracks/InstrumentTrackNotes.cpp:166`), velocity preserved.
- Clip notes: a note-off with no live input note on the key stamps nothing (`releaseVelocityIsNotHandedToAClipNote`, passing in the family run).
- Realtime: the change only removes two boolean checks from a pure integer conversion already on this path; no allocation, lock, logging or Qt call added on the audio/input thread. No new control commands. No saved-format change: a captured value uses the pre-existing optional `relvel` attribute (`src/core/Note.cpp:614`), velocity-0/unset notes save and load exactly as before, and old projects without `relvel` still load as -1.

## Regression test
`tests/src/core/MpeInputPathTest.cpp::standardMidiNoteOffVelocityIsCapturedWithoutMpe` (new): MPE off, master channel, note-off velocity 72 -> `releaseVelocity()==72`, `midiReleaseVelocity()==72`, save->load round trip; MPE on but master (non-member) channel 80 -> captured; velocity 0 -> still -1/0; note-off on a different channel -> -1 (identity check retained). Also updated the MPE-disabled leg of `noteOffVelocityIsCapturedOnTheReleasedNote` to expect the captured velocity (96) instead of the old dropped-value expectation, and the stale `captureMpeReleaseVelocity` comment in `tests/src/core/MpePlaybackTest.cpp:389`.

## Commands and EXIT codes (logs in .../runs/new-p16-87.r1/logs)
| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target MpeInputPathTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED test | `ctest -R '^MpeInputPathTest$' --output-on-failure > logs/test-1-red.log 2>&1` (from build/tests) | 8 (FAIL: releaseVelocity -1 vs 72 at MpeInputPathTest.cpp:277, and -1 vs 96 at :248) |
| GREEN build | `cmake --build build --target zene MpeInputPathTest MpePlaybackTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^(MpeInputPathTest\|MpePlaybackTest)$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 (2/2 passed) |
| 4b revert | `git diff -- src/tracks/InstrumentTrack.cpp include/InstrumentTrack.h > logs/fix.patch` then `git apply -R logs/fix.patch` | 0 / 0 |
| 4b build (reverted) | `cmake --build build --target MpeInputPathTest -j4 > logs/build-3-reverted.log 2>&1` | 0 |
| 4b test (reverted) | `ctest -R '^MpeInputPathTest$' --output-on-failure > logs/test-3-reverted.log 2>&1` | 8 (same 2 FAILs) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b build (restored) | `cmake --build build --target zene MpeInputPathTest MpePlaybackTest -j4 > logs/build-4-restored.log 2>&1` | 0 |
| 4b test (restored) | `ctest -R '^(MpeInputPathTest\|MpePlaybackTest)$' --output-on-failure > logs/test-4-restored.log 2>&1` | 0 (2/2 passed) |
| Family build | `cmake --build build --target MpeExpressionTest MpeNoteStorageTest MpeStreamSnapshotTest MpeSynthExpressionTest MpeInputActionTest PianoRollRecordTest -j4 > logs/build-5-family.log 2>&1` | 0 |
| Family test | `ctest -R '^(MpeExpressionTest\|MpeInputPathTest\|MpeNoteStorageTest\|MpeStreamSnapshotTest\|MpePlaybackTest\|MpeSynthExpressionTest\|MpeInputActionTest\|PianoRollRecordTest)$' --output-on-failure > logs/test-5-family.log 2>&1` | 0 (8/8 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1` | 0 (RESULT: PASS, all 8 gates PASS) |

Files changed: `src/tracks/InstrumentTrack.cpp`, `include/InstrumentTrack.h`, `tests/src/core/MpeInputPathTest.cpp`, `tests/src/core/MpePlaybackTest.cpp`, `tests/upstream-modifications.txt` (registration entries for the header, the .cpp and the test file), and this report.

## Self-check
- ? Regression test FAILS with product change reverted and PASSES with it: yes. Reverted (`git apply -R logs/fix.patch`, EXIT=0), rebuilt (EXIT=0), `ctest -R '^MpeInputPathTest$'` EXIT=8 with FAILs `-1 vs 96` (MpeInputPathTest.cpp:248) and `-1 vs 72` (:277) in `logs/test-3-reverted.log`; restored (`git apply`, EXIT=0), rebuilt (EXIT=0), same family ctest EXIT=0, 2/2 passed in `logs/test-4-restored.log`. The pre-fix RED run was also EXIT=8 (`logs/test-1-red.log`).
- ? Deterministic, no wall-clock/sleeps/races: yes. The slot drives `InstrumentTrack::processInEvent` directly with injected `MidiEvent`s on the test thread (the same seam the neighbouring slots use); no timing, thread or sleep is involved, and assertions read the released handle synchronously after the note-off call.
- ? Fix at the cause and complete, every caller/sibling checked: yes. The only caller of the renamed helper is `releaseLiveNote` (`src/tracks/InstrumentTrack.cpp:530`), whose channel-identity gate (`:537`) and live-slot resolution are unchanged. Siblings checked: note-on-velocity-0 fall-through (velocity 0, no capture), layer forwarding (`src/core/InstrumentLayers.cpp:492`, synthetic stolen note-off `:519` is velocity 0), input-transform re-entry (`src/tracks/InstrumentTrackNotes.cpp:166`), and clip notes (no live slot, nothing stamped; `releaseVelocityIsNotHandedToAClipNote` passes). Family run 8/8 passed (`logs/test-5-family.log`, EXIT=0).
- ? No collateral damage / old projects load as before: yes. No format change and no new limit/check added; a positive velocity was previously dropped and is now stored through the pre-existing `Note::setReleaseVelocity`/`relvel` path (`src/core/Note.cpp:278,614`), while velocity-0 and unset notes are byte-identical to before (asserted -1/0 in the new slot). Removing the two gates cannot reject any caller; the conversion clamps via `releaseVelocityFromMidi` as before.
- ? ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable — verdict is FIXED (REAL). Pre-fix evidence is the gate at old `src/tracks/InstrumentTrack.cpp:412-416` plus the RED output above.

## Other findings
None.
