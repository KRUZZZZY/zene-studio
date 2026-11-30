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
2. **Frozen track.** (Round 2 made `SampleTrack::play` schedule record clips inside a frozen span; round 3 reverted that, see below.)
3. **One undo step.** `prepareRecordClips` collects the tracks first, takes ONE multi-object checkpoint
   (`ProjectJournal::addJournalCheckPoint(QVector<JournallingObject*>)`) before any clip exists, and holds each track's journalling off
   while its clip is armed (the arm would add another checkpoint).

No control command added.

## Round 3 (review: frozen tracks, proof of the take)

A frozen track plays its freeze take and silences its own clips (`SampleTrack::play`, the `frozenTakeSilencesSource` early return),
so a take recorded into one of its clips could never be heard. Instead of changing frozen playback, a frozen track and a record arm
now exclude each other, the same pattern `clip.consolidate` uses (`src/core/ControlCommandsConsolidate.cpp:216`):

- `src/tracks/SampleTrack.cpp`: the round-2 `holdsRecordClip`/`recordClipsOnly` hunk is reverted; the file is identical to the base
  (`34b5e30a24`) and its `tests/upstream-modifications.txt` line is removed.
- `src/core/ControlCommandsArrangementState.cpp` `setArm`: `armed: true` on a frozen track is `Refused`, "<id> is frozen: a take
  recorded into it would not play; freeze.unfreeze first". `track.set_arm_many` (through `armEach` -> `setArm`) and the GUI arm button
  (`src/gui/tracks/TrackOperationsWidget.cpp:139-141`, invokes `track.set_arm`) go through it. Disarming a frozen track still works.
  The `track.set_arm` description says so (and the offline copy in `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  carries the same text; the snapshot check compares ids, so this only keeps the offline help honest).
- `src/core/ArmedTrackRecordClips.cpp` `needsRecordClip`: also `!track.isFrozen()`, so a frozen row whose route was armed by number
  (`record.arm_track`, which binds no track) gets no clip.
- `src/core/ControlCommandsFreeze.cpp` `freezeRange` (freeze.track / freeze.region) and `src/core/ControlCommandsFreezeBatch.cpp`
  `collectTracks` (freeze.tracks) refuse a track while `control::trackRecordArmed(track)`: "... armed to record ... disarm it first".
  The check sits before any render, so a refusal writes nothing.


## Regression test

`tests/src/core/ArmedTrackRecordClipTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`).
It drives KNOWN input - input channel c carries the constant (c+1)/64 on the wide path and the stereo pair carries channels 0/1 -
through `Song::playAndRecord()`, one `renderNextPeriod()` per period, `Song::stop()`, `SampleRecordHandle::pumpTakes()`, then reads the
finished take out of the clip:

- `eachArmedTrackRecordsItsSelectedInputChannel`: two tracks armed on channels 1 and 5 (5 is beyond the stereo pair); every frame of
  each clip's take equals its channel's constant; the clip is disarmed, unmuted, has a non-empty window and a length.
- `theRecordedTakePlaysBack` (round 3): record on channel 2, disarm, `Song::playSong()` from 0 and render 6 periods with silent input
  through `AudioEngine::renderNextPeriod()` (returns the master period, `include/AudioEngine.h:591`); the master peak must be at least
  half the take's level (a lower bound, because the track's volume/pan gain is not asserted exactly).
- `armingAFrozenTrackIsRefused` (round 3): a frozen track's `track.set_arm` and `track.set_arm_many` are `Refused`, the track is not
  armed, and a record pass leaves it with no clip.
- `aFrozenRowArmedByRouteNumberGetsNoClip` (round 3): a frozen track whose route is armed by `record.arm_track` (the row shows armed)
  gets no clip from a record pass.
- `freezingAnArmedTrackIsRefused` (round 3): two tracks with a real tone clip, armed; `freeze.track` and `freeze.tracks` are `Refused`
  naming the arm, neither track is frozen; after disarming, the same `freeze.track` succeeds and the track is frozen (positive control:
  the refusal was the arm). The freeze renders through a child `<binary> render ... -o <out>`; the test's own `main()` answers that
  child with a tone file, the same seam `BounceInPlaceTest` uses.
- `oneUndoTakesBackTheWholePass`: two armed tracks, one `ProjectJournal::undo()` leaves both without a clip.
- `anUnarmedTrackIsLeftAlone`, `aClipTheUserArmedKeepsTheTake` (no second clip; the user's clip gets the take).

Deterministic: one render per period, no sleeps or timeouts; `pumpTakes()` joins each take's drain thread. Not driven: a real
capture device (the Dummy device delivers none); the wide stage is fed by `pushInputFramesWide`, the engine's own seam.

## Commands, round 3 (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-arm-a-track-and-record-audio-int-34b5e30a245f.r3/logs`)

