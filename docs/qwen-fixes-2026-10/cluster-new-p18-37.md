FIXED

# cluster new-p18-37: MIDI velocity zones ignore the track's base velocity

## Verdict evidence (REAL)
- Before the fix `src/core/InstrumentLayers.cpp:91` (`volumeOfVelocity`, used by `baseTakesNoteOn` at :450) and `src/core/InstrumentMidiParts.cpp:40-43` (used by `noteOnChannel` at :63) divided by the fixed `MidiDefaultVelocity` (63, `include/Midi.h:131`).
- The layer routing path, `src/core/InstrumentLayers.cpp:508`, uses `event.volume(m_owner->midiPort()->baseVelocity())` (`include/MidiEvent.h:143`). `MidiPort::baseVelocity` defaults to 63 and ranges 1..127 (`src/core/midi/MidiPort.cpp:73`).
- With base velocity 100, velocity 100 gives volume 100 on the layer path but 158 on the base-instrument and MIDI-part paths.
- Their one caller, `InstrumentTrack::sendNoteOn` (`src/tracks/InstrumentTrackNotes.cpp:321`), did not pass the base velocity.

## Fix
- `InstrumentLayers::baseTakesNoteOn` gains a trailing `int baseVelocity = MidiDefaultVelocity` parameter. `InstrumentMidiParts::noteOnChannel` gains the same one. Both helpers divide by `std::max(1, baseVelocity)`.
- `InstrumentTrack::sendNoteOn` reads `m_midiPort.baseVelocity()` and passes it to both calls.
- The value is an IntModel read, which is already done on the audio thread (`liveLayersFor`, `NotePlayHandle`). Nothing new allocates, locks or logs.
- With the default base velocity (63) the result is identical to before, so saved projects and existing tests behave as they did.
- No other callers exist (`baseTakesNoteOn` and `noteOnChannel` are called only from `sendNoteOn`, plus tests).
- No control command was added.

## Regression test
`InstrumentRoutingTest::midiPartsUseTheTrackBaseVelocity` (`tests/src/core/InstrumentRoutingTestParts1.h`, slot declared in `InstrumentRoutingTest.cpp`). It is deterministic, with no timing.
- Base velocity 100, velocity 100 -> catch-all part (channel 4), not the loud-only part.
- Base velocity 50 -> loud part (channel 2).
- Default base velocity -> loud part.

Limit: the matching `baseTakesNoteOn` test needs a loadable instrument layer. This build has none: 10 cases of InstrumentLayersCommandsTest skip with "this build exposes no loadable instrument" (`test-1.log`). I left that case out rather than add a skip, so the base-instrument path (`InstrumentLayers.cpp`) is fixed but not covered by a running test. Its conversion is the same one-line expression as the covered MIDI-parts path.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-37.r1/logs)
| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build -j4 --target InstrumentRoutingTest InstrumentLayersCommandsTest` (build-1.log) | 0 |
| RED (4b) | conversion in `InstrumentMidiParts.cpp` temporarily set back to `MidiDefaultVelocity` (the signature is unchanged, so the test compiles); `cmake --build build -j4 --target InstrumentRoutingTest` (build-2-red.log) | 0 |
| RED | `cd build/tests && ctest -R InstrumentRoutingTest --output-on-failure` (test-2-red.log) | 8: `midiPartsUseTheTrackBaseVelocity` Actual 2, Expected 4 (`InstrumentRoutingTestParts1.h:385`) |
| GREEN | fix restored (diff identical to `fix.patch`); `cmake --build build -j4 --target zene InstrumentRoutingTest InstrumentLayersCommandsTest InstrumentLayerZonePublishTest` (build-3-green.log) | 0 |
| GREEN | `ctest -R InstrumentRoutingTest --output-on-failure` (test-3-green.log) | 0, 1/1 passed |
| family | `ctest -R 'InstrumentLayer\|RackZone'` (test-4-family.log) | 8: InstrumentLayersCommandsTest passes. InstrumentLayerZonePublishTest `midiPartsAddRefusedAtTheLimit` and `midiPartsOverLimitSavedListLoadsWhole` fail with "no loadable instrument: build the instrument plugins". RackZoneFeedRunTest, RackZonesTest and RackZoneRoutingTest were not built (not run). |
| gates | `feature_check.py <worktree>` (gates-1.log) | 0, all PASS |

The RED step reverted only the conversion line, not a `git apply -R` of the whole diff, because reversing the signature change would make the test fail to compile rather than fail on its assertion. `fix.patch` holds the full `InstrumentMidiParts.cpp` diff.

The InstrumentLayerZonePublishTest failures are environmental (no instrument plugins built here). I did not run that test on the unfixed tree, so I cannot say whether it failed before my change.

## Other findings
None.

Delegation: Haiku ran the three build/ctest batches (build-1, build-2-red, build-3-green) and reported exit codes and failing names. I checked the RED/GREEN fact against the logs and the restored diff myself.

## Self-check
- Red/green: with the conversion reverted the test fails (`test-2-red.log`, EXIT=8, Actual 2 Expected 4); with the fix it passes (`test-3-green.log`, EXIT=0). Recorded in the table above.
- Deterministic: the test calls `InstrumentMidiParts::noteOnChannel` with fixed key, velocity and base-velocity values. It uses no clock, thread, sleep or random value.
- Complete: the other conversion site and its only caller are both changed. A search for `MidiDefaultVelocity` shows the remaining uses are unrelated: Sfxr and the piano preview, and `ControlCommandsLibraryClips.cpp:139`, which takes a velocity default for a library clip. `liveLayersFor` (`InstrumentLayers.cpp:508`) already used the base velocity and is untouched.
- No collateral damage: the new parameters default to `MidiDefaultVelocity`, which equals the default `baseVelocity` (63), so default tracks and old projects behave as before. No save-format change, and no limit or check was added. The `std::max(1, ...)` guard only prevents a divide by zero, because the model's minimum is 1. Existing `InstrumentRoutingTest` cases (24) still pass.
- Verdict is FIXED, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.
