FIXED

# Cluster 5582 - editing an existing global automation clip can lose the edit on save

## Verdict: REAL

- The hidden global track is not saved: `TrackContainer::addTrack()` refuses `Track::Type::HiddenAutomation` (`src/core/TrackContainer.cpp:321`), so the song's `tracks()` (what `saveState` writes) never lists it; `DataFile::upgrade_noHiddenAutomationTracks` (`src/core/DataFile.cpp:2296`) deletes it from old files.
- Clips still land on it: `AutomationClip::globalAutomationClip()` (`src/core/AutomationClip.cpp:1459`), reached from the legacy inline-automation load path (`src/core/AutomatableModel.cpp:348`) and the song/meter resets.
- `control::automationTracks()` appends that track (`src/core/ControlAutomationSupport.cpp:234`), so `existingAutomationClip()` can return such a clip, and `automationClipForModel()` returned it unchanged. The header said the global track "is deliberately not used", but only for models with no clip.
- Siblings that edit only an existing clip took the same lookup: `automation.remove_point` and `automation.clear` (`ControlCommandsAutomationEdit.cpp`), `automation.set_curve` (`ControlCommandsAutomationLanes.cpp`), `automation.move_point` (`ControlCommandsAutomationTools.cpp`), `automation.ramp_set` (`ControlCommandsAutomationRamp.cpp`; the sample-accurate flag is saved). `automation.record_mode_set` was left alone: the record flag is not serialised, so nothing is lost on save.

## Fix

- `automationClipForModel` (add_point, draw_shape, transform, thin, write_to_end, controller convert, all through `automationClipForEdit`): an existing clip on the hidden track is no longer returned. A new clip on a regular saved AutomationTrack is created and seeded from it (`copyClipState`: points, shape, flags through the clip's own XML, and every live target). `created` is true, so the existing "created track" action step applies: still one undo step, and undo removes the new track, which returns the model to the untouched global clip. The global clip stays; a clip on a regular track already takes priority over a global one (`AutomationTrackTest::testGlobalAutomation`).
- The five existing-clip-only commands refuse such a clip with `refused` and a message naming the hidden global automation track and pointing at `automation.add_point`. They record nothing and create no track.
- New helpers `automationClipIsUnsaved` and `unsavedAutomationClipRefusal` in `ControlAutomationSupport.{h,cpp}`. No control command added; nothing on the audio thread changed (control-thread code only; `addObject` keeps its own change guard).
- Old projects load as before: nothing in loading or saving changed.

## Regression tests (`tests/src/core/AutomationWriteToEndTest.cpp`)

- `addPointOnAGlobalClipMovesTheCurveToASavedTrack`: add_point on a model with a global clip yields a clip on a track in the song's track list, with the old points kept; one `control.undo` returns to the global clip.
- `editsOfAGlobalOnlyClipAreRefused`: the five commands are refused with the message, the global clip is unchanged and no track appears.
No timing, sleeps or races.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5582.r1/logs)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target tripleoscillator zene AutomationWriteToEndTest -j4` | 0 | build-red-3.log |
| RED | `ctest -R '^AutomationWriteToEndTest$' --output-on-failure` (build/tests) | 8 (2 FAIL: `edited != global` at :178, `!refused.ok` for automation.remove_point at :217) | test-red-3.log |
| GREEN build | same target list plus the family targets | 0 | build-green-1.log |
| GREEN | `ctest -R '^AutomationWriteToEndTest$'` | 0 | test-green-1.log |
| Family | `ctest -R '^(ControlAutomationModesTest\|AutomationLanesTest\|AutomationLaneChildrenTest\|AutomationTrackTest\|AutomationThinTest\|MixerStripTest)$'` | 0 (6/6) | test-family-1.log |
| 4b reverse | `git diff -- src include > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b RED | rebuild (build-4b-red.log, EXIT 0), `ctest -R '^AutomationWriteToEndTest$'` | 8 (same two FAIL) | test-4b-red.log |
| 4b re-apply | `git apply logs/fix.patch` | 0 | |
| 4b GREEN | rebuild (build-4b-green.log, EXIT 0), `ctest -R '^AutomationWriteToEndTest$'` | 0 | test-4b-green.log |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | 0, RESULT: PASS | gates-1.log |

Note: the first RED attempts failed for a missing prerequisite (the `tripleoscillator` plugin was not built; build-red-1.log compile error in my test, test-red-2.log "plugin not found"), not for the bug; the RED/GREEN evidence above is after `--target tripleoscillator`.

## Unverified

TSan does not run on this box. No race is added: the new code runs on the control thread and uses `addObject`, which takes the engine change guard.

## Other findings

None.