`fix.patch` = `git diff 34b5e30a24 -- <all product files of rounds 1-3>`; `fix-r3-only.patch` = `git diff HEAD -- src/core/ArmedTrackRecordClips.cpp
src/core/ControlCommandsArrangementState.cpp src/core/ControlCommandsFreeze.cpp src/core/ControlCommandsFreezeBatch.cpp` (round 3 only).

- GREEN: `cmake --build build --target zene ArmedTrackRecordClipTest -j4` EXIT=0 (`build-r3-2.log`); `./ArmedTrackRecordClipTest` EXIT=0,
  10 passed 0 failed (`test-r3-2-functions.log`).
- RED, round 3 only: `git apply -R logs/fix-r3-only.patch` EXIT=0; build EXIT=0 (`build-red-r3-only.log`); `./ArmedTrackRecordClipTest`
  EXIT=3 (`test-red-r3-only-functions.log`): `armingAFrozenTrackIsRefused` "'!armed.ok' returned FALSE (a frozen track accepted its arm)",
  `aFrozenRowArmedByRouteNumberGetsNoClip` "clipCountOf(id) Actual 1", `freezingAnArmedTrackIsRefused` "'!one.ok' returned FALSE
  (freeze.track froze an armed track)". `git apply logs/fix-r3-only.patch` EXIT=0; build EXIT=0 (`build-green-r3-only.log`);
  `ctest -R ArmedTrackRecordClipTest --output-on-failure` EXIT=0 (`test-green-r3-only.log`).
- RED, full product reversal (step 4b, on the committed test, after commit 38e97ce8ab): `git apply -R logs/fix.patch` EXIT=0;
  `cmake --build build --target zene ArmedTrackRecordClipTest -j4` EXIT=0 (`build-red-final.log`); `cd build/tests && ctest -R
  ArmedTrackRecordClipTest --output-on-failure` EXIT=8 (`test-red-final.log`, 5 passed 5 failed): `eachArmedTrackRecordsItsSelectedInputChannel`
  (:290), `armingAFrozenTrackIsRefused` (:304), `freezingAnArmedTrackIsRefused` (:235), `theRecordedTakePlaysBack` (:366, no clip at all),
  `oneUndoTakesBackTheWholePass` (:388). (`aFrozenRowArmedByRouteNumberGetsNoClip` passes here because base code makes no clip at all; it
  fails in the round-3-only red above.) GREEN: `git apply logs/fix.patch` EXIT=0; build EXIT=0 (`build-green-final.log`);
  `ctest -R ArmedTrackRecordClipTest --output-on-failure` EXIT=0 (`test-green-final.log`, 10 passed); `git status --short` empty.
- Family: `ctest -N -R 'Freeze|Arm|SampleRecord|RecordTools|Bounce|SampleTrack|TakeLane|ProjectJournal'` EXIT=0, 24 tests
  (`ctest-list-r3.log`); `cmake --build build --target zene <the 19 that are build targets> -j4` EXIT=0 (`build-r3-family.log`);
  `ctest -R '<same regex>' --output-on-failure -j4` EXIT=8 (`test-r3-family.log`): 21 passed, 2 skipped (`ControlFreezeTracksTranscript`,
  `ControlBusFreezeTranscript`, exit 77: no loadable instrument), 1 failed: `ControlFreezeCommandsTranscript`, which also stops at
  "no audible instrument in this build" before sending any freeze or arm command (its transcript ends at `plugin.list`) and exits 77,
  but its registration (`tests/CMakeLists.txt:7809-7812`) lacks the `SKIP_RETURN_CODE 77` its siblings carry - environmental, not this
  change (see Other findings). Including `BatchFreezeTest`, `FreezeRegionRepairTest`, `BounceInPlaceTest`, `ControlArmReversibilityTest`,
  `RenderQueueFreezeRefusalTest`, `RecordToolsTest`, `TakeLaneTest` passed.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, `RESULT: PASS`, all eight rows PASS
  (`gates-r3.log`).
## Self-check

- **Red without the fix, green with it:** full product reversal (`fix.patch`, rounds 1-3) and round-3-only reversal (`fix-r3-only.patch`)
  both make the test fail on behaviour (see Commands); with the patches applied it passes 10/10. The test builds against the base code,
  so the red runs fail on assertions, not on compilation.
