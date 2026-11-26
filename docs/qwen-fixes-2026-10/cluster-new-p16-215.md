FIXED

# new-p16-215 - audio loop frames used the song tempo instead of the supplied tempo

## Verdict: REAL

`sessionaudio::prepare(song, column, slot, tempo)` (`src/core/SessionAudioCells.cpp:248`) bakes the warp with the supplied
`tempo` (`bakeParamsFor(slot, tempo)`, line 260; `src/core/SessionAudioBake.cpp:45`) but converted the loop region's ticks to
frames with `Engine::framesPerTick()`, which is always the SONG tempo's figure (`src/core/Engine.cpp:152-155`,
`include/Engine.h:98`). A caller supplying a different tempo (a scene tempo) got a warped clip at the scene tempo and loop
boundaries at the song tempo.

Today's only production caller, `src/core/SessionPlayback.cpp:217`, passes `song->getTempo()`, so the defect shows for any
other tempo the function is given (the function's documented contract in `include/SessionAudioCells.h:96-102`).

## Fix

`src/core/SessionAudioCells.cpp:262-265`: frames per tick = `Engine::framesPerTick() * (song.getTempo() / tempo)`.
When the supplied tempo equals the song's, the ratio is exactly 1.0, so the result is bit-identical to before (no change to
saved projects or the song-tempo path). `tempo <= 0` still yields 0 (unchanged). Nothing runs on the audio thread (model
thread only); no commands added; no header changed.

## Regression test

`tests/src/core/SessionAudioCellPlaybackTest.cpp` `theLoopFramesFollowTheSuppliedTempo`: loop start 192 / length 384 ticks,
prepared at the song tempo (matches an independently computed value) and at twice the song tempo (must be half). Deterministic:
no timing, no sleeps.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-215.r1/logs)

- RED (before fix): `cmake --build build --target zene SessionAudioCellPlaybackTest -j4` build-1.log EXIT=0;
  `cd build/tests && ctest -R SessionAudioCellPlaybackTest --output-on-failure` test-1.log EXIT=8
  (`atScene.shape.loopStartFrames ... returned FALSE`, test .cpp:467; 15 pass, 1 fail).
- GREEN: same build build-2.log EXIT=0; same ctest test-2.log EXIT=0.
- 4b: `git diff -- src/core/SessionAudioCells.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0;
  rebuild build-3.log EXIT=0; ctest test-3.log EXIT=8 (FAILED, 715 - SessionAudioCellPlaybackTest);
  `git apply logs/fix.patch` EXIT=0; rebuild build-4.log EXIT=0; ctest test-4.log EXIT=0 (100% passed).
- Family: `ctest -R "SessionPlayback|SessionAudio|SessionCell"` test-5.log EXIT=0, 6/6 passed (after building the 5 other
  targets, build-5.log EXIT=0).
- Gates: `feature_check.py <worktree>` gates-1.log EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

## Self-check

submit_check.py (submit-1.log) EXIT=0, RESULT: PASS.

- Fails without / passes with the fix: reverted run test-3.log EXIT=8 (FAILED), restored run test-4.log EXIT=0.
- Deterministic: the test uses fixed tick values (192/384), a tempo derived from the song tempo (x2) and a closed-form
  expected frame count from the engine rate; no clocks, sleeps or threads.
- Complete: the only caller of `prepare()` in src is `src/core/SessionPlayback.cpp:217` (passes the song tempo, so its
  result is unchanged); the only tempo-dependent conversions in `prepare()` are the warp (already used `tempo`) and the two
  loop lines now fixed. Sibling `SessionAudioBake.cpp:45` already used the supplied tempo.
- No collateral damage: for tempo == song tempo the scale factor is exactly 1.0 (same float result as before); no saved-data
  format, limit or check changed; `tempo <= 0` still gives 0 frames.
- Not an ALREADY-FIXED/FALSE-POSITIVE verdict.

Delegation: Haiku ran the RED build+test, the GREEN build+test, the 4b revert/re-apply cycle and the sibling-family ctest
run; I verified the logs (test-3/4/5 tails) and the git diff myself.

## Other findings

None.
