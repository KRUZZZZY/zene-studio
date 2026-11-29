FIXED

# gui-1129: arming a sample track and pressing Record leaves no clip

## Verdict and evidence

REAL. The sample track's arm button (`src/gui/tracks/TrackOperationsWidget.cpp:129-145`) runs `track.set_arm`, which only
starts a route capture that writes a take WAV (`src/core/ControlCommandsArrangementState.cpp`, `armTrackArm`). Nothing turned
that into a clip on the track. The only path that lands a take on the arrangement is a clip armed through `clip.set_record`
(`src/core/ControlCommandsClipRecord.cpp`; `SampleTrack::play` claims the armed clip's take; `SampleClip::acceptRecordedTake`
installs it). A fresh sample track has no clip, so Record on an armed track produced no clip and no waveform. The two commands stay
as documented; the missing piece was the hand-off from the armed track to a clip.

## Fix (round 1 + round 2)

Round 1: `armedtrack::prepareRecordClips` (`include/ArmedTrackRecordClips.h`, `src/core/ArmedTrackRecordClips.cpp`), called from
`Song::startSongPlayback` when the pass records, gives every route-armed sample track with no clip of its own armed a new clip at the
play position and arms it through `SampleClip::setRecord(true)`.

Round 2 (the review points):

1. **Selected input channel.** The clip's take read the shared stereo bus (`SampleRecordHandle::play` always read `inputBuffer()`).
   `control::trackRecordInputChannel(track)` (new, `ControlCommandsArrangementState.cpp`, over a new `armedRouteOf` that
   `trackRecordArmed` now shares - same answer) gives the channel the track's route selected; `SampleClip::setRecordInputChannel`
   carries it (transient, not saved, back to -1 on disarm); the take reads it when it is built (`SampleRecordHandle` ctor) and
   `selectedChannelPeriod()` stages that channel - from the wide capture when the backend delivers one, else the stereo bus - into a
   scratch owned by the take's `PendingRecordTake`. The scratch is allocated in the constructor on the main thread and freed by the
   main-thread reaper, so the audio thread allocates and frees nothing new. A clip nobody gave a channel (`clip.set_record`, the
   Record menu) keeps `-1` and records the stereo bus exactly as before.
2. **Frozen track.** `SampleTrack::play` returned before scheduling when the frozen take silences the source, so a record clip never
   started. It now keeps scheduling clips that are armed to record (`recordClipsOnly`, `holdsRecordClip`) and still skips the
   source clips; a frozen track with no armed clip returns exactly as before.
3. **One undo step.** `prepareRecordClips` collects the tracks first, takes ONE multi-object checkpoint
   (`ProjectJournal::addJournalCheckPoint(QVector<JournallingObject*>)`) before any clip exists, and holds each track's journalling off
   while its clip is armed (the arm would add another checkpoint).

No control command added, no command description changed.

## Regression test

`tests/src/core/ArmedTrackRecordClipTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`).
It drives KNOWN input - input channel c carries the constant (c+1)/64 on the wide path and the stereo pair carries channels 0/1 -
through `Song::playAndRecord()`, one `renderNextPeriod()` per period, `Song::stop()`, `SampleRecordHandle::pumpTakes()`, then reads the
finished take out of the clip:

- `eachArmedTrackRecordsItsSelectedInputChannel`: two tracks armed on channels 1 and 5 (5 is beyond the stereo pair); each clip's
  every frame equals its channel's constant; the clip is disarmed, unmuted, has a non-empty window and a length (the state playback
  reads).