- **Deterministic:** known constants per input channel, one render per period, stop, `pumpTakes()` (joins the drain thread); the freeze
  child render is answered synchronously by the test binary's own `main()`. No sleeps, `qWait` or timeouts. Per-test `QTemporaryDir`
  working directory (freeze outputs go there too), `disarmAll()` and `clearProject()` in `cleanup()`. No QSKIP/QEXPECT_FAIL.
- **Fix at the cause and complete:** the clip's input (`SampleRecordHandle`), the undo grouping (`prepareRecordClips`) and the
  frozen/armed exclusion at every way in: `track.set_arm`, `track.set_arm_many` (via `setArm`), the GUI arm button (invokes `track.set_arm`),
  `record.arm_track` by number (no track bound; `needsRecordClip` skips a frozen row, so no unplayable clip), and the other direction
  `freeze.track`, `freeze.region` (both `freezeRange`) and `freeze.tracks` (`collectTracks`). Siblings untouched: `clip.set_record`/the
  Record menu (channel -1, stereo bus as before), instrument and MIDI takes, unfreezing (`freeze.unfreeze` is not refused).
- **Audio thread:** round 3 adds nothing to any per-period path; it reverts the round-2 `SampleTrack::play` hunk, so frozen playback is
  byte-for-byte the base. The new checks run in command handlers on the main thread. `selectedChannelPeriod` (round 2) reads the
  engine's published buffers into a pre-allocated scratch; no allocation, lock or log. TSan does not run here (reasoned, not measured).
- **Collateral damage:** nothing serialized differently, old projects load as before (a project saved frozen stays frozen; nothing is
  armed on load). The new refusals only hit the frozen+armed combination, which could not produce an audible take. No limit added, no
  control command added.
- **Undo:** one record pass is one journal step (`oneUndoTakesBackTheWholePass`); the refusals journal nothing.
- **Sibling commands in the command files changed.** `ControlCommandsArrangementState.cpp`: `arrangement.fit_tracks`,
  `arrangement.get_state`, `arrangement.modes`, `arrangement.modifier_tools`, `arrangement.navigator`, `arrangement.next_transient`,
  `arrangement.nudge`, `arrangement.ruler_lanes`, `arrangement.scroll`, `arrangement.select_clip`, `arrangement.set_tool`,
  `arrangement.zoom`, `arrangement.zoom_back`, `arrangement.zoom_forward`, `arrangement.zoom_toggle` are view, tool, selection and
  navigation commands. None arms, records or freezes a track, and none calls `setArm`, `armedRouteOf` or `trackRecordInputChannel`,
  so the fix does not affect them. `arrangement.get_state` reads arm state through `trackRecordArmed`, which gives the same answer as
  before (round 2 only factored it). `track.set_arm` changed (it refuses a frozen track), and `track.set_arm_many` inherits that by
  calling `setArm` per track (tested). In `ControlCommandsFreeze.cpp` and `ControlCommandsFreezeBatch.cpp`, only `freeze.track` and
  `freeze.region` (the shared `freezeRange`) and `freeze.tracks` (`collectTracks`) gained the armed refusal. `freeze.unfreeze` is
  unchanged on purpose, because unfreezing an armed track is harmless. `ControlArmReversibilityTest`, `BatchFreezeTest`,
  `FreezeRegionRepairTest` and `RenderQueueFreezeRefusalTest` pass (`test-r3-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE:** n/a, the verdict is FIXED.
- **Unverified:** a real capture device and audible playback through a real output device; no `src/gui` file changed, so no GUI
  harness run or screenshot.

## Other findings

- `Song::record()` still carries a `// TODO: Implement` comment although it sets the latch (`src/core/Song.cpp`).
- `ControlFreezeCommandsTranscript` exits 77 (skip) when the build has no loadable instrument, but `tests/CMakeLists.txt:7809-7812`
  registers it without `SKIP_RETURN_CODE 77` (its siblings at 7819-7823 and 7831-7835 have it), so ctest reports a skip as a failure.
- A fresh `cmake -S . -B build` is refused by the bunny-guard; `cmake --build build --target rebuild_cache` regenerates the tree.

Delegation: round 3 - Sonnet wrote the new tests (frozen-arm refusal, route-number frozen row, armed-freeze refusal with a
positive control and the fake child render, rendered playback) and ran the round-3-only red/green; Haiku ran the full-reversal
red/green, the 24-test family and the gate script; I designed and wrote the product change (5 small hunks), reviewed the test diff,
wrote this report and committed.
