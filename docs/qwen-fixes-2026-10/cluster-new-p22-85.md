Verdict: FALSE-POSITIVE

new-p22-85: FALSE-POSITIVE

The finding: `landAudio` records an undo step for a track even when `createClip` fails, so an
empty sample track would be left behind (`src/core/ControlCommandsVideo.cpp:175` in the patrol's
snapshot; the function is `src/core/ControlCommandsVideo.cpp:261-268` on this branch). The premise
- `track->createClip(...)` returning null, or the `dynamic_cast<SampleClip*>` on its result
failing - cannot happen for the track type `landAudio` builds, so there is no execution path in
which `recordCreatedTrack(track)` runs on a track without its clip. No product code was changed.

## Evidence

`landAudio` builds exactly one kind of track and hands it one kind of clip
(`src/core/ControlCommandsVideo.cpp:261-268`):

```cpp
261: Track* landAudio(const VideoAttachment& video, const QString& wav)
262: {
263: 	Track* track = Track::create(Track::Type::Sample, Engine::getSong());
264: 	track->setName(QObject::tr("%1 (video audio)").arg(QFileInfo(video.path).completeBaseName()));
265: 	if (auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(video.offset)))) { clip->setSampleFile(wav); }
266: 	recordCreatedTrack(track);
267: 	return track;
268: }
```

The type chain makes the guarded branch unconditional:

- `Track::create(Type::Sample, ...)` builds a `SampleTrack` and nothing else:
  `src/core/Track.cpp:543` (`case Type::Sample: t = new class SampleTrack( tc ); break;`) inside
  `src/core/Track.cpp:531-572`. `Type::Sample` always reaches that statement; there is no
  return-null path in the function (an exception from construction propagates, it does not come
  back as null).
- `createClip` is pure virtual with one implementation for that type: `include/Track.h:141`
  (`virtual Clip * createClip( const TimePos & pos ) = 0;`) and `include/SampleTrack.h:67`
  (`Clip* createClip(const TimePos & pos) override;`).
- That implementation cannot return null - it allocates a `SampleClip` and returns it:
  `src/tracks/SampleTrack.cpp:346-351`:

```cpp
346: Clip * SampleTrack::createClip(const TimePos & pos)
347: {
348: 	auto sClip = new SampleClip(this);
349: 	sClip->movePosition(pos);
350: 	return sClip;
351: }
```

- A `dynamic_cast<SampleClip*>` of a non-null `SampleClip*` is non-null, so line 265 always takes
  its body (`setSampleFile` runs) and line 266 always records a track that already holds the clip
  and the WAV. The finding's "otherwise abort/clean up" branch has no input that reaches it.
- The only `createClip` overrides that return null belong to track types `landAudio` never
  creates: `src/tracks/NeutralTrack.cpp:51-54` (`return nullptr;`) and
  `src/tracks/TrackFolder.cpp:210-213` (`return nullptr;`). They are why the guarded idiom exists
  in the command layer at all; on a Sample track it is dead defensive code, not a defect.

The recorded undo step is honest as written: `recordCreatedTrack` captures the track's document
at the moment it is called (`src/core/ControlTrackCreation.cpp:108-120` - `captureCreatedTrack`
runs `track->saveState(doc, root)` immediately, and `recordCreatedTracks` stores that document for
redo), and line 265 has already put the clip and its WAV on the track before line 266 runs. Undo
removes a track whose redo document contains the clip and its sample file - one step, nothing
half-recorded.

The behaviour the finding says is broken is covered by an existing test, and passes on this
branch: `tests/src/core/VideoTrackTestParts1.h:322-347`
(`extractAudioLandsTheSoundOnANewTrackInOneStep`) asserts `tracks().size() == tracksBefore + 1`,
`landed->type() == Track::Type::Sample`, `landed->getClips().size() == 1`, that the clip is a
`SampleClip` whose `sampleFile()` is `extracted.wav` at tick 192 (`:334-341`), and that one
`control.undo` removes it while the WAV stays on disk (`:343-345`). A literal `extracted.wav` in
`sampleFile()` can only be observed if the guarded body at `:265` ran, so the run below exercises
the very branch in question.

