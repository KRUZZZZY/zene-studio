FIXED

# Cluster new-p17-34 - a transport loop can make a valid launch pair look empty

## Verdict: REAL (round 3: Song::enforceLoop is the single source of the loop distance)

While the song transport loops, its position goes back to the loop start at
each wrap, so a launch recorded before the boundary and stopped after it reads
`stop <= start` and the landing pass consumed it as an empty span
(src/core/ControlCommandsSessionRecordInternal.h `landPairEvents`). Rounds 1-2
rebuilt the travelled distance in the recorder from wrap counts and a loop-length
callback; the reviewer found it still wrong when the loop changes mid-launch or a reset
lands at a wrap. Round 3 removes that reconstruction.

## Fix
- `src/core/Song.cpp` `Song::enforceLoop`: at each wrap (same `wrapping && playedToEnd`
  condition as `m_loopWraps`) `m_loopDistance += getPlayPos().getTicks() - begin.getTicks()`
  - the ticks the jump back discards, at the loop points in force when the wrap fires.
  Only Song-mode wraps count (Pattern / MIDI-clip play: the session clock free-runs).
  `m_loopDistance` is an audio-thread-only `std::int64_t` (include/Song.h).
- `include/SessionScheduler.h`: `SessionClockContext::loopDistance`, filled in
  `Song::processNextBuffer` beside `positionTicks`.
