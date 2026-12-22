# The waveform lane: ranged peaks and sample reads (Q050-523, Rune E7)

`browser.peaks` answers at most 2,048 buckets over a WHOLE file, by path, as JSON (Phase 0: a 5 minute
recording zoomed to one second has about 7 buckets on screen; 2,048 pairs cost 121 KB of JSON). An
arrangement or sample editor needs peaks for any frame range at any zoom, and the samples themselves at
sample level. Three commands in the existing `sample` group do that; `browser.peaks` is unchanged.

| command | what it answers |
| --- | --- |
| `sample.peaks {clip \| path, start_frame?, end_frame?, buckets, channels?, encoding?}` | min/max per bucket over a source frame range |
| `sample.read {clip \| path, start_frame, frames, channels?, encoding?}` | the float32 PCM of a source frame range |
| `sample.release {handle}` | deletes a handle file an `encoding: "file"` reply wrote |

All three are `not_mutating` (A16 rows in `src/core/ControlReversibilityTableDevices.cpp`): nothing in the
project changes and nothing is journalled.

## Coordinates: source frames

Every range is in **source frames**: frames of the decoded sample at its own rate - a clip's `SampleBuffer`
(`clip`), or the file libsndfile decodes (`path`) - never ticks. A frame is always a left/right pair, the
engine's `SampleFrame` model: a mono file is dual-mono (left == right) and a file of more than two channels
contributes its first two, which is `SampleDecoder`'s own rule, so the same file by path and loaded into a
clip gives the same frames (the socket test asserts byte-identical answers). `source_channels` reports the
file's (or buffer's) own channel count.

`start_frame` defaults to the start of the default range and `end_frame` to its end; both are clamped to
`[0, frames]` and the reply's `start_frame`, `end_frame` and `range_frames` are the range **as applied**. A
range with no frames left after clamping (or inverted) is refused `invalid_args`.

### A clip's frames, and how they reach the timeline

For `clip`, the default range is the clip's **audible** frames, and the reply carries what a front end needs
to place the buckets:

| field | meaning |
| --- | --- |
| `window` `{source_in, source_out}` | the clip's authored window, in play frames (`SampleClip::sampleWindow`) |
| `audible` `{source_in, source_out}` | the buffer frames the clip sounds: the window itself, or for a reversed clip its mirror `[frames - source_out, frames - source_in)` (`SampleClip::audibleWindow`) |
| `reversed` | the clip plays its buffer backwards: buffer frame `f` sounds at play frame `frames - 1 - f`, so draw `audible` right to left |
| `position_ticks`, `start_time_offset_ticks` | the clip's start on the timeline and its offset |
| `frames_per_tick` | source frames per tick at the clip's rate (`SampleClip::clipFramesPerTick`: tempo, stretch) |
| `lead_frames` | a frame-exact edit's sub-tick lead (ED-021), 0 for most clips |
| `warped` | warp markers exist: the linear mapping below does not hold, read `warp.list` |
| `clip_start_frame`, `sample_rate`, `frames`, `path` | as `clip.get_state` reports them (`start_frame` there) |

With no warp markers, play frame `p` (from `window.source_in`) sounds at tick
`position_ticks + start_time_offset_ticks + (p - window.source_in + lead_frames) / frames_per_tick`
(`SampleClip::timelinePosAt`, `src/core/SampleClip.cpp:991`); for a forward clip `p` is the buffer frame,
for a reversed one `p = frames - 1 - f`. The engine does not draw for the caller: the reply states the
mapping, the caller applies it.

## Buckets

`buckets` is 1..8192 (the schema refuses others, typed, before any work). 8192 is wider than any display
draws one bucket a pixel at (an 8K screen is 7,680), and the largest answer - 8192 buckets x 2 channels x
8 bytes = 128 KiB, 171 KiB as base64 - stays far below the server's 8 MiB reply cap.

Bucket `i` of `B` over `[start, end)` (`n = end - start` frames) covers
`[start + n*i/B, start + n*(i+1)/B)` (integer division), so every frame is in exactly one bucket and widths
differ by at most one frame. When the range has fewer frames than the request has buckets, the answer has
one bucket per frame (`buckets` = `range_frames`, `one_bucket_per_frame: true`, `frames_per_bucket` = 1):
never a bucket narrower than a frame, which would be invented data. `requested_buckets` echoes the request.

