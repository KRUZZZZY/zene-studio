FIXED

# gui-1129: arming a sample track and pressing Record leaves no clip

## Verdict and evidence

REAL. The sample track's arm button (`src/gui/tracks/TrackOperationsWidget.cpp:129-145`) runs `track.set_arm`, which only
starts a route capture that writes a take WAV (`src/core/ControlCommandsArrangementState.cpp:254-318`, header comment
`:117-140`). Nothing turned that into a clip on the track. The only path that lands a take on the arrangement is a clip
armed through `clip.set_record` (`src/core/ControlCommandsClipRecord.cpp:40-112`; `SampleTrack::play`
`src/tracks/SampleTrack.cpp:202-217` claims the armed clip's take; `SampleClip::acceptRecordedTake`
`src/core/SampleClip.cpp:304-333` installs it). A fresh sample track has no clip, so Record on an armed track
produced no clip and no waveform. Luna's reading (the commands are documented as separate paths) is right about the
commands, and the commands stay as they are; the missing piece was the hand-off from the armed track to a clip.

## Fix

`armedtrack::prepareRecordClips` (new: `include/ArmedTrackRecordClips.h`, `src/core/ArmedTrackRecordClips.cpp`) is
called from `Song::startSongPlayback` (`src/core/Song.cpp`, before `requestChangeInModel`) when the pass records. For every
song track that is a sample track, is route-armed (`control::trackRecordArmed`, the query the arm button uses) and
has no clip already armed to record, it creates a clip at the play position, gives it one bar of length, and arms it
with `SampleClip::setRecord(true)`. From there the existing clip-record machinery takes over (main-thread take
preparation in `SampleClip::prepareRecordTake`, take installed on stop, clip disarmed by `acceptRecordedTake`).

- Undo: the track is checkpointed once before the clip exists and its journalling is held off while the clip is armed
  (the arm would otherwise add a second checkpoint), so one undo takes the new clip back
  (`oneUndoTakesTheRecordClipBack`).
- A track holding a clip the user armed keeps its take there and gets no extra clip (`recordKeepsTheClipTheUserArmed`);
  an unarmed track is untouched (`recordLeavesAnUnarmedSampleTrackAlone`).
- No control command added, no command description changed; `track.set_arm` and `clip.set_record` behave as before. The
  route capture still runs and writes its WAV.
- Audio thread: the hook runs on the main thread inside `startSongPlayback`, before the render thread sees the
  transport running. Nothing new runs per period.
- Saved projects: nothing is serialized differently; the clip appears only when a record pass starts on an armed track.
- Not verified: a real capture device. The Dummy device records silence, so the take of the new clip is silent. The
  take path itself is the existing, already-tested clip-record path.

## Regression test

`tests/src/core/ArmedTrackRecordClipTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`).
No sleeps or timing: it drives `Song::playAndRecord()` / `stop()` and reads the model.

## Commands (copied from my logs)

- Regenerate stale build tree: `cmake --build build --target rebuild_cache` EXIT=0 (`configure-2.log`)
- GREEN build: `cmake --build build --target ArmedTrackRecordClipTest -j4` EXIT=0 (`build-green-2.log`)
- GREEN test: `cd build/tests && ctest -R ArmedTrackRecordClipTest --output-on-failure` EXIT=0, 6/6 (`test-green-1.log`, `test-green-verbose.log`)
- 4b: `git diff -- src/core/Song.cpp > logs/hook.patch` (copied to `fix.patch`), `git apply -R logs/hook.patch` EXIT=0
- RED build (hook reversed): `cmake --build build --target ArmedTrackRecordClipTest -j4` EXIT=0 (`build-red-1.log`)
- RED test: `cd build/tests && ctest -R ArmedTrackRecordClipTest -V --output-on-failure` EXIT=8 (`test-red-1.log`):
  `recordGivesAnArmedSampleTrackAClipToRecordInto` FAIL "Actual (clips): 0 / Expected (1): 1" at
  `ArmedTrackRecordClipTest.cpp:143`; `oneUndoTakesTheRecordClipBack` FAIL "Actual: 0 / Expected: 1" at `:196`
- Re-apply: `git apply logs/hook.patch` EXIT=0; Song.cpp shows 3 insertions again
- Family (rebuilt with the fix): `cmake --build build --target ArmedTrackRecordClipTest ControlArmReversibilityTest UndoHonestyTest ControlTrackRouteNoSongTest RecordingRealtimeTest RecordingLatencyTest SampleClipRecordTeardownTest RecordToolsTest -j4` EXIT=0;
  `cd build/tests && ctest -R "<those eight>" --output-on-failure` EXIT=0, 8/8 passed (`test-family-1.log`)
- `cmake --build build --target zene -j4` EXIT=0 (`build-zene-1.log`)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (all eight rows PASS, `gates-1.log`)

## Delegation

Delegation: Haiku ran every configure/build/ctest (the red/green pair and the sibling family); I read the red and green log tails and the gate output myself.

## Other findings

- `Song::record()` still carries a `// TODO: Implement` comment although it sets the latch (`src/core/Song.cpp:1118-1123`).
- A fresh `cmake -S . -B build` is refused by the bunny-guard; `cmake --build build --target rebuild_cache` regenerates a tree that predates a new test target.