- `src/core/SessionScheduler.cpp` `advanceClock`: `m_recorder.setLoopOffset(snapshot.loopDistance)`,
  which runs AFTER `consumeResetRequest` (processAudio's first step), so a reset stop
  recorded at the previous period's tick keeps the previous period's stamp.
- `include/SessionArrangementRecorder.h`: `Event::loopOffset` stamping in `push()` and
  `landStopTick` (ControlCommandsSessionRecordInternal.h) kept; `syncLoopClock`, the
  loop-length callback, `setLoopLengthSource`, `m_lastWraps`, `m_loopSeen` and their
  definition in SessionFollow.cpp are deleted (SessionFollow.cpp is back to its base content).
- Landing: stop tick = stop.tick + (stop.loopOffset - start.loopOffset). Equal stamps
  (no wrap between, or a seek back) unfold nothing - identical to before.

Audio thread: one int64 add per wrap, one int64 copy per period, one field copy per
push. No allocation, lock, wait or logging. `m_loopDistance` is written by
`enforceLoop` and read by `processNextBuffer`, both on the render thread; the recorder
offset is producer-thread only and the consumer reads only stamped ring slots (existing
release store). TSan does not run on this box; reasoned above. No schema, save-format or
control-command change.

## Regression test
`tests/src/core/ControlSessionRecordLandLoopTest.cpp` (ctest #823). It drives the
production order: every period is a real `AudioEngine::renderNextPeriod()` (scheduler
period, then the wrapping Song render, then the next scheduler period), with the real
timeline setters and `session.arrangement_record_land`. Expected lengths come from song
positions read between periods and loop geometry, not from product bookkeeping. It uses no
name the fix adds. Count-driven; no sleeps or wall clock.
Cases: one wrap (loop [48,96), 90 -> stop; length stop+48-90); two wraps; later-pass launch
(no wrap, wrapped ticks kept); loop lengthened 96 -> 120 during the launch (wrap covers
120); loop edited between two wraps (96 + 120); loop enabled during the launch; reset
processed in the first period after a wrap (length = wrap period's start - 80, no loop
length added).

## Commands (logs: /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-34.r3/logs)
- GREEN: `cmake --build build --target ControlSessionRecordLandLoopTest` build-2.log EXIT=0;
  `ctest -R ControlSessionRecordLandLoopTest` test-2.log EXIT=0; direct run test-direct-1.log
  EXIT=0 (9 passed, 0 failed).
- 4b negative control, whole product change reversed (base 8e48d6bd35):
  `git diff 8e48d6bd35 HEAD -- <7 product files> > logs/fix.patch` EXIT=0 (204 lines);
  `git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target ControlSessionRecordLandLoopTest`
  build-3.log EXIT=0 (the test compiles on the unfixed product);
  `./ControlSessionRecordLandLoopTest > test-3.log` EXIT=5: 5 FAIL! (one-wrap, two-wrap,
  lengthened, edited-between-wraps, enabled-during), each `clips` Actual 0 Expected 1
  (ControlSessionRecordLandLoopTest.cpp:153); later-pass and reset cases pass (guards).
  `git apply logs/fix.patch` EXIT=0; build-4.log EXIT=0 (zene + 7 tests);
  `./ControlSessionRecordLandLoopTest > test-4.log` EXIT=0 (9 passed, 0 failed).
- Reset-ordering control (selective break: `setLoopOffset` moved before
  `consumeResetRequest()`): build-5.log EXIT=0; test-6.log EXIT=1 - only the reset case
  fails, length Actual 111 vs Expected 15 (spurious 96-tick loop). Reverted
  (`git checkout -- src/core/SessionScheduler.cpp`), tree clean.
- Siblings: build-6.log EXIT=0 (zene, ControlSessionRecordLandLoopTest, SessionSchedulerRenderTest,
  SessionSchedulerTest); `ctest -R 'ControlSessionRecordLand|SessionArrangementRecord|SessionScheduler|SessionSceneFollow'`
  test-7.log EXIT=0, 8/8 passed (incl. SessionSchedulerRenderTest, ControlSessionRecordLandTest/Undo/Playback).
  build-7.log EXIT=0; `ctest -R '^(NotePlaybackTest|UnmuteChaseTest)$'` test-9.log EXIT=0, 2/2
  (both exercise loop wraps through Song). (test-8.log EXIT=8 is only a too-broad regex
  naming tests that were never built; not a failure of these changes.)
- Gates: `feature_check.py > gates-1.log` EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

## Not verified / limitations
- TSan does not run locally.
- Enabling a loop while the play head is already past its end is a seek (existing
  `enforceLoop(..., false)` at the top of `processNextBuffer`), not a wrap: it adds no
  distance, same as any seek back before this fix.
- Only the full affected-target set listed above was rebuilt and run; the whole ctest suite was not.

## Other findings
- Same wrapped-tick pattern in the sibling WF-055 audio take recorder:
  `SessionAudioRecorder::slotStopped` (`stopTick - startTick`, src/core/SessionAudioRecorder.cpp:165)
  and fixed-length stop scheduling `startedTick + length` (src/core/SessionFollow.cpp
  afterLaunchEvents). Not touched here.
- Follow Actions whose action tick crosses the loop end never become due under the wrapped
  clock (pre-existing).

## Self-check
- RED/GREEN executable: whole product reversed -> test builds (build-3.log EXIT=0) and fails
  5 cases (test-3.log EXIT=5); fix restored -> 9/9 (test-4.log EXIT=0). Reset-ordering hazard
  separately proven red (test-6.log, 111 vs 15).
- Deterministic: real render periods counted, positions read between periods; no sleeps,
  wall clock or races; dummy render thread stopped so the test is the only producer.
- Complete: all pushes still stamp through `push()`; both reset consumption paths (top of
  `processAudio`, and the in-drain `advanceClock` with its matching `ctx.positionTicks`) keep
  tick and stamp consistent; Pattern/MIDI-clip wraps excluded. `clockOf` (control thread,
  ControlCommandsSessionShared.h) leaves `loopDistance` 0 and is never fed to the recorder.
- No collateral damage: no save/schema/command change; pairs with equal stamps behave as before
  (later-pass case + existing land tests pass).
- Realtime/undo/commands: scalar-only audio work; undo is still the one composite checkpoint;
  no control command added.
- Registration/gates: no new files this round (companion test registered in round 1); gates PASS.
- No GUI files changed, so no screenshot applies. Not ALREADY-FIXED/FALSE-POSITIVE.
- Delegation: Haiku ran the first red/green build+test cycles (build-1..4 / test-1..5; its first
  run found my `QVERIFY2` in a non-void helper, fixed by me); I ran the selective-break and sibling
  builds myself; I verified Haiku's reports against the logs (its summary of test-3.log was
  muddled - the log itself shows 5 FAIL!).
