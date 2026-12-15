FIXED

# Cluster new-p8-190

The finding was real. Reversing the playback implementation to `8e48d6bd35` left all 32 voices reserved after all 32 one-frame samples ended. The regression reported that failure at `tests/src/core/RackZoneFeedRunTest.cpp:432`.

## Playback and review checkpoints

- `src/core/RackZoneInputs.cpp:43–63` reports when the sample ends or its release fade finishes. `playVoice` records completion and releases the owner in the same period at `src/core/RackZoneInputs.cpp:209–215`. On subsequent periods a matching mark returns false before voice acquisition at `src/core/RackZoneInputs.cpp:190–205`.
- `include/RackZoneMarks.h:22–30` defines the four fixed `(rack, generation)` entries. `src/core/NotePlayHandle.cpp:72` initializes the entries and `src/core/NotePlayHandle.cpp:820–835` reconstructs pooled handles for each new note. `src/core/RackZoneFeed.cpp:85–105` attaches the set to `RackZoneNote`. The pool completion table and its helpers from round 2 are gone.
- Round 2 weakened `RackZoneRoutingTest` by removing the three `QCOMPARE` assertions flagged by the external check. The diff from `8e48d6bd35` now preserves the four requested assertions verbatim. The ramp has 1024 PCM frames with a step of 32 and the test expects `f / 1024.0f`. The flat playable sample has `4 * fpp` frames. See `tests/src/core/RackZoneRoutingTest.cpp:74–97,235–245,326–351`.
- `tests/src/core/RackZoneFeedRunTest.cpp:423–457` checks that the 33rd one-frame note renders audio and leaves the pool free. It advances one period and checks that the first held note produces silence in both channels and acquires no voice.
- `tests/upstream-modifications.txt:6415–6416` lists `include/NotePlayHandle.h` and `src/core/NotePlayHandle.cpp` with reasons. `tests/fork-sources.txt:1388` and `tests/all-sources.txt:785` list `include/RackZoneMarks.h`.

## Test matrix

| Path | Evidence |
| --- | --- |
| Normal playback and note removal | `aZoneSampleLoadsAndPlays` checks the ramp and the 1, 1, 0 voice counts. The feed test also exercises routing a loaded sample in place of an instrument buffer. |
| Invalid playback step | `aNoteWithoutAPlayableStepIsNotVoiced` checks zero, negative and non-finite pitch, a zero-rate sample, and recovery to a playable pitch. |
| Exhaustion | `aSpentSampleReleasesItsVoiceForTheNextNote` exercises finished voices and the 33rd one-shot. `aSoundingVoiceIsNotTakenForANewNote` still rejects the extra note while all 32 voices are sounding. |
| Reconfiguration and note reuse | `aRewireKeepsASoundingZoneVoice` checks graph rewiring. `aMovedHeldNotePlaysTheNewRacksSample` uses two racks and returns to the first. `aReusedHandlePlaysItsSampleAgain` reconstructs a note at the same address. |
| Realtime | `zonedNotesAllocateNothing` covers zone rendering and delivery. The new mark and release path uses fixed storage and bounded atomic operations. |
| Builds | The configured Linux x86-64 build uses Qt 6.12.0. The change uses C++20 standard-library types. Qt 5, MSVC and TSan were outside this local run. |

## Commands and results

`logs` below denotes `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-190.r3/logs`. Builds ran from the worktree and CTest ran from `build/tests` with the configured offscreen environment.