- `aFrozenTrackStillRecordsItsTake`: a whole-track freeze, armed on channel 3; the clip holds channel 3's take.
- `oneUndoTakesBackTheWholePass`: two armed tracks, one `ProjectJournal::undo()` leaves both without a clip.
- `anUnarmedTrackIsLeftAlone`, `aClipTheUserArmedKeepsTheTake` (no second clip; the user's clip gets the take).

Deterministic: one render per period, no sleeps or timeouts; `pumpTakes()` joins each take's drain thread. Not driven: a real
capture device (the Dummy device delivers none); the wide stage is fed by `pushInputFramesWide`, the engine's own seam.
Playback of the take itself is covered by reading the state `SampleTrack::play` uses, not by rendering audio.
Frozen playback note: on a frozen track the new clip is silenced like every source clip until the track is unfrozen.

## Commands (copied from my logs, `...r2/logs`)

- GREEN: `cmake --build build --target ArmedTrackRecordClipTest -j4` EXIT=0 (`build-green-1.log`);
  `cd build/tests && ctest -R ArmedTrackRecordClipTest -V --output-on-failure` EXIT=0, 7/7 (`test-green-1.log`)
- 4b: `git diff -- <the 8 product files> > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0; build EXIT=0 (`build-red-2.log`);
  `ctest -R ArmedTrackRecordClipTest -V --output-on-failure` EXIT=8 (`test-red-2.log`): 3 of 7 fail -
  `eachArmedTrackRecordsItsSelectedInputChannel` "holdsTakeOf(onlyClipOf(nearTrack), levelOf(1)) returned FALSE" (`:193`),
  `aFrozenTrackStillRecordsItsTake` "the frozen track recorded no take in its clip" (`:213`),
  `oneUndoTakesBackTheWholePass` "Actual (first clips) 1, Expected 0" (`:231`).
  (This reverses the round-2 product delta, i.e. round-1 behaviour; the test builds on it and fails on behaviour, the three review points.)
  `git apply logs/fix.patch` EXIT=0; GREEN again: build EXIT=0 (`build-green-2b.log`), ctest EXIT=0, 7/7 (`test-green-2b.log`)
- Family (rebuilt with the fix): `cmake --build build --target zene ArmedTrackRecordClipTest ControlArmReversibilityTest UndoHonestyTest ControlTrackRouteNoSongTest RecordingRealtimeTest RecordingLatencyTest SampleClipRecordTeardownTest RecordToolsTest FreezeRegionRepairTest FrozenTakeHandoffTest FrozenTakeRoundTwoTest TakeLaneTest SamplerTakeTest MidiTakeRecordTest ControlRecordingRoutesTest RecordingInputPathTest -j4` EXIT=0
  (`build-family-2.log`); `cd build/tests && ctest -R "<those 16 tests>" --output-on-failure` EXIT=0, 16/16 passed (`test-family-2.log`)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS, all eight rows (`gates-1.log`)

## Self-check

- **Red without the fix, green with it:** see 4b above: RED ctest EXIT=8 with the round-2 product delta reversed (test builds, fails on
  three behaviour assertions); GREEN ctest EXIT=0 (7/7) with it applied. The test uses only code that existed before round 2.
- **Deterministic:** known constants per input channel, one render per period, stop, `pumpTakes()` (joins the drain thread); no sleeps,
  `qWait` or timeouts. Per-test `QTemporaryDir` working directory, `disarmAll()` and `clearProject()` in `cleanup()`.
- **Fix at the cause and complete:** the clip's input (`SampleRecordHandle`), the frozen scheduling (`SampleTrack::play`) and the undo
  grouping (`prepareRecordClips`) were each changed where they happen. Siblings: `clip.set_record`/the Record menu (channel -1, unchanged
  stereo-bus behaviour - `RecordingRealtimeTest`, `RecordingLatencyTest` pass), `track.set_arm`/`set_arm_many`/`record.arm_track` (all
  end in the route state `armedRouteOf` reads), instrument tracks (untouched), MIDI takes (untouched), pattern-store tracks (not in
  `Song::tracks()`), frozen tracks with no armed clip (same early return, `FrozenTake*` tests pass).
- **Audio thread:** `selectedChannelPeriod` reads the engine's published buffers and writes the take's pre-allocated scratch: no
  allocation, lock or log. The scratch is created in the handle constructor (main thread, `prepareRecordTake`) and freed with the
  `PendingRecordTake` by the main-thread reaper, not in the handle destructor. `holdsRecordClip` only reads the clip vector the same
  scheduler reads. TSan does not run here: `m_inputChannel` is written once in the constructor before the handle is published to the
  audio thread under the engine change lock (`SampleClip::prepareRecordTake`), and `SampleClip::m_recordInputChannel` is main-thread only.
- **Collateral damage:** nothing serialized differently, old projects load as before; the channel is transient. No limit added; no
  control command added or changed.
- **Sibling commands in `ControlCommandsArrangementState.cpp`** (`arrangement.fit_tracks`, `arrangement.get_state`, `arrangement.modes`,
  `arrangement.modifier`, `track.set_arm`, `track.set_arm_many`): none registers or edits anything here. The only edit in the file is
  the `control::` tail: the body of `trackRecordArmed` moved into `armedRouteOf` (same three steps: the route the track armed, else its
  row if armed by nobody else) and `trackRecordInputChannel` was added beside it. `track.set_arm` / `set_arm_many` / `arrangement.get_state`
  are unchanged (`ControlArmReversibilityTest`, `UndoHonestyTest`, `ControlTrackRouteNoSongTest` pass, `test-family-2.log`).
- **ALREADY-FIXED / FALSE-POSITIVE:** n/a, the verdict is FIXED.
- **Unverified:** a real capture device and audible playback; no `src/gui` file changed, so no GUI harness run.

## Other findings

- `Song::record()` still carries a `// TODO: Implement` comment although it sets the latch (`src/core/Song.cpp`).
- A fresh `cmake -S . -B build` is refused by the bunny-guard; `cmake --build build --target rebuild_cache` regenerates the tree.

Delegation: Haiku ran every build and ctest (GREEN, the 4b reverse-apply RED/GREEN cycle, the 16-test sibling family); I wrote the code and the test and read the logs.