## The binary layout (`format: "f32le"`)

Values are IEEE-754 **float32, little-endian**, 4 bytes each, unscaled (full scale is +-1.0 exactly as the
engine holds the samples; a 16-bit file's sample `v` is `v / 32768`).

- **sample.peaks:** per bucket, per channel, `min` then `max`. `channels: "mix"` (the default) is one
  channel, `(L + R) / 2` computed per frame (its own extremes - they are not derivable from L's and R's):
  `[b0.min, b0.max, b1.min, b1.max, ...]`, `buckets * 8` bytes. `channels: "split"` is left then right:
  `[b0.Lmin, b0.Lmax, b0.Rmin, b0.Rmax, b1.Lmin, ...]`, `buckets * 16` bytes. `channel_order` says which
  (`"mix"` or `"left,right"`).
- **sample.read:** per frame, per channel: `"split"` (the default) `[f0.L, f0.R, f1.L, ...]`, `"mix"`
  `[f0, f1, ...]` with `(L + R) / 2`. `read_frames * channels * 4` bytes.

Every reply states `format`, `encoding` (the one used), `bytes`, `channels`, and `buckets` or `read_frames`.

### Encodings

| `encoding` | where the bytes are |
| --- | --- |
| `"json"` | `values`: the same floats as a JSON array (exact: a float32 widens to a double losslessly) |
| `"base64"` | `base64`: the bytes, standard base64 |
| `"file"` | `handle` (32 lowercase hex digits) and `handle_path`: a file holding exactly `bytes` bytes |
| `"auto"` (default) | base64 when the payload is at most 256 KiB, else a handle file |

Every peaks answer is at most 128 KiB, so `auto` always inlines peaks. The three encodings carry the same
bytes (the socket test decodes all three and compares them byte for byte).

### Handle files

`encoding: "file"` writes the payload to a file and replies with its handle, which works on Linux, Windows
and macOS without shared memory (`include/WaveformHandles.h`):

- one private directory per instance, made by `QTemporaryDir` under the instance's temporary directory
  (`QDir::tempPath()`, so `TMPDIR`): an unguessable `zene-waveform-XXXXXX` name, mode 0700 on POSIX, made on
  the first write;
- a handle is 128 bits from the system CSPRNG; its file `<handle>.f32` is created with `O_CREAT|O_EXCL`
  (`QIODevice::NewOnly`): an existing name - a symlink included - fails rather than being followed;
- a directory that has gone missing or been replaced by a symlink is never written through (or removed
  through): a fresh one is made;
- `sample.release` accepts only a well-formed handle this instance wrote (`invalid_args` for anything else
  shaped like a path, `not_found` for a released or evicted one);
- bounded: 32 files and 128 MiB, oldest evicted first; a single payload over 128 MiB is refused;
- every file and the directory are removed when the instance quits (`aboutToQuit`).

## Speed: the peak pyramid

A range up to **524,288 frames** (11.9 s at 44.1 kHz) is answered by scanning its frames (`method: "scan"`).
A wider range is answered from a **peak pyramid**: min/max of left, right and mix per 256, 4,096 and 65,536
frames, built once per source in one sequential pass (`method: "pyramid"`, and the reply's `pyramid`
reports `levels`, `bytes`, `build_ms`). A bucket is assembled from whole entries of the coarsest level that
fits inside it, then finer levels toward its edges, and the source's own frames for the remainder (under
256 frames a side), so the answer **equals** a scan of every frame (`WaveformPeaksTest` compares the two on
400 random ranges, including ranges not aligned to any level and ranges ending in the partial last entry).
A narrow range whose buckets are at least 512 frames wide uses a pyramid that is already built.

The build runs on one worker thread, through `TaskCenter` (`task.list` kind `waveform_pyramid`, cancellable
with `task.cancel`). Until it is built, a wide request answers at once with `status: "building"`, `task`
and `retry_ms`; the caller asks again (or draws a narrower range, which is always answered). A failed build
is remembered for that source and the request refused `refused` with its reason, not retried in a loop.
Pyramids are cached in memory, least recently used evicted past **64 MiB** (about 24 ten-minute stereo
sources); a file is keyed on its canonical path, modification time and size, a clip on its buffer (an
edited clip has a new buffer, so a stale pyramid is never used).