Siblings of `landAudio` were checked for consistency; all three use the same guarded idiom, none
bails out on a null clip, and none needs to: `control::landAudioTrack`
(`src/core/ControlCommandsTrackFlatten.cpp:54-62`) and the take landing in
`src/core/ControlCommandsRecorder.cpp:112-123`. Nothing was changed in any of them.

No fix is warranted: the failing branch is unreachable, and "abort/clean up" as the finding
suggests would change `landAudio`'s contract - both callers dereference the result
(`landExtracted` at `src/core/ControlCommandsVideo.cpp:288-289`, `extractAudio` at `:342`) and
would each need null handling - for a state that cannot occur. No honest regression test can fail
without such a change either, because reaching the branch would require adding a failure seam to
product code.

## Test matrix (no edit, so nothing to inject)

| Path | Where it is covered | Run this session |
| --- | --- | --- |
| normal: extraction lands a track holding its clip and WAV, one undo step | `VideoTrackTest::extractAudioLandsTheSoundOnANewTrackInOneStep` (`tests/src/core/VideoTrackTestParts1.h:322-347`) | yes - `PASS` (`logs/test-4.log`) |
| failure: decode or WAV write fails, nothing is recorded or landed | `VideoTrackTest::aPartialWavWriteFailsAndRemovesTheFile` (`:348-371`), `::aResamplerErrorFailsTheExtractionAndPublishesNoWav`, `::junkIsRefusedTyped` | yes - all `PASS` (`logs/test-4.log`) |
| exhaustion: every default WAV name taken | refused before any track exists, `src/core/ControlCommandsVideo.cpp:330-336`; the name search itself is `VideoAudioNameTest`, whose binary is not built in this tree | not run (binary absent; source read only) |
| reconfiguration: background landing, video changed mid-extraction, cancel | `VideoTrackTest::extractAudioInTheBackgroundLandsWhenItCompletes`, `::completedBackgroundExtractionDisconnectsItsShutdownHook`, `::aCancelledBackgroundExtractionAddsNothing`, `::cancelledDirectExtractionPreservesExistingDestination` | yes - all `PASS` (`logs/test-4.log`) |
| audio thread: `landAudio`, `recordCreatedTrack` and `saveState` run on the control/main thread; the worker only decodes and queues the landing (`src/core/ControlCommandsVideo.cpp:292-317`) | source read | n/a - no change, nothing added to the audio path |
| supported platforms | no platform-dependent code touched (no change at all) | n/a |

## Commands run, with exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs`; the ctest and
binary runs were made from `build/tests`.

