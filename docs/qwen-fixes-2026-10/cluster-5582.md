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
