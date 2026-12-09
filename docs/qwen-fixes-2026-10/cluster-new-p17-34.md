FIXED

# Cluster new-p17-34 - a transport loop can make a valid launch pair look empty

## Verdict: REAL
`src/core/ControlCommandsSessionRecordLand.cpp`'s pass (and its shared pairing in
`src/core/ControlCommandsSessionRecordInternal.h`, `landPairEvents`) paired a recorded start with
its stop as raw song ticks and skipped/reported-collapsed every pair with `stopTick <= startTick`.
While the song transport loops, the session clock follows the wrapped song position
(`SessionScheduler::advanceClock`, src/core/SessionScheduler.cpp:425-428: `m_positionTicks =
snapshot.positionTicks`, built from `getPlayPos` in src/core/Song.cpp:477), so a launch started
before the loop boundary and stopped after the wrap has stop < start and was consumed without a
clip. Reproduced directly (below): clips 0 vs 1 with the unfolding disabled.

## Fix (monotonic pass stamp, anchored pair)
- `include/SessionArrangementRecorder.h`: `Event` gains `wraps` (the loop pass the event fired
  in, uint32) and `loopLength`; `setLoopClock(wraps, loopLength)` publishes the current reading
  (producer thread); `push()` stamps both fields onto every recorded event, whoever pushed it.
- `src/core/Song.cpp:481-489`: `Song::processNextBuffer` publishes the loop clock each period
  (`loopWraps()` - include/Song.h:390 - and the song timeline's loop length, 0 when the loop is
  disabled) immediately before the scheduler period that may push, on the same audio thread.
- `src/core/ControlCommandsSessionRecordInternal.h:115-125,173`: `landStopTick()` unfolds a
  pair's stop by the whole passes between its start's stamp and its stop's stamp, at the length
  the start fired under (clamped to tick_t). The pair keeps its wrapped start tick, so a launch
  and stop inside one later pass land exactly where they always did, and a span across k wraps
  lands one clip at the start tick with its full k-pass duration. Zero or backwards pass delta
  (a seek back mid-launch, a counter reset, hand-written ring events) unfolds nothing, so the
  previous empty_span behaviour is unchanged there.

Siblings checked: every producer of this ring (SessionFollow.cpp launch/stop/retrigger/follow/
reset paths, SessionSceneFollow.cpp scene-fire stops, `recordArrangementStart`) goes through
`push()`, so all are stamped; the status handler (`ControlCommandsSessionRecord.cpp`) reuses the
same `landPairEvents`, so its landable count stays consistent. The unfolding happens inside
pairing, before validation, the journal checkpoint (`landTouchTrack`'s length gate) and clip
creation, so wrapped MIDI and audio pairs are validated, checkpointed (one undo step, unchanged)
and landed exactly like unwrapped ones. No control command added; no serialized format changes
(the stamp is in-memory ring state), so old projects load as before.

Rejected alternatives: splitting the span at the loop boundary at land time (needs the loop
bounds as of the recording, misreads a seek back inside the loop, and the fragments play in the
wrong order on a linear pass); unfolding the scheduler's `m_positionTicks` itself (would shift
every later launch past the loop end and disturb quantisation, Follow Actions and playback,
which all read that clock).

## Regression test
New binary `tests/src/core/ControlSessionRecordLandLoopTest.cpp` (ctest #823), registered at the
END of LMMS_TESTS like the LandUndo/LandPlayback companions, because
ControlSessionRecordLandTest.cpp is over the file-length ratchet (gates-1.log: FAIL file-length
565) and cannot grow. Cases, all driving the real scheduler with injected ticks (dummy render
thread stopped, loop clock published per period exactly as Song does - no clocks, sleeps or races):
- `aLaunchSpanningOneLoopWrapLandsAsOneClip` - launch 1440 (pass 3), wrap, stop 816 (pass 4):
  one clip at 1440, length 144.
- `aLaunchSpanningTwoLoopWrapsLandsWithItsFullLength` - stop two passes on: length 1106.
- `aLaunchInsideALaterPassKeepsItsWrappedTicks` - launch+stop in pass 7: clip at 900, length 192
  (guards the anchoring: no shift for ordinary later-pass performances).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-34.r1/logs)
- RED first (test against unmodified product; the seam does not exist yet):
  `cmake --build build --target ControlSessionRecordLandTest -j4 > build-1.log` EXIT=2
  ('SessionArrangementRecorder has no member named setLoopClock').
- GREEN (initial placement in ControlSessionRecordLandTest):
  `cmake --build build --target ControlSessionRecordLandTest -j4 > build-2.log` EXIT=0;
  `cd build/tests && ctest -R ControlSessionRecordLandTest --output-on-failure > test-1.log` EXIT=0.
- Siblings: build of SessionArrangementRecordTest/SessionSchedulerTest/SessionSceneFollowTest/
  ControlSessionRecordLandUndoTest/ControlSessionRecordLandPlaybackTest/zene
  (`build-3.log`) EXIT=0; ctest over them (`test-3.log`) EXIT=0, 5/5 passed.
- Logic-revert RED for that placement: conversion call replaced by `event.tick`;
  `build-4.log` EXIT=0, `test-4.log` EXIT=8 (both wrap cases FAIL).
- Prescribed 4b sequence: `git diff -- <3 product files> > logs/fix.patch` DIFF_EXIT=0;
  `git apply -R logs/fix.patch` EXIT=0; rebuild `build-5.log` EXIT=2 (new test needs the seam);
  `git apply logs/fix.patch` EXIT=0; rebuild `build-6.log` EXIT=0; `test-5.log` EXIT=0.