| Evidence | Command | Result |
| --- | --- | --- |
| Build the video regression target | `cmake --build build --target VideoTrackTest -- -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/build-1.log 2>&1` | EXIT=0 (`build-1.log`: `[100%] Built target VideoTrackTest`, `EXIT=0`) |
| Existing regression covering the landing path (ctest) | `ctest -R "^VideoTrackTest$" --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/test-1.log 2>&1` | EXIT=0 (`1/1 Test #441: VideoTrackTest ... Passed`) |
| That one test, to see it run rather than skip | `./VideoTrackTest extractAudioLandsTheSoundOnANewTrackInOneStep > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/test-2.log 2>&1` | EXIT=0; `PASS`, `Totals: 3 passed, 0 failed, 0 skipped` |
| Whole `VideoTrackTest` binary, per-function lines | `./VideoTrackTest > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/test-4.log 2>&1` | EXIT=0; `Totals: 34 passed, 0 failed, 1 skipped, 0 blacklisted` (the skip is the pre-existing `withoutFfmpegEveryCommandIsUnavailable`, "this build has FFmpeg") |
| Wider video family | `ctest -R "Video" > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/test-3.log 2>&1` | EXIT=8: 3 passed, 7 `Not Run` (their binaries are not built in this tree), 1 failed - see Other findings |
| The one family failure, for its text | `ctest -R "NoFfmpegVideoClipsCompileCheck" --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/test-5.log 2>&1` | EXIT=8; `FAIL: tests/src/core/VideoClipsTest.cpp does not compile without FFmpeg: ... VideoClipsTest.cpp:547:10: fatal error: VideoClipsTest.moc: No such file or directory` - present at HEAD with no product change |
| Gates, before the report existed | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-85 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/gates-1.log 2>&1` | EXIT=0; eight rows PASS |
| Gates, after the report commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-85 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/gates-2.log 2>&1` | EXIT=0; eight rows PASS (1 changed file: this report) |
| Completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-85 new-p22-85 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p22-85.r1/logs/submit-1.log 2>&1` | EXIT=0; `RESULT: PASS - submit`, no FAIL row |

Files committed for this verdict: this report only. No product file, test, manifest or command
snapshot changed, so `tests/fork-sources.txt`, `tests/upstream-modifications.txt` and
`tools/mcp-zene-control/zene_control/commands_snapshot.json` are untouched.

## Self-check

- Regression test FAILS with the product change reverted and PASSES with it: not applicable, and
  deliberately so. This is the not-real branch of procedure step 2. The guarded branch at
  `src/core/ControlCommandsVideo.cpp:265` cannot go the other way
  (`src/tracks/SampleTrack.cpp:346-351` has no null return, and `Type::Sample` only ever builds a
  `SampleTrack`, `src/core/Track.cpp:543`), so there is no product hunk to revert and no state a
  test could drive into "record the track without its clip" without adding a failure seam to
  product code. A test written for it would pass with and without any change - a wrong test. What
  I ran instead is the existing coverage of the reported behaviour, and it passes:
  `ctest -R "^VideoTrackTest$"` EXIT=0 (`logs/test-1.log`), the single function EXIT=0 with
  `0 skipped` (`logs/test-2.log`), and the whole binary EXIT=0 with 34 passed / 0 failed
  (`logs/test-4.log`).
- Determinism: nothing was added. The tests I ran contain no wall-clock timing, sleeps or races on
  the landing path; `extractAudioLandsTheSoundOnANewTrackInOneStep` drives the registered command
  `video.extract_audio` synchronously and then asserts on the model and on `control.undo`.
- Cause and completeness: no edit. I checked both callers of `landAudio`
  (`src/core/ControlCommandsVideo.cpp:288-289` and `:342`), the factory that produces the track
  (`src/core/Track.cpp:531-572`, `case Type::Sample` at `:543`), the pure virtual and its only
  relevant override (`include/Track.h:141`, `include/SampleTrack.h:67`), the implementation
  (`src/tracks/SampleTrack.cpp:346-351`), every null-returning override in the tree
  (`src/tracks/NeutralTrack.cpp:51-54`, `src/tracks/TrackFolder.cpp:210-213` - other track types),
  the sibling landing helpers (`src/core/ControlCommandsTrackFlatten.cpp:54-62`,
  `src/core/ControlCommandsRecorder.cpp:112-123`, same idiom, left unchanged) and the undo capture
  (`src/core/ControlTrackCreation.cpp:108-120`).
- Collateral damage: none possible from this report - it changes no source, header, project
  format, command schema, manifest or test. Old projects load through exactly the same code as
  before, and there is no new limit or check that could reject a caller.
- ALREADY-FIXED / FALSE-POSITIVE evidence: given above with file:line. The unreachability proof is
  `src/core/Track.cpp:543` + `include/Track.h:141` + `include/SampleTrack.h:67` +
  `src/tracks/SampleTrack.cpp:346-351`; the live confirmation that the guard's body runs, lands the
  sample and records one undo step is `VideoTrackTest::extractAudioLandsTheSoundOnANewTrackInOneStep`
  passing (`tests/src/core/VideoTrackTestParts1.h:334-345`, `logs/test-4.log`).

## Other findings

- Same unreachable guard in the sibling landing helpers:
  `src/core/ControlCommandsTrackFlatten.cpp:59` and `src/core/ControlCommandsRecorder.cpp:118`.
  Confirmed while checking consistency above. Not defects for the same reason; not changed here.
- `ctest -R Video` in this build tree (EXIT=8, `logs/test-3.log`) has two pre-existing problems,
  both present at HEAD with no product change: seven video test binaries are not built
  (`VideoClipsTest`, `VideoFfmpegTest`, `VideoTestClipTest`, `VideoTestClipPortabilityTest`,
  `VideoAudioNameTest`, `ArrangerOverlaysVideoLaneTest`, `VideoClipsGuiTest` report `Not Run`), and
  `NoFfmpegVideoClipsCompileCheck` fails because its shadow compile cannot find a generated moc:
  `VideoClipsTest.cpp:547:10: fatal error: VideoClipsTest.moc: No such file or directory`
  (`logs/test-5.log`). They are outside this finding; not touched.
