ALREADY-FIXED

# new-p11-62: audio quantization can drop transients on reversed clips

## Verdict
ALREADY-FIXED on this branch. The reported defect (ascending-only marker rule dropping all but the first transient of a
reversed clip) was fixed in commit b11a696f1e ("fix(warp): a reversed clip keeps every transient, in order"), an ancestor of
HEAD 1da5f2b760 (and of 8e48d6bd35) (`git merge-base --is-ancestor b11a696f1e HEAD` -> exit 0).

## Evidence (code)
- `src/core/ControlCommandsWarpQuantize.cpp:75-78`: each transient is paired with `clip.playFrameFor(frame)` and the pairs are
  sorted, so transients are walked in play-frame order, in which the marker set is strictly increasing in both coordinates
  (the finding's own suggested fix: "process transients in playback order while keeping the marker set valid").
- `src/core/ControlCommandsWarpQuantize.cpp:92`: the marker is written as `WarpMarker{playFrame, moved}`, i.e. in the play-frame
  coordinate the warp map is written in.
- `src/core/SampleClip.cpp:996-1008`: `playFrameFor` mirrors the frame over the buffer for a reversed sample and clamps it to the
  window.
- Existing regression tests: `tests/src/core/WarpQuantizeTest.cpp:205` `aReversedClipKeepsEveryTransientInOrder` (4 transients,
  expects 4 markers, strictly increasing in tick and frame) and `:241` `aTrimmedReversedClipQuantisesTheAudioItPlays`.

## Evidence (runs; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-62.r2/logs)
1. Current code, `cmake --build build --target WarpQuantizeTest -j4 > build-green.log 2>&1` EXIT=0;
   `cd build/tests && ctest -R WarpQuantize --output-on-failure > test-green.log 2>&1` EXIT=0 ("100% tests passed out of 1").
2. Mutation proving the tests catch the reported bug: I temporarily deleted the `std::sort(ordered.begin(), ordered.end());` line
   (patch saved as mutation.patch; this restores the finding's described behaviour of consuming transients in source order).
   Build EXIT=0 (build-red.log); `ctest -R WarpQuantize --output-on-failure > test-red.log 2>&1` EXIT=8 with:
   - `aReversedClipKeepsEveryTransientInOrder`: `Actual (warp.size()): 1  Expected (4): 4` at WarpQuantizeTest.cpp:215
   - `aTrimmedReversedClipQuantisesTheAudioItPlays`: `Actual (warp.size()): 1  Expected (2): 2` at WarpQuantizeTest.cpp:254
   This is exactly the finding's symptom ("only one marker despite multiple detected transients").
3. Mutation reverted with `git apply -R mutation.patch` (EXIT=0, `git status --short` empty); rebuild EXIT=0 (build-restored.log),
   `ctest -R WarpQuantize` EXIT=0, 100% passed (test-restored.log).

No product change was made, so no new test or fix.patch applies; the existing tests already fail without the fix and pass with it.

## Self-check
- Verdict backed by evidence seen this session: code lines above were read this session; red/green runs are in the logs.
- No product code, header, command or test changed; nothing for registration, realtime, or undo.
- No skips in tests (none added).
- Test fails without the fix / passes with it: with the sort line removed `ctest -R WarpQuantize` EXIT=8 (test-red.log,
  warp.size() 1 vs 4 and 1 vs 2); with it present EXIT=0 (test-green.log, test-restored.log). The product change is reverted via the
  mutation, not via git history, because b11a696f1e does not reverse-apply cleanly (later edits in the file).
- Deterministic: `aReversedClipKeepsEveryTransientInOrder` uses a synthetic burst buffer (`clicks(true)`) and direct
  `warp.quantize` calls; no timers, sleeps or threads.
- Complete: the only consumer of `playFrameFor` in the quantise path is this loop (SampleClip.cpp:806 maps the same way for
  `clipTransientFrames`); forward clips have play frame == source frame, so their marker set is unchanged.
- No collateral damage: no code changed in this job; saved projects load as before.
- ALREADY-FIXED evidence: ControlCommandsWarpQuantize.cpp:75-78 and :92, SampleClip.cpp:996-1008 (see Evidence above).

## Other findings
None.

Round 2 (re-run in the r2 log folder after r1 ended without a commit): all three cycles were re-run this session; logs build-green/test-green, build-red/test-red (EXIT=8, warp.size() 1 vs 4 at WarpQuantizeTest.cpp:215 and 1 vs 2 at :254), build-restored/test-restored (EXIT=0), mutation reverted with `git apply -R mutation.patch` EXIT=0. `feature_check.py` gates.log: RESULT PASS, GATES_EXIT=0.

Delegation: Haiku ran the three build+ctest cycles (green, mutated/red, restored) and reported exit codes and failing assertions, which I verified in the logs; I made and reverted the mutation and wrote this report myself.
