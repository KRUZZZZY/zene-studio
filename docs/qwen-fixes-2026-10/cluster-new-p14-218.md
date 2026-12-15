FIXED

# cluster new-p14-218: reversed pitch notes from unsigned underflow

## Verdict: REAL
`f_cnt_t` is `std::uint64_t` (`include/LmmsTypes.h:43`). `Segmenter::close()` (`src/core/PitchTrack.cpp`) tested
`at - current.start >= minFrames`. `current.start` is either an `onsetInWindow()` result or a
`pitchBoundaryInWindow()` result, and that search covers `frame - Window .. frame + Window` (`PitchTrack.cpp:156-157`),
so a note can start up to `Window` frames *ahead* of the hop that follows. The next hop's `at`, its boundary estimate,
or a silence edge can then be earlier than `current.start`. The subtraction wrapped, the length check passed, and a note
with `end < start` was pushed. `feed()` also started the next note at that earlier onset.

Reproduced before the fix (`test-1.log`): `note.end >= note.start returned FALSE (length 500: note 2000..1792)`.

## Fix (src/core/PitchTrack.cpp)
- `Segmenter::close()` clamps `end = max(at, current.start)` before the checked subtraction.
- New `Segmenter::notBeforeOpenNote()` clamps the onset of the next note to the open note's start; `detectNotes()` applies
  it to every `onsetFor()` result, so a pitch-boundary estimate, the `return at` path and the onset search share it.
- Behaviour for non-pathological input is unchanged (all existing AudioAnalysisTest pitch cases pass). Control thread
  only (`detectNotes` is a control-thread analysis function); no audio-thread code touched, no commands added.

## Test
`tests/src/core/PitchTrackShortClipTest.cpp::noNoteEndsBeforeItStarts` - deterministic synthetic back-to-back tones
(lengths 200..2000 frames, four pitches, seed-free), asserts `end >= start` for every note. No timing or threads.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p14-218.r1/logs)
- RED (no product change): `cmake --build build --target PitchTrackShortClipTest -j4` BUILD=0 (build-1.log);
  `cd build/tests && ctest -R PitchTrackShortClip --output-on-failure` EXIT=8 (test-1.log).
- GREEN: build-2.log BUILD=0; `ctest -R "PitchTrack|AudioAnalysis"` EXIT=0 (test-2.log) - AudioAnalysisTest and
  PitchTrackShortClipTest pass.
- 4b: `git diff -- src/core/PitchTrack.cpp > fix.patch && git apply -R fix.patch` exit 0; rebuild BUILD=0 (build-3.log);
  `ctest -R PitchTrackShortClip` RED_EXIT=8 (test-3-red.log); `git apply fix.patch` exit 0; rebuild BUILD=0
  (build-4.log); `ctest -R PitchTrackShortClip` GREEN_EXIT=0 (test-4-green.log).
- Gates: `feature_check.py <worktree>` GATES_EXIT=0, RESULT: PASS (gates.log): fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS.

## Self-check
- No QSKIP/xfail added. New function `notBeforeOpenNote` is CCN 2; the test is CCN 3 (complexity gate PASS).
- No header changed; no new file (test file already registered in tests/CMakeLists.txt).

- Red/green: with `fix.patch` reverted the test fails (RED_EXIT=8, `length 500: note 2000..1792`); with it applied it passes (GREEN_EXIT=0). The test calls only `detectNotes()`, which exists on the base.
- Deterministic: fixed synthetic sines at 11025 Hz, fixed lengths; no clock, sleep or threads.
- Complete: all `Segmenter` paths that set a start or end (`close()` for key change/silence/tail, `feed()` onset, `onsetFor()` boundary / `return at` / `onsetInWindow`) are covered by the two clamps; `detectNotes` is the only user (`ControlCommandsAudioAnalysis.cpp:96`) and no signature changed.
- No collateral: pure analysis of a clip, nothing saved or loaded; no limit added; output is unchanged unless a note would have been reversed.
- Not ALREADY-FIXED / FALSE-POSITIVE: verdict is FIXED.

## Other findings
None.

Delegation: none. Haiku was unavailable this session and the DeepSeek worker was not used; builds and tests were small and run directly.