### Where the samples come from, and why reading them off the audio thread is safe

- A clip's frames come from its `SampleBuffer`, taken as a `shared_ptr<const SampleBuffer>` on the control
  thread (`Sample::buffer()`, `include/Sample.h:118`). The buffer is immutable once made: every destructive
  edit makes a transformed COPY and swaps it in through `SampleClip::setSampleBuffer`
  (`src/core/ControlCommandsSampleEdit.cpp:27`). The worker holds its own reference
  (`WaveSource::factory`, `src/core/ControlSampleWaveform.cpp`), so the frames cannot be freed or changed
  under it; the audio thread only reads the same memory. Nothing here writes engine state, takes a lock the
  audio thread takes, or runs on the audio thread (`BufferSource`, `src/core/WaveformPeaks.cpp`).
- A file is read through libsndfile by whichever thread uses it, each with its own `SNDFILE` handle
  (`FileSource`); nothing is shared between the control thread and the worker.
- The pyramid cache, the job table and the handle store belong to the control thread; a finished pyramid is
  handed to it with a queued call and adopted there (`WaveformPyramids::runOnWorker`), as `PeakJobs` does.

## sample.read bounds

At most **16,384 frames** in `json`, **131,072** in `base64` (1 MiB raw, a 1.4 MB reply) and **1,048,576**
in `file` (8 MiB stereo) per call; more is refused `invalid_args` naming the cap, before any work. The caps
keep one call to milliseconds on the control thread (2^19 frames as base64 measured a 5.6 MB reply and
58 ms p50, which is why the base64 cap is 2^17). For more, read the range in pages of `frames` from
successive `start_frame`s.

## Measurements

`tests/control-sample-peaks.py` (ctest `ControlSamplePeaks`), this box (CachyOS, 20 cores, shared with
other builds), 2026-11-28, release build; a 10 minute stereo 16-bit WAV at 44.1 kHz (26,460,000 frames,
106 MB), generated by the test. Round trips are client side (request sent to reply parsed in Python), after
the pyramid is built; 2048 buckets, `channels: "mix"`. Application run (the `--engine` serve-mode run
measured the same or faster):

| window | auto (= base64) p50 / p95 | json p50 / p95 | file p50 / p95 | reply (auto / json / file) |
| --- | --- | --- | --- | --- |
| 100 ms, 250 random | 0.15 / 0.22 ms | 1.05 / 1.23 ms | 0.08 / 0.16 ms | 22.6 KB / 76.5 KB / 0.9 KB |
| 10 s, 60 random | 2.12 / 2.78 ms | 2.93 / 3.67 ms | 2.37 / 2.99 ms | 22.6 KB / 77.0 KB / 0.9 KB |
| whole file, 30 | 1.26 / 1.57 ms | 2.29 / 2.56 ms | 0.82 / 1.34 ms | 22.6 KB / 78.9 KB / 0.9 KB |

(the `file` round trip does not include reading the file). The 10 s window is scanned (215 frames a
bucket); the whole file comes from the pyramid.

- **Acceptance** ("a 10 minute file zoomed to 100 ms draws from real data in one round trip under 5 ms"):
  p95 0.22 ms in the default encoding; asserted `< 5 ms` by the test.
- **Pyramid build** for the 10 minute stereo source: 32-46 ms from a clip's buffer, 61-111 ms from the file
  (page cache warm), on the worker; 2,645,464 bytes. The first whole-file request answers `building` at once;
  the next ready answer came 52 ms (clip) / 105-158 ms (file) later.
- **First request** for a 100 ms window of a never-seen clip: scanned, 0.07-0.14 ms in the engine.
- **The surface during a build:** a second connection's `control.ping` p95 0.17-0.45 ms, max 2.2 ms, while
  the file's pyramid was built (asserted `< 25 ms`).
- **sample.read** (clip, random offsets): 4,410 frames 0.15-0.2 ms (base64, 47.7 KB) / 1.6-2 ms (json,
  155 KB); 131,072 frames 5-6 ms as base64 (1.4 MB) / 0.4-0.7 ms as a file; 1,048,576 frames 6 ms as a file.
- `clip.import_file` of the 10 minute file: 0.4 s.