| Command | Log | EXIT |
| --- | --- | ---: |
| `ctest -N -R Rack` | `test-11-inventory.log` | 0 |
| `git diff 8e48d6bd35 -- src/core/RackZoneInputs.cpp > logs/fix-16.patch` | `reversal-16.log` | 0 |
| `git apply -R logs/fix-16.patch` | `reversal-17-apply-red.log` | 0 |
| `cmake --build build -j4 --target zene RackZoneFeedRunTest RackZoneRoutingTest RackZonesTest` | `build-16-red.log` | 0 |
| `ctest -R RackZone --output-on-failure` | `test-12-red.log` | 8 |
| `git apply logs/fix-16.patch` | `reversal-18-apply-green.log` | 0 |
| `cmake --build build -j4 --target zene RackZoneFeedRunTest RackZoneRoutingTest RackZonesTest RackMacrosTest RackTest RackMenuTest RackDeferredLifetimeTest DrumRackPadsTest EffectRackAddTest ZeneRackTest DrumRackPanelTest` | `build-17-green.log` | 0 |
| `ctest -R RackZone --output-on-failure` | `test-13-green.log` | 0 |
| `ctest -R Rack --output-on-failure` | `test-14-green-family.log` | 0 |
| `ctest -V -R '^RackZone(FeedRun\|Routing)Test$'` | `test-15-green-slots.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-190` | `gates-3.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --worktree /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-190 --base 8e48d6bd35` | `submit-extra-1.log` | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-190 new-p8-190` | `submit-check-6.log` (initial branch) | 0 |

The playback reversal uses the complete base-to-branch diff of `RackZoneInputs.cpp`. Keeping the committed header layout gives the same ABI to the existing plugin modules in both builds. The red run reported “every sample ran out, yet 32 of 32 voices are still reserved” in `aSpentSampleReleasesItsVoiceForTheNextNote`. It also found one reserved voice where `aMovedHeldNotePlaysTheNewRacksSample` expected zero. `RackZonesTest` and `RackZoneRoutingTest` passed in that run.

The restored build passed all 13 Rack targets, including the drum rack project round-trip tests. The verbose run independently reports a pass for the 33rd-note regression, the two-rack return test and the allocation check, which reported `allocations=0`.

`gates-3.log` records eight passing gates, including complexity and file length. `submit-extra-1.log` confirms that the existing checkpoint commits pass the same weakening, registration and ratchet check that rejected round 2. The final-commit rechecks are recorded in `submit-check-7.log` and `submit-extra-2.log`.

## Self-check

1. **Red and green.** The reversal reproduces the voice leak at `RackZoneFeedRunTest.cpp:432` with CTest exit 8. Restoring the product code and rebuilding yields CTest exit 0 for the same three RackZone targets.
2. **Determinism.** `tests/src/core/RackTestSupport.h:213–215` stops background rendering. `RackZoneFeedRunTest.cpp:413–457` starts MIDI notes synchronously, injects a one-frame sample and drives `playVoice` and `endPeriod` directly. The test uses a sample count and a period boundary, with no wall-clock dependency.
3. **Cause, callers and siblings.** `AudioBusHandle.cpp:237–247` uses a stable play-handle list and a feed for one mixer channel. `RackZoneFeed.cpp:85–105,119–160` attaches the mark set, reads it on the loaded-sample path and releases claimed note buffers even when their sample is spent. `RackZoneInputs.cpp:102–106,124–152,225–240` still handles pool clearing, active voice reuse, exhaustion and voices that lose their note. `Rack.cpp:99–104,178–184,324–329` covers graph rewiring and period cleanup. The engine joins bus jobs before disposing finished handles at `AudioEngine.cpp:1151–1174`. The audio path adds bounded atomic reads and writes on the note and an atomic owner release. The rack identity is assigned at pool construction. No new allocation, deallocation, lock, wait or logging runs on the audio path.
4. **Compatibility and bound.** The marks are transient note playback state. The diff is confined to that path and the regression fixtures, with the persistence, undo and command code outside the change. The Rack family includes `ControlDrumRackPads` and `ControlDrumRackChains`, which passed their project save and reopen scenarios (`tests/CMakeLists.txt:8273–8294`). The requested four-entry set is per note, so one note cannot evict another note's marks. If the same held note finishes samples on more than four distinct racks, the fifth can overwrite the first entry and a return to the displaced rack can replay its sample (`RackZoneInputs.cpp:183–187`). This bound follows the review checkpoint. The reconfiguration test covers the two-rack return path.
5. **Verdict evidence.** `FIXED` is supported by the reproduced base behavior and the restored implementation above.
