FIXED

# Cluster 3742: "Feature analysis decodes the entire audio file into memory"

## Verdict

Round 1 said ALREADY-FIXED. The reviewer was right that this missed a reachable path: the WAV/FLAC/OGG decoders were
already windowed (commit 608e53a1b0), but a DrumSynth (`.ds`) sample still went through `decodeSampleDS`, which rendered and
allocated the whole sample and only then cut it to the 20 s window. A `.ds` with a 438020-unit envelope at the supported
Stretch=1000% is about 99 s (4,382,400 frames at the test engine's rate), as `data/samples/drumsynth/misc/verylong.ds` shows at 100%.
That path is now fixed too.

## Cause and fix

- Before: `SampleDecoder::decodeLimited` (`src/core/SampleDecoder.cpp`) called `decodeSampleDS(file)`, which called
  `DrumSynth::GetDSFileSamples` for the whole length (`new int16_t[channels * Length]`, loop `while (tpos < Length)`), built a
  full `std::vector<SampleFrame>`, then `resize` + `shrink_to_fit`.
- After:
  - `include/DrumSynth.h`: `GetDSFileSamples(..., std::int64_t maxFrames = 0)`. With `maxFrames > 0` it renders and allocates only the
    whole 1200-frame blocks covering the window and still returns the file's full length (`Length`). The default keeps every existing caller unchanged.
    New `static renderedFrameCount(length, maxFrames)` states how many frames the buffer holds.
  - `src/core/DrumSynth.cpp`: `renderLength = renderedFrameCount(Length, maxFrames)` sizes the allocation and bounds the render loop; the
    rendering is sequential, so the prefix is identical to the full render. `Length` is still returned.
    No new branches in `GetDSFileSamples` (complexity gate: no new item).
  - `src/core/SampleDecoder.cpp`: new `renderDrumSynth(file, maxSeconds, totalFrames)`; `decodeSampleDS` (the unbounded decoder-table entry) calls it with no window,
    `decodeLimited` calls it with `maxSeconds`. The result vector is created at exactly the window size (no whole-file vector, no `shrink_to_fit`).
  - `LMMS_TESTING`-only seam `DrumSynth::lastRenderedFramesForTesting()` reports the frames the last render on this thread sized itself for.

## Tests (`tests/src/core/BrowserFeaturesWindowTest.cpp`, already registered in `tests/CMakeLists.txt` and `tests/fork-sources.txt`)

- `longDrumSynthRendersOnlyTheWindow`: tone-only `.ds` (envelope 438020, Stretch 1000): window is exactly `ceil(20*rate)` frames with capacity equal,
  `totalFrames` > 4x the window and equal to the full `decode()` length, the render size equals `renderedFrameCount(total, window)` (< window + 1200),
  and every window frame equals the full render's.
- `analyseOfLongDrumSynthIsBounded`: `BrowserFeatures::analyse` of that file is valid, reports the whole duration (> 80 s) and rendered less than 21 s of frames.
- `shortDrumSynthIsRenderedWhole`: a sample shorter than the window is rendered whole.
- Deterministic: a tone-only render has no random source; the assertions are frame counts from the seam and comparison with a second render. No timing, sleeps or threads.
  The test calls `Engine::init(true)` because DrumSynth renders at the engine's rate.

## Red / green (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/3742.r2/logs/`)

The product hunks add a seam the test calls, so a full `git apply -R` of `fix.patch` would only fail to compile. To get a meaningful red I reverted
only the behaviour: in `renderDrumSynth` the call `GetDSFileSamples(..., engineRate, maxFrames)` was temporarily `..., engineRate, 0)` (render the whole file, as before).

- RED: `cmake --build build --target zene BrowserFeaturesWindowTest -j4 > build-2.log 2>&1` EXIT=0; `cd build/tests && ctest -R BrowserFeaturesWindow --output-on-failure > test-2.log 2>&1` EXIT=8.
  `longDrumSynthRendersOnlyTheWindow` FAILED: `Actual (rendered): 4382400`, `Expected: 882000` (`BrowserFeaturesWindowTest.cpp:125`);
  `analyseOfLongDrumSynthIsBounded` FAILED (`:148`). Totals: 11 passed, 2 failed.
- Fix restored by reversing that one-word edit; `git diff` of the three product files matched `fix.patch` byte for byte (`diff` printed SAME).
- GREEN: `cmake --build build --target zene BrowserFeaturesWindowTest SampleDecoderLimitTest SampleDecoderShortReadTest SampleDecoderOggChannelTest SampleDecoderOggStateTest DrumSynthTest DrumSynthLevelTest ImportDetectionTest SampleBufferResampleTest -j4 > build-3.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R 'BrowserFeatures|SampleDecoder|DrumSynth|ImportDetection|SampleBufferResample' --output-on-failure > test-3.log 2>&1` EXIT=0, "100% tests passed out of 9" (family incl. the DrumSynth and decoder tests).
- An earlier green run (`build-1.log` EXIT=0, `test-1.log` EXIT=8) had two Ogg tests "Not Run" because I had not built them; `build-3`/`test-3` build and pass them.
- Gates: `python3 .../feature_check.py <worktree> > gates.log 2>&1` EXIT=0, `RESULT: PASS` (complexity and file-length: no new item in my files).

## Self-check

- Test fails with the behaviour reverted and passes with it: yes, EXIT=8 (`test-2.log`) then EXIT=0 (`test-3.log`). The revert is the manual one-word edit above, for the reason given.
- Deterministic: yes; seam is `DrumSynth::lastRenderedFramesForTesting()` plus exact frame counts, tone-only fixture.
- Fix at the cause and complete: other callers of `GetDSFileSamples` (`SampleDecoder.cpp` via `renderDrumSynth`; tests `DrumSynthTest`, `DrumSynthLevelTest`, `ImportDetectionTest`, `SampleBufferResampleTest`) use the default `maxFrames = 0`, which renders the whole file as before and all of those tests pass.
  The other `decodeLimited` callers (`ControlCommandsClipImportFile.cpp:220`, `ImportDetection.cpp:90`, `LibraryCellAudio.cpp:354`) get the window and the full length as before; the window is exactly their requested window (size `ceil(seconds*rate)`).
- No collateral damage: the unbounded `decode()` path and the render output are unchanged (window frames equal the full render's frames, asserted); no saved data, control command or audio-thread code touched (decoding runs on the caller's thread).
  A DrumSynth window `maxSeconds` that is not a frame count is still refused (`boundedFrameCount`), now before rendering instead of after.
- Verdict evidence: `src/core/SampleDecoder.cpp` `renderDrumSynth` / `decodeLimited`; `src/core/DrumSynth.cpp` `renderedFrameCount`, `renderLength` allocation and loop bound.

## Delegation

Delegation: Haiku ran the green build/test (build-1/test-1), the red build/test (build-2/test-2) and the final green build/test (build-3/test-3); I read the failure lines it reported and confirmed the restored diff against `fix.patch` myself.

## Other findings

- `ControlCommandsBrowserMedia.cpp:249`, `ControlCommandsDeviceTools.cpp:374` and `ControlCommandsDrumRack.cpp:198` still call the full `SampleDecoder::decode`; not assessed.
