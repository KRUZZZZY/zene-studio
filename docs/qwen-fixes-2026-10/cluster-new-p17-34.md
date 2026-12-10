FIXED

# Cluster new-p17-34 - a transport loop can make a valid launch pair look empty

## Verdict: REAL (round 2 addresses the round-1 review points below)

Round 1 stamped each ring event with the loop pass and multiplied the pass
delta by the START's loop length, published by Song before the scheduler
period. The reviewer showed two defects in that design, both fixed here:

1. **Reset at a wrap.** `consumeResetRequest` (src/core/SessionScheduler.cpp,
   called first in `processAudio`) records its stop at the PREVIOUS period's
   `m_positionTicks` (src/core/SessionFollow.cpp), but round 1's stamp read
   the NEW wrap count Song had just published, adding a spurious loop length.
2. **Loop-length edits.** Multiplying every wrap by the start's old length
   mismeasures a launch during which the loop was lengthened (or enabled):
   start 700, loop extended 768 -> 960, stop 100 after the wrap must be 360
   ticks, round 1 gave 168.

## Fix (round 2: travelled loop distance, synced after reset consumption)
- `include/SessionArrangementRecorder.h`: `Event` now carries `loopOffset`,
  the cumulative loop distance travelled up to that event. `push()` stamps it
  on every event from every producer, as before.
- `src/core/SessionFollow.cpp:435` `syncLoopClock()`: once per period, folds
  every wrap published since the last call (`MidiTakeCapture::publishedWraps()`,
  the publication Song already makes every period) into the offset at the
  length in effect NOW - the length those wraps travelled at, so an extension
  or a late enable counts exactly (a backwards counter rebaselines; the sum
  saturates instead of overflowing).
