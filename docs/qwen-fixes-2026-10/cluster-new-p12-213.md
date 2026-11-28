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

## Round 2: red/green proof and GUI screenshot (this session)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-213.r2/logs` (`LOGS`). The product fix is the cumulative diff of
`src/gui/SampleThumbnail.cpp` from `87605e4349^` to HEAD, saved as `LOGS/fix.patch` (`git diff 87605e4349^ HEAD -- src/gui/SampleThumbnail.cpp`, EXIT=0).
All steps run by Haiku; I checked the exit codes and failure text in `LOGS/test-red.log` and `LOGS/test-green.log` myself.

| Step | Command | EXIT |
|---|---|---:|
| Reverse the fix | `git apply -R LOGS/fix.patch` | 0 |
| RED build | `cmake --build build --target zene SampleEditorDialogTest -j4 > LOGS/build-red.log 2>&1` | 0 |
| **RED** (`build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > LOGS/test-red.log 2>&1` | **8** |
| Reapply the fix | `git apply LOGS/fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene SampleEditorDialogTest -j4 > LOGS/build-green.log 2>&1` | 0 |
| **GREEN** (`build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > LOGS/test-green.log 2>&1` | **0** |
| Tree after | `git status --short` | empty |

RED output (`test-red.log`): `FAIL! : originalBufferFallbackAggregatesEveryInterleavedChannel()` with `Actual (image.pixelColor(10, 6)): #00000000`,
`Expected #ffffffff` (`SampleEditorDialogTest.cpp:295`); `FAIL! : originalBufferFallbackKeepsFirstFrameLargerChannelPeak()` with
`Actual (image.pixelColor(10, 3)): #00000000` (`:317`); `Totals: 27 passed, 2 failed`. GREEN (`test-green.log`): `100% tests passed out of 1`.

GUI harness. Driver `LOGS/gui/shot.py` (built on `tests/control_socket_harness.py`) starts the real `build/zene` offscreen,
writes a 400-frame stereo WAV (frames 0-199 square wave at +-26000, frames 200-399 at +-6500), then over the control socket runs
`clip.import_file`, `window.sample_editor {"clip": "clip-10", "zoom": "all"}` (reply `frames 400, view 0..400`) and
`window.screenshot {"window": "active"}`, then `control.quit`.

- Command: `python3 LOGS/gui/shot.py build/zene LOGS/gui > LOGS/gui/shot.log 2>&1` — **EXIT=0**.
- Screenshot: `LOGS/gui/sample-editor.png`, 815 x 331, 18763 bytes, sha256 `380b1b0a286267a35531dd1e77d60be54c2e339b02bb271e35e6c99558afea22`.
- It shows the Sample Editor with a loud first half and a quiet second half across the full width (the old defect would
  stretch only the loud half over the whole view). A 400-frame sample has a 80-column finest cached thumbnail; the ~800 px view
  is wider than that and is not 400, so it takes the original-buffer fallback. Both channels carry identical data, so the
  picture shows one trace; the per-channel logic is covered by the unit tests above, not by the screenshot.

## Self-check

1. **Test fails with the product change reverted, passes with it.** Yes: RED EXIT=8, GREEN EXIT=0 (table above). The reverted diff is
   the whole `SampleThumbnail.cpp` change from `87605e4349^`.
2. **Deterministic.** Yes. The tests render a fixed in-memory `SampleBuffer` (constant `SampleFrame`s) into an offscreen `QImage` and read
   pixels; no timing, sleeps, threads or files. The seam is `SampleThumbnail::visualize` taking a `QPainter` on a `QImage`.
3. **Fix at the cause and complete.** The cause was indexing the flat float array by frame count; `peakOfFrameRange` now takes `SampleFrame*`
   (`src/gui/SampleThumbnail.cpp:42-57`, call at `:188-193`). Siblings checked: the cached-thumbnail branch (`:195-202`) is a separate source
   and is unaffected; the one-pixel-per-frame branch is outside the finding (see Other findings). `visualize` callers (AudioFileProcessorWaveView,
   SampleEditorDialog, SlicerT) were re-run: `AudioFileProcessorWaveViewTest`, `SampleEditorDialogTest`, `SlicerTWaveformTest` passed (EXIT 0, above).
4. **No collateral damage.** Display-only code: no project or saved-data format touches it, no limit or check was added, and the cached path is unchanged.
5. **ALREADY-FIXED evidence.** `src/gui/SampleThumbnail.cpp:42-57` and `:191` (code); commits `87605e4349` and `95a5090adc`; tests green.
   Audio thread: `SampleThumbnail::visualize` is GUI paint code; nothing in this branch's change runs on the audio thread.

## Gates

`feature_check.py` fails here before it measures anything: it runs `git -C .../gate-baselines/tree checkout -q --detach <sha>`, which the lane's
bunny-guard refuses (`logs r1/gate-1.log`: `is not allowed in a Bunny lane`). Other clusters on this train hit the same refusal
(`cluster-new-p12-260.md`, "Gates"). No product file changed this session, so no new complexity or file-length item can have been added by it.
This gate is unverified.

## Not verified this session

- `feature_check.py` could not run: it exits 1 (`logs/gate-1.log`) because its own `git checkout --detach` of the baseline tree is refused by the lane's bunny-guard (`is not allowed in a Bunny lane`). No product file changed in this session, so no new complexity or file-length item exists; this is unverified by the gate itself.

## Other findings

- `src/gui/SampleThumbnail.cpp:174-178` — the exactly-one-pixel-per-frame branch (`drawOriginalBuffer`) still reads
  `m_buffer->data()->data()[i]`, i.e. the flat float array indexed by frame number. For `i` in `[0, frames)` that covers only
  the first half of the interleaved data (every other value is the right channel), the same class of defect. The finding
  explicitly excludes this case ("but not to exactly one pixel per frame"), so it was not changed here.
- `src/gui/SampleThumbnail.cpp:182-183` clamps `endIndex` to `finerThumbnailWidth - 1`, so the last frame is unreachable in the
  fallback's last column (noted by the previous round as well).

Delegation: Haiku ran the builds and ctests (round 1 family run; round 2 red/green cycle). DeepSeek was asked for the GUI screenshot but its sandbox could not write to the log folder, so I wrote and ran `shot.py` myself; the PNG hash it reported matched mine.
