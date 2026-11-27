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

Not done (unverified): I did not re-run the red/green revert of 608e53a1b0, because there is no
product change in this session to revert; the counter assertions in `analyseUsesBoundedDecodePath`
are what pin the integration path.

## Delegation

Haiku ran the build and the ctest run and reported both EXIT codes; I read `logs/test-1.log` myself to confirm.

## Other findings

- `ControlCommandsBrowserMedia.cpp:249`, `ControlCommandsDeviceTools.cpp:374` and `ControlCommandsDrumRack.cpp:198`
  still call the full `SampleDecoder::decode`. I did not check whether each needs the whole file, so I make no claim about them.