Delegation: Haiku ran every build and ctest (red, green, family, 4b red/green with the patch re-apply); I wrote the test and fix and checked the logs.

## Self-check

- **Fails reverted, passes with the fix:** step 4b above. With `git apply -R logs/fix.patch` and a rebuild, `ctest -R '^AutomationWriteToEndTest$'` exited 8 (test-4b-red.log: `edited != global` at AutomationWriteToEndTest.cpp:178, `!refused.ok` for automation.remove_point at :217). After `git apply logs/fix.patch` and a rebuild it exited 0 (test-4b-green.log).
- **Deterministic:** both tests drive the commands synchronously on one thread with fixed tick positions and values (0.25 / 0.75 raw, ticks 0, 192, 384); no clock, sleep, thread or random input.
- **Complete, siblings consistent:** every command that obtains an automation clip was checked. Through `automationClipForEdit`, hence the new migration: add_point, draw_shape, transform, thin, write_to_end, controller convert. Existing-clip-only and persisting an edit, hence the refusal: remove_point, clear, set_curve, move_point, ramp_set. Not affected: get_state, ramp_get, last_touched (read only); record_mode_set (the record flag is not written by `AutomationClip::saveSettings`, so no edit is lost); mode_set (the mode is a property of the model, saved with it); add_trim and lane_add (`createLane`, ControlCommandsAutomationLanes.cpp:69, always make a new clip on a regular saved track and never touch an existing one); lanes_set_collapsed, editor_mode, latency_compensation (no clip curve is edited).
- **No collateral damage:** loading and saving are untouched, so old projects load exactly as before. The new refusal fires only for a clip on the hidden global track, which never reaches a saved file. The family run (ControlAutomationModesTest, AutomationLanesTest, AutomationLaneChildrenTest, AutomationTrackTest, AutomationThinTest, MixerStripTest) passed 6/6 (test-family-1.log, EXIT 0). The global clip is left in place by the migration, so undo restores the exact prior state.
- **Verdict is REAL**, so the ALREADY-FIXED / FALSE-POSITIVE item does not apply.

## Round 2: complexity ratchet (sent back by the external check)

The external check reported `RATCHET REGRESSION: new function over target: lmms::movePoint@149-197@src/core/ControlCommandsAutomationTools.cpp (CCN 11)`. My round-1 refusal line was the 11th decision in `movePoint`. Fix: the destination/value/occupied-tick validation moved verbatim into a new helper `moveRefusal` (`ControlCommandsAutomationTools.cpp`, before `movePoint`), called once; the check order (destination before the clip, range, occupied tick) and every message are unchanged. Counting decisions by hand: `movePoint` is now CCN 8 (resolve, unsaved refusal, origin ternary, not-found `if` with two `||`, refused `if`, plus 1), `moveRefusal` is CCN 4. `lizard` is not installed on this box (`bash tests/complexity-gate.sh` exit 2: "lizard is not installed"), so the exact tool figure is unverified here; `feature_check.py` reports its complexity gate PASS (gates-1.log) but it passed in round 1 too, so I rely on the hand count.

Round-2 commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5582.r2/logs; fix.patch is `git diff 3436a808b6 HEAD -- src include`):

| Step | Command | EXIT | Log |
|---|---|---|---|
| GREEN build | `cmake --build build --target zene tripleoscillator AutomationWriteToEndTest ControlAutomationModesTest AutomationLanesTest AutomationLaneChildrenTest AutomationTrackTest AutomationThinTest MixerStripTest -j4` | 0 | build-green-1.log |
| GREEN | `ctest -R '^AutomationWriteToEndTest$' --output-on-failure` (build/tests) | 0 | test-green-1.log |
| Family | `ctest -R '^(ControlAutomationModesTest\|AutomationLanesTest\|AutomationLaneChildrenTest\|AutomationTrackTest\|AutomationThinTest\|MixerStripTest)$'` | 0 (6/6) | test-family-1.log |
| 4b reverse | `git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b RED | rebuild (build-4b-red.log, EXIT 0), `ctest -R '^AutomationWriteToEndTest$'` | 8 (`edited != global` at AutomationWriteToEndTest.cpp:178; `!refused.ok` for automation.remove_point at :217) | test-4b-red.log |
| 4b re-apply | `git apply logs/fix.patch`, then `git status --short` printed nothing | 0 | |
| 4b GREEN | rebuild (build-4b-green.log, EXIT 0), `ctest -R '^AutomationWriteToEndTest$'` | 0 | test-4b-green.log |
| Gates | `python3 .../qwen/feature_check.py <worktree>` | 0, RESULT: PASS | gates-1.log |

Delegation (round 2): Haiku ran the green build, the test family and the 4b reverse/re-apply cycle; I made the refactor and read the logs and the gate table.
