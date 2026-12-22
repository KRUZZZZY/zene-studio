FIXED

# Cluster new-p14-360-port: demux read errors treated as a clean end of file

## The bug (REAL)

`MediaStream::feed` in `src/core/VideoFfmpeg.cpp` (before the fix, lines 96-105) read packets with
`while (av_read_frame(format, packet) >= 0)` and fell through on **any** negative return to
`draining = true; avcodec_send_packet(codec, nullptr);` - the clean-end-of-file flush. `av_read_frame`
returns `< 0` both for `AVERROR_EOF` at the end of the file and for real errors (I/O error, invalid
data), so a truncated or unreadable stream mid-file was handed to both callers as a finished decode:

- `VideoAudioExtract::decodeAll` (`src/core/VideoAudioExtract.cpp`) looped on `receive()`, then flushed
  the resampler and returned success, so `extract()` published a truncated WAV as the whole extraction.
- `VideoDecoder::advanceTo` (`src/core/VideoDecoder.cpp`) stopped decoding and `frameAt` showed the last
  frame before the error as though it were the frame for the requested time.

## The fix

- [include/VideoFfmpeg.h:55](../../include/VideoFfmpeg.h#L55) - `MediaStream` records `readError` (0 = none),
  documented against `draining` (set only by a clean end).
- [src/core/VideoFfmpeg.cpp:95](../../src/core/VideoFfmpeg.cpp#L95) - `feed()` now checks each
  `av_read_frame` result: `AVERROR_EOF` breaks to the existing drain/flush exactly as before
  ([src/core/VideoFfmpeg.cpp:110](../../src/core/VideoFfmpeg.cpp#L110)); any other negative code records
  `readError` and returns false without flushing
  ([src/core/VideoFfmpeg.cpp:101](../../src/core/VideoFfmpeg.cpp#L101),
  [src/core/VideoFfmpeg.cpp:107](../../src/core/VideoFfmpeg.cpp#L107)). While `readError` stands, `feed`
  refuses to read again. `open`/`close` reset it ([src/core/VideoFfmpeg.cpp:66](../../src/core/VideoFfmpeg.cpp#L66),
  [src/core/VideoFfmpeg.cpp:76](../../src/core/VideoFfmpeg.cpp#L76)); a seek that works clears it
  ([src/core/VideoFfmpeg.cpp:134](../../src/core/VideoFfmpeg.cpp#L134)), a refused seek keeps the prior state,
  matching the earlier failed-seek semantics.
- [src/core/VideoDecoder.cpp:131](../../src/core/VideoDecoder.cpp#L131) - `frameAt`'s seek decision moved to
  `Impl::needsSeek`, which also returns true when a read error stands (a working seek clears it, a refused
  one is remembered by `seekFailed`); after `advanceTo`, a standing read error returns an empty image
  instead of the frame before the error ([src/core/VideoDecoder.cpp:217](../../src/core/VideoDecoder.cpp#L217)).
- [src/core/VideoAudioExtract.cpp:246](../../src/core/VideoAudioExtract.cpp#L246) - `decodeAll` marks the
  decode not-whole when `readError` stands, so the WAV is never published; `decodeFailureText` reports it as
  `cannot read the video's audio (...)` instead of the cancellation fallback
  ([src/core/VideoAudioExtract.cpp:255](../../src/core/VideoAudioExtract.cpp#L255)).

Callers and siblings checked: the only product `av_read_frame` site is this `feed` (searched `src/` for
`av_read_frame`, `avcodec_send_packet`, `avcodec_receive_frame`); both `receive()` callers above are wired;
the `extractVideoAudio` callers in `src/core/ControlCommandsVideo.cpp` keep the same signature and error
channel. The `while (av_read_frame(...) >= 0)` in `tests/src/core/VideoTestClipTest.cpp:77` is a test
fixture reader, not product code, and is unchanged. No control commands, undo state, saved data or file
formats are touched; `MediaStream` runs on the frame-pump worker / extraction thread, never the audio
thread (see the ownership note in [include/VideoFfmpeg.h:47](../../include/VideoFfmpeg.h#L47)), and the
change adds no allocation, lock, wait or log to any per-period path. No limit was added, so no legitimate
caller can trip one; the clean-EOF path (`AVERROR_EOF` -> drain -> flush) is byte-for-byte the old behaviour.

## Regression test

[tests/src/core/VideoFfmpegTest.cpp:153](../../tests/src/core/VideoFfmpegTest.cpp#L153)
`demuxReadErrorIsNotCleanEndOfFile` (existing file/target, already registered). It uses only the
pre-existing public surface (`draining`, `seek`, `receive` via a counting helper), so the product patch
reverses cleanly under it. Deterministic seam, no timing/sleeps/races: the clip is made at test time by
the existing `videotest::makeClip` AVI fixture, the stream is seeked to 0, then the public
`AVIOContext::read_packet` is replaced with a callback that always returns `AVERROR(EIO)`
([tests/src/core/VideoFfmpegTest.cpp:62](../../tests/src/core/VideoFfmpegTest.cpp#L62)) and the demuxer
buffer is flushed ([tests/src/core/VideoFfmpegTest.cpp:68](../../tests/src/core/VideoFfmpegTest.cpp#L68)).
The test asserts the fixture really errored (`pb->error == AVERROR(EIO)`), that no frames come out, that
`draining` stays false on this and a repeated read (a clean end is the only thing that sets it - the two
seek cases pin that down), and that frames flow again after the working callback is restored and a seek
that works clears the failure (reconfiguration path). A no-FFmpeg build leaves this one case out (comment
in the test); no skip macro was added.

## Evidence

All logs are numbered files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-360-port.r2/logs`. Builds ran from the worktree root,
`ctest` from `build/tests`, every command unpiped with its exit code echoed into the log line shown here.

| Step | Exact command | EXIT / result |
|---|---|---|
| Build regression test on unfixed code (`build-1.log`) | `cmake --build build --target VideoFfmpegTest -j4` | 0 |
| **RED, unfixed** (`test-1.log`) | `ctest -R '^VideoFfmpegTest$' --output-on-failure` | **8**; `FAIL! ... demuxReadErrorIsNotCleanEndOfFile() '!media.draining' returned FALSE. (a demux read error must not be taken for a clean end of file)` |
| First fix build (`build-2.log`) | `cmake --build build --target zene VideoFfmpegTest VideoTrackTest VideoTestClipTest -j4` | 0 |
| First fix test (`test-2.log`) | `ctest -R '^VideoFfmpegTest$' --output-on-failure` | 8 - only the test's recovery expectation failed (it demanded a clean EOF after recovery; see below) |
| Test adjusted: recovery asserts frames flow after the clearing seek (`build-3.log`, `test-3.log`) | build `VideoFfmpegTest`, then same `ctest` | 0 / **0** GREEN |
| Video family, first run (`test-4.log`) | `ctest -R 'Video' --output-on-failure` | 8; the 5 built tests passed, 6 were Not Run (binaries never built in this tree) and `NoFfmpegVideoClipsCompileCheck` failed on the unbuilt `VideoClipsTest` moc |
| Build the missing family binaries (`build-4.log`) | `cmake --build build --target VideoClipsTest VideoDecoderDisplayTest VideoTestClipPortabilityTest VideoAudioNameTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest -j4` | 0 |
| Video family, all built (`test-5.log`) | `ctest -R 'Video' --output-on-failure` | **0**; 12/12 passed |
| Gates, first run (`feature-check-1.log`) | `python3 .../feature_check.py <worktree>` | **1**; complexity FAIL: `VideoDecoder::frameAt` CCN 12 (the two added branches) |
| Refactor: seek decision extracted to `Impl::needsSeek`; build (`build-7.log`), targeted tests (`test-8.log`) | build `zene VideoFfmpegTest VideoTrackTest VideoDecoderDisplayTest`; `ctest -R '^(VideoFfmpegTest\|VideoTrackTest\|VideoDecoderDisplayTest)$'` | 0 / 0 |
| Gates, second run (`feature-check-2.log`) | `python3 .../feature_check.py <worktree>` | **0**; all 8 gates PASS |
| **Reverse proof:** save product diff, reverse it | `git diff -- include/VideoFfmpeg.h src/core/VideoFfmpeg.cpp src/core/VideoDecoder.cpp src/core/VideoAudioExtract.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| Reversed build (`build-8.log`) | `cmake --build build --target zene VideoFfmpegTest -j4` | 0 |
| **Reversed RED** (`test-9.log`) | `ctest -R '^VideoFfmpegTest$' --output-on-failure` | **8**; same `!media.draining` failure at `VideoFfmpegTest.cpp(172)` |
| Restore product patch | `git apply .../logs/fix.patch` | 0 |
| Restored build (`build-9.log`) | `cmake --build build --target zene VideoFfmpegTest -j4` | 0 |
| **Restored GREEN** (`test-10.log`) | `ctest -R '^VideoFfmpegTest$' --output-on-failure` | **0** |
| Family rebuilt against final code (`build-10.log`), family run (`test-11.log`) | build the 8 Video test targets; `ctest -R 'Video' --output-on-failure` | 0 / **0**; 12/12 passed, including both NoFfmpeg compile checks |
| Gates with this report present (`feature-check-3.log`) | `python3 .../feature_check.py <worktree>` | **0**; all 8 gates PASS (6 changed files) |

The `test-2.log` iteration: after a read error and a clearing seek, FFmpeg's AVI demuxer reports the old
EIO again at physical end-of-file (its `AVIOContext::error` is sticky across `av_seek_frame`; verified
with a standalone probe against the same clip, scratch deleted afterwards). Packets stream correctly, so
the recovery assertion checks that frames flow again rather than demanding a clean EOF through the
fixture's replaced callback. That is FFmpeg-side state, not this change's contract.

## Files committed

- `include/VideoFfmpeg.h`
- `src/core/VideoFfmpeg.cpp`
- `src/core/VideoDecoder.cpp`
- `src/core/VideoAudioExtract.cpp`
- `tests/src/core/VideoFfmpegTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p14-360-port.md` (this report)

No registration-file changes: every changed source was already listed, and the gates pass as shown above.

## Self-check

- **Regression test fails without the fix, passes with it:** RED exit 8 on the unfixed code (`test-1.log`)
  and again with only the product patch reversed (`test-9.log`, `build-8.log` exit 0); GREEN exit 0 with
  the patch applied (`test-10.log`, `build-9.log` exit 0). The test references only pre-existing API
  (`draining`), so the reversed run is a real test failure, not a compile error.
- **Deterministic, no timing/sleeps/races:** the failure is injected through the public AVIO seam -
  `pb->read_packet` replaced by `failingRead` returning `AVERROR(EIO)`, buffer flushed, stream seeked to
  a known position (`seek(0.0)`) on a clip generated at test time. The fixture asserts `pb->error ==
  AVERROR(EIO)` so a fixture that stops failing is a loud failure.
- **Fix at the cause, complete:** the cause was `feed()` collapsing every negative `av_read_frame` into
  the EOF flush. Both `receive()` callers were checked and wired (`VideoDecoder::frameAt` via
  `needsSeek` + post-`advanceTo` check; `VideoAudioExtract::decodeAll` + `decodeFailureText`), the state
  lifecycle (`open`/`close`/`seek`) keeps them consistent, and `src/` has no other product
  `av_read_frame` site. The 12-test Video family passes on the final code (`test-11.log`).
- **No collateral damage:** no saved format, project data or limit changes; `AVERROR_EOF` takes the exact
  old drain/flush path, so clean files decode and extract exactly as before (family tests above, incl.
  `VideoTrackTest`'s extraction cases). The only new state is the in-memory `readError`.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED; the pre-fix code at
  `src/core/VideoFfmpeg.cpp` lines 96-105 cited above is the evidence the bug was real.

## Other findings

- `feed()` still ignores `avcodec_send_packet`'s result (a packet the decoder refuses is skipped and
  reading continues). Not the reported defect; behaviour preserved deliberately.
- After a transient read error and a successful seek, FFmpeg's AVI demuxer can still report the old
  error code at physical end-of-file (sticky `AVIOContext::error`, observed in the probe described
  above). Packets before that point decode normally; the error is now surfaced as an error rather than
  silently taken for a clean end, which is the correct direction for this fix.
