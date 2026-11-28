ALREADY-FIXED

# Cluster new-p12-213 — original-buffer waveform fallback read half the interleaved samples

## Verdict

ALREADY-FIXED on this branch (`bugs/qwen-new-p12-213`) by two earlier commits for this cluster:

- `87605e4349` "Fix original-buffer waveform fallback reading half the sample (cluster new-p12-213)"
- `95a5090adc` "Fix waveform fallback dropping the larger first-frame channel (cluster new-p12-213, round 2)"

This session re-read the code and re-ran the tests. It made no product change.

## Evidence (code, as of this session)

- `src/gui/SampleThumbnail.cpp:42-57` — `peakOfFrameRange(const SampleFrame*, begin, end)` walks `SampleFrame`s and takes
  min/max over both channels (`left()` and `right()`) of every frame in `[begin, end)`. `maxPeak` starts from the first
  frame's larger channel (`:47`).
- `src/gui/SampleThumbnail.cpp:188-193` — the original-buffer branch (`useOriginalBuffer`) calls
  `peakOfFrameRange(m_buffer->data(), beginIndex, endIndex)`. `m_buffer->data()` is a `SampleFrame*`, so the width
  `finerThumbnailWidth = m_buffer->size()` (`:155`, frames) and the indices (`:182-183`) are in the same unit. This is the
  finding's suggested fix ("index the original data as `SampleFrame`s").
- The reported defect (indexing the flat float array `data()->data()` with frame indices, so only the first half of the
  audio was read) is gone from the fallback. The remaining uses of the flat float pointer are `:117-119`, which builds the
  cached thumbnail from `size() * DEFAULT_CHANNELS` floats (correct), and `:176` (see "Other findings").
- `git log -S peakOfFrameRange -- src/gui/SampleThumbnail.cpp` lists `87605e4349` as the commit that introduced it.

## Regression tests that exist (tests/src/gui/SampleEditorDialogTest.cpp)

- `originalBufferFallbackAggregatesEveryInterleavedChannel()` — 100-frame stereo sample, +0.5 then -0.5, drawn at 21 px;
  column 10 straddles the sign change, so both halves must reach the waveform.
- `originalBufferFallbackKeepsFirstFrameLargerChannelPeak()` — first frame `(0.8, 0.2)` followed by `-0.5` frames at 25 px.

## Commands run this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-213.r1/logs`. Run by the Haiku assistant; exit codes
and test names read from its report and confirmed in `test-1.log` by the assistant.

| Command | EXIT | Result |
|---|---:|---|
| `cmake --build build --target zene SampleEditorDialogTest AudioFileProcessorWaveViewTest SlicerTWaveformTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` | 0 | built |
| `cd build/tests && ctest -R '^(SampleEditorDialogTest\|AudioFileProcessorWaveViewTest\|SlicerTWaveformTest)$' -V > logs/test-1.log 2>&1; echo EXIT=$?` | 0 | 3/3 tests passed; QtTest totals 3, 29 and 9 passed, 0 failed; both `originalBufferFallback...` cases print `PASS` |

## Not verified this session

- The red proof (test fails with the product fix reverted) was not re-run. The previous round recorded it
  (`SampleEditorDialogTest.cpp` failing with `#00000000` with the fix reverted, EXIT 8). That record is not re-checked here.
- `feature_check.py` could not run: it exits 1 (`logs/gate-1.log`) because its own `git checkout --detach` of the baseline tree is refused by the lane's bunny-guard (`is not allowed in a Bunny lane`). No product file changed in this session, so no new complexity or file-length item exists; this is unverified by the gate itself.

## Other findings

- `src/gui/SampleThumbnail.cpp:174-178` — the exactly-one-pixel-per-frame branch (`drawOriginalBuffer`) still reads
  `m_buffer->data()->data()[i]`, i.e. the flat float array indexed by frame number. For `i` in `[0, frames)` that covers only
  the first half of the interleaved data (every other value is the right channel), the same class of defect. The finding
  explicitly excludes this case ("but not to exactly one pixel per frame"), so it was not changed here.
- `src/gui/SampleThumbnail.cpp:182-183` clamps `endIndex` to `finerThumbnailWidth - 1`, so the last frame is unreachable in the
  fallback's last column (noted by the previous round as well).

Delegation: Haiku ran the build and ctest commands above and reported exit codes and per-test results.