- `src/core/SessionScheduler.cpp:430`: the sync runs inside `advanceClock`,
  which `processAudio` calls AFTER `consumeResetRequest`. A reset processed
  in the first period after a wrap therefore records its stop with the
  previous period's tick AND the previous period's offset - tick and stamp
  describe the same timeline point (proven below: moving the sync before
  consumption reproduces the reviewer's 828 instead of 60).
- `src/core/Song.cpp:120,170`: the loop length comes from a provider Song
  installs once in its constructor (timeline loop length, 0 when disabled) -
  replacing round 1's per-period publish before the scheduler.
- `src/core/ControlCommandsSessionRecordInternal.h` (`landStopTick`): a
  pair's stop unfolds by `stop.loopOffset - start.loopOffset`. Equal offsets
  (no wrap, or a seek back) unfold nothing, exactly as before; the checkpoint
  length gate, validation and one-step undo see the unfolded pair, unchanged.

Audio thread: sync = one relaxed atomic load + (only when a wrap elapsed) one
provider call reading three timeline scalars + scalar arithmetic; push adds
one field copy. No allocation, lock, wait or logging. The provider pointer is
written once in Song's constructor before audio processing; the offset state
is producer-thread only and the consumer reads only stamped ring slots
(published by the existing release store). TSan does not run on this box.
No serialized format, schema or command changes; old projects load as before.

## Regression test
`tests/src/core/ControlSessionRecordLandLoopTest.cpp` (#823), reworked for
round 2 to use ONLY pre-existing APIs (`MidiTakeCapture::publishPosition`,
Timeline setters, scheduler + land command), so it compiles and runs with the
product change fully reversed - an executable negative control:
- one-wrap and two-wrap spans land as one clip at full duration (144 / 1106);
- a launch inside a later pass keeps its wrapped ticks (900, 192);
- loop lengthened 768 -> 960 during a launch: stop at 100 lands 360 (not 168);
- loop enabled during a launch: same 360;
- reset processed in the first period after a wrap: stop stays tick-consistent,
  length 60 (not 828).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-34.r2/logs)
- RED on round-1 product: `cmake --build build --target ControlSessionRecordLandLoopTest -j4 > build-1.log` EXIT=0;
  `cd build/tests && ctest -R ControlSessionRecordLandLoopTest --output-on-failure > test-1.log` EXIT=8
  (4 span cases FAIL clips=0; guard and reset pass, as predicted for round 1).
- GREEN: `build-2.log` EXIT=0; `test-2.log` EXIT=0 (6/6).
- Siblings: build of SessionArrangementRecordTest/SessionSchedulerTest/SessionSceneFollowTest/
  ControlSessionRecordLandTest/ControlSessionRecordLandUndoTest/ControlSessionRecordLandPlaybackTest/zene
  (`build-3.log`) EXIT=0; family ctest (`test-3.log`) EXIT=0, 7/7 passed.
- Reset-ordering proof (selective break): sync moved before `consumeResetRequest`;
  `build-4.log` EXIT=0; `test-4.log` EXIT=8 - only the reset case fails, length 828 vs 60.
  Temporary line removed afterwards.
- Prescribed 4b (executable this time): `git diff -- <5 product files> > logs/fix.patch` DIFF_EXIT=0 (295 lines);
  `git apply -R logs/fix.patch` EXIT=0; rebuild `build-5.log` EXIT=0 (compiles on round-1 product);
  `ctest -R ControlSessionRecordLandLoopTest > test-5.log` EXIT=8 (4 span cases FAIL);
  `git apply logs/fix.patch` EXIT=0; rebuild `build-6.log` EXIT=0 (incl. zene);
  `ctest -R 'ControlSessionRecordLandLoopTest|ControlSessionRecordLandTest' > test-6.log` EXIT=0.
- Gates: `feature_check.py > gates-1.log` EXIT=0 - fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity and
  file-length all PASS (12 changed files vs the branch base).

Round-1 history (same cluster, previous commit): the original empty-span bug, the
pass-stamp design, its RED/GREEN logs (r1 logs build-1..14/test-1..10, gates-4 EXIT=0)
and the companion-binary registration are in git history; this round replaces the stamp
mechanism and extends the same binary's cases.

## Not verified / limitations
- TSan does not run locally (reasoning above).
- If the loop length changed twice with wraps in between and no scheduler period ran
  in between (periods are ~10ms; the sync runs every period), the elapsed wraps count
  at the length current at the sync. A length edit landing between a wrap and the next
  period's sync is within that same one-period window.
- Follow Actions whose action tick crosses the loop end still never become due under
  the wrapped clock (pre-existing; see Other findings).

## Other findings
- Same wrapped-tick pattern in the sibling WF-055 audio take recorder:
  `SessionAudioRecorder::slotStopped` span `stopTick - startTick`
  (src/core/SessionAudioRecorder.cpp:165) and fixed-length stop scheduling
  `startedTick + length` (src/core/SessionFollow.cpp, afterLaunchEvents). Not touched here.
- The Follow Action due-check across a wrap noted above.

## Self-check
- RED/GREEN (executable): with the product change reversed (`git apply -R fix.patch`)
  the test BUILDS (build-5.log EXIT=0) and FAILS (test-5.log EXIT=8, 4 span cases);
  reapplied, it passes (test-6.log EXIT=0, and test-2.log 6/6). The reset-ordering
  hazard is separately proven: sync-before-consume gives 828 vs 60 (test-4.log EXIT=8).
- Deterministic: injected ticks/wrap counts/loop points only; dummy render thread
  stopped; no sleeps, wall clock or races. The seam used is the pre-existing
  `MidiTakeCapture::publishPosition` publication plus Timeline setters.
- Complete: stamping still funnels through the single `push()` (launch, stop,
  retrigger, follow, scene-follow, reset, takeover all covered); the distance sync
  runs every scheduler period, so length edits and late loop-enables during a launch
  count at their actual lengths (both cases tested); reset stops keep tick/stamp
  consistency in both consumption paths (top-of-period before sync, and in-drain after
  the period's advance). The status handler shares the same pairing.
- No collateral damage: no saved-data/schema/command change; equal-offset pairs are
  identical to before (later-pass guard case + all pre-existing land tests pass);
  standalone scheduler use without a Song provider stamps offset 0 (identity);
  a backwards published wrap counter rebaselines instead of exploding.
- Realtime/undo/commands: audio-thread work is scalar-only (one relaxed load, one
  provider read of three timeline scalars on wrap periods, one field copy per push);
  undo stays the one composite checkpoint (unfolded pairs now reach it correctly);
  no control command added.
- Registration/gates: no new files this round (companion binary and both manifests
  were registered in round 1 and remain); feature_check.py EXIT=0 all PASS (gates-1.log).
- Not ALREADY-FIXED/FALSE-POSITIVE; no GUI files changed, so no screenshot applies.