- Gates round 1: `feature_check.py` EXIT=1 (`gates-1.log`): file-length FAIL on the touched
  ControlSessionRecordLandTest.cpp - hence the companion binary above.
- Companion: new target needed a reconfigure - `build-7.log` EXIT=2 (no rule yet),
  `build-8.log` EXIT=97 (bunny-guard refuses manual configure; expected), building the known
  `zene` target triggered it (`build-9.log` EXIT=0), then
  `cmake --build build --target ControlSessionRecordLandLoopTest -j4 > build-10.log` EXIT=0 and
  `ctest -R ControlSessionRecordLandLoopTest > test-6.log` EXIT=0 (#823 passed).
- Logic-revert RED for the companion: `build-11.log` EXIT=0, `test-7.log` EXIT=8:
  `aLaunchSpanningOneLoopWrapLandsAsOneClip` clips actual 0 vs expected 1 at
  ControlSessionRecordLandLoopTest.cpp:154; two-wrap case likewise at :176.
- Prescribed 4b again on the companion: fix.patch regenerated (DIFF_EXIT=0),
  `git apply -R` EXIT=0, rebuild `build-12.log` EXIT=2, `git apply` EXIT=0,
  `cmake --build build --target ControlSessionRecordLandLoopTest ControlSessionRecordLandTest zene -j4 > build-13.log` EXIT=0,
  `ctest -R 'ControlSessionRecordLandLoopTest|ControlSessionRecordLandTest' > test-8.log` EXIT=0.
- Full family: `ctest -R 'ControlSessionRecordLand|SessionArrangementRecord|SessionSchedulerTest|SessionSceneFollow' > test-9.log` EXIT=0, 7/7 passed.
- Final: license-comment fix in the new test file, `build-14.log` EXIT=0, `test-10.log` EXIT=0.
- Gates: baseline (no changes) `gates-baseline.log` EXIT=0 all PASS; `gates-2.log` EXIT=1
  (fork-sources/all-sources-reproduce: the recipe derives from `git ls-files`, so the new file
  must be staged - it now is); final `gates-4.log` EXIT=0: fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
  file-length all PASS ("no new item in your files").

## Not verified / limitations
- Local TSan does not run on this box. By design: `setLoopClock` and `push()` run on the same
  producer (audio) thread - Song calls it immediately before the scheduler period - and the
  consumer reads only ring slots published by the existing release store on `m_write`, after the
  stamp. The two plain loop-clock members are never read by the consumer.
- If the loop region's LENGTH changes between a start and its stop, the span unfolds at the
  start's length (the pass the launch began in). The length Song publishes is re-read each
  period; a mid-launch loop resize is the same caveat MidiTakeRecorder already carries.
- A Follow Action whose computed action tick crosses the loop end never becomes due under the
  wrapped clock (pre-existing, src/core/SessionFollow.cpp followActionDue vs positionTicks);
  untouched here - see Other findings.

## Other findings
- Same wrapped-tick pattern in the sibling WF-055 audio take recorder:
  `SessionAudioRecorder::slotStopped` computes its span as `stopTick - startTick` in raw ticks
  (src/core/SessionAudioRecorder.cpp:165), and a fixed-length take's stop is scheduled at
  `startedTick + length` (src/core/SessionFollow.cpp:237) - a launcher take spanning the wrap
  will mismeasure/truncate the same way. Separate subsystem; not fixed here.
- The Follow Action due-check across a wrap noted under Not verified.

## Self-check
- RED/GREEN: without the unfolding (logic revert only, everything else identical) both wrap
  cases fail with clips=0 (test-7.log, EXIT=8); with it, all pass (test-10.log, EXIT=0). The
  prescribed full-patch revert/reapply cycle was run twice (build-12.log EXIT=2 without the
  product change because the test exercises the new seam; build-13.log/test-8.log green after
  reapplying).
- Deterministic: ticks, wrap counts and loop length are injected per period; the dummy render
  thread is stopped so the test thread is the scheduler's only producer. No sleeps, wall clock
  or races.
- Complete: stamping lives in the one `push()` every producer funnels through (launch, stop,
  retrigger, follow, scene-follow, reset, column takeover); unfolding lives in the one pairing
  both the land handler and the status handler share, before validation/checkpoint/creation.
  Multi-wrap spans (delta > 1) covered by test; seek-back (delta 0) behaviour unchanged and
  still covered by the pre-existing empty-span case in ControlSessionRecordLandTest.
- No collateral damage: no saved-data format, schema or command change; delta-0 pairs are
  bit-identical to before (guard case in the new binary + all pre-existing land tests pass);
  clip position for in-pass pairs unchanged. Loop length 0 (loop disabled) stamps 0 and unfolds
  nothing.
- Realtime/undo/commands: audio-thread additions are two scalar writes in `setLoopClock` and
  two field copies in `push()` (no allocation, lock, logging or Qt calls); the checkpoint and
  one-step undo are untouched (wrapped pairs now correctly reach the checkpoint instead of
  being skipped); no control command added.
- Registration/gates: new test file in tests/fork-sources.txt and tests/all-sources.txt
  (staged, so the ls-files recipe derives it), tests/CMakeLists.txt registration declared in
  tests/upstream-modifications.txt; feature_check.py final run EXIT=0, all gates PASS
  (gates-4.log).
- Not an ALREADY-FIXED/FALSE-POSITIVE verdict; no GUI files changed, so no screenshot applies.
