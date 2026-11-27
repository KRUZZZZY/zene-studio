ALREADY-FIXED

# Cluster 3742: "Feature analysis decodes the entire audio file into memory"

## Verdict

The defect was real on the base the finding was written against, and it is already fixed on this
branch by commit 608e53a1b0 "feat(browser): bound feature analysis to the analysis window (Q050-048)".
No product code was changed in this session. The earlier SKIPPED-SCOPE note ("the decoder has no
windowed decode") is out of date: the decoder now has one.

## Evidence (read this session)

- `src/core/BrowserFeatures.cpp:121-130`: `analyse` calls
  `SampleDecoder::decodeLimited(path, FeatureSeconds)` (`:123`), not `SampleDecoder::decode`. It
  mixes only `std::min(window size, FeatureSeconds * rate)` frames (`:127-128`), and takes the
  duration from `bounded->totalFrames / rate` (`:130`), i.e. the file metadata, as the finding asks.
- `src/core/SampleDecoder.cpp:408-432`: `decodeLimited` refuses a non-positive or non-finite window
  (`:415`), then tries `boundedSF` (`:416`, libsndfile: reads only the window, total frames from the
  header), `boundedOggVorbis` (`:418`, `reserve(wanted)` and a chunked read, total from
  `ov_pcm_total`, `:332-340`), and only for DrumSynth (which renders whole) cuts and
  `shrink_to_fit`s (`:421-430`).
- The public `decode()` is unchanged (`:393-406`); other callers keep the full decode.
- Regression test already present: `tests/src/core/BrowserFeaturesWindowTest.cpp`, registered in
  `tests/CMakeLists.txt:1117` and `tests/fork-sources.txt:2758`.
  - `analyseUsesBoundedDecodePath` (`:138-147`) fails if `analyse` goes back to `decode()`:
    it asserts 0 full decodes and 1 limited decode through the `LMMS_TESTING` call counters.
  - `longFileDecodesOnlyTheWindow` (`:96-115`, wav/flac/ogg, 600 s file): window buffer is
    exactly 20 s of frames, capacity within one chunk of it, `totalFrames` is the whole length,
    `analyse().durationSeconds` is the whole file's.
  - `peakBufferDoesNotScaleWithFileLength` (`:118-135`): a 60 s and a 600 s file give equal buffer
    capacity; the full decode of the 60 s file is larger (negative control).
  - `headerWithoutLengthStillReportsDuration` (`:167-181`): streamed WAV header, true duration still reported.

## Commands run (copied from logs in the log folder)

- `cmake --build build --target zene BrowserFeaturesWindowTest SampleDecoderLimitTest -j4 > logs/build-1.log 2>&1` EXIT=0
- `cd build/tests && ctest -R 'BrowserFeatures|SampleDecoderLimit' --output-on-failure > logs/test-1.log 2>&1` EXIT=0
  - `BrowserFeaturesWindowTest` Passed, `SampleDecoderLimitTest` Passed, "100% tests passed out of 2" (`logs/test-1.log`).

## Red/green proof (second session, r1)

There is no product change to revert, so I simulated the pre-fix code: I temporarily changed
`BrowserFeatures::analyse` back to `SampleDecoder::decode(path)` (diff kept in
`logs/revert-simulation.patch`), ran the test, then restored the file with
`git checkout -- src/core/BrowserFeatures.cpp` (`git status --short` empty, EXIT=0).

- RED: `cmake --build build --target zene BrowserFeaturesWindowTest -j4 > logs/build-3.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R BrowserFeaturesWindow --output-on-failure > logs/test-3.log 2>&1` EXIT=8:
  `BrowserFeaturesWindowTest::analyseUsesBoundedDecodePath()` FAILED, `Actual (calls.full): 1, Expected: 0`
  (`BrowserFeaturesWindowTest.cpp:145`). The other 9 test functions passed.
- GREEN (fix as committed): `cmake --build build --target zene BrowserFeaturesWindowTest SampleDecoderLimitTest -j4 > logs/build-4.log 2>&1` EXIT=0;
  `cd build/tests && ctest -R 'BrowserFeatures|SampleDecoderLimit' --output-on-failure > logs/test-4.log 2>&1` EXIT=0,
  "100% tests passed out of 2".

## Self-check

- Test fails with the product change reverted and passes with it: yes, EXIT=8 (`logs/test-3.log`) then EXIT=0 (`logs/test-4.log`), above.
  The revert was a manual edit restoring `decode()`, not `git apply -R` of a fix patch, since the fix is in an earlier commit (608e53a1b0).
- Deterministic: yes. `analyseUsesBoundedDecodePath` uses the `LMMS_TESTING` decode call counters
  (`SampleDecoder::resetDecodeCallCountsForTesting` / `decodeCallCountsForTesting`) and a generated WAV; the other tests compare buffer sizes and
  capacities. No timing, sleeps or threads.
- Fix at the cause and complete: `analyse` is the only decode in `BrowserFeatures.cpp` (`:123`). Other bounded callers already use `decodeLimited`
  (`ControlCommandsClipImportFile.cpp:220`, `ImportDetection.cpp:90`, `LibraryCellAudio.cpp:354`). Remaining full-`decode` callers are listed under Other findings; I did not assess them.
- No collateral damage: public `decode()` is unchanged, and `decodeLimited` is a new entry point; the window is 20 s, matching the previous measurement span
  (`std::min(size, FeatureSeconds * rate)`, `:127`). `durationSeconds` still reflects the whole file (`:130`). No saved data or control commands are involved.
- ALREADY-FIXED evidence: `src/core/BrowserFeatures.cpp:123` (`decodeLimited`), `:130` (duration from `totalFrames`), `src/core/SampleDecoder.cpp:408`.

## Delegation

Haiku ran the red build and test (build-3 / test-3) and the green build and test (build-4 / test-4); I read the log tails myself to confirm the exit lines and the failing test.
The first session's Haiku ran build-1 / test-1.

## Other findings

- `ControlCommandsBrowserMedia.cpp:249`, `ControlCommandsDeviceTools.cpp:374` and `ControlCommandsDrumRack.cpp:198`
  still call the full `SampleDecoder::decode`. I did not check whether each needs the whole file, so I make no claim about them.
