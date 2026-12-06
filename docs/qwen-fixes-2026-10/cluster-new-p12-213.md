FIXED

# new-p12-213 · Original-buffer waveform fallback

The bug reproduces on target train `050/m0-train-62` at
`8e48d6bd35c7c62202d5d0f880e43926500f4e15`. Its fallback uses frame indices
with a pointer to interleaved floats, so the scan reads the first half of the
source. The fix in `87605e4349` and `95a5090adc` is included in tested commit
`4f8883cae9e5cd1d4f05610e3cbe9ea1ec2ac458`. In that commit,
`src/gui/SampleThumbnail.cpp:155` selects a source width in frames and
`src/gui/SampleThumbnail.cpp:182` computes the column's frame range.
`src/gui/SampleThumbnail.cpp:191` passes the range to `peakOfFrameRange`
(`src/gui/SampleThumbnail.cpp:42`), which initializes the extrema from both
channels of the first frame and scans both channels in subsequent frames.

## Test matrix

| Path | Evidence |
|---|---|
| Normal waveform and cached source | `SampleEditorDialogTest`, `AudioFileProcessorWaveViewTest` and `SlicerTWaveformTest` passed. The GUI fixture starts within the finest cached width. |
| Zoom fallback | `originalBufferFallbackAggregatesEveryInterleavedChannel` uses a 100-frame stereo fixture with a sign change in the middle. At 21 pixels the crossing column needs data from both halves. |
| First-frame stereo extreme | `originalBufferFallbackKeepsFirstFrameLargerChannelPeak` puts the positive maximum in the larger channel of the first frame in a column, with negative values in the remaining frames. |
| Source range exhaustion | The frame helper returns zero peaks for an empty range at `src/gui/SampleThumbnail.cpp:44`. This was checked by inspection. The cache and its limits are outside the product diff. |
| Reconfiguration | The real Zoom In button changes a view of 6,000 frames to 3,000 frames. Its screenshot demonstrates the original-buffer fallback. |
| Audio thread | The change is in QPainter rendering. The helper reads frames and compares values. |
| Platforms | Built and tested on Linux with Qt 6.12. The software change uses existing `SampleFrame` and standard C++ operations. Qt 5.15, MSVC, macOS and TSan were outside the local run. |

## Commands and results

`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-213.r3/logs`.
Builds and gates ran from the worktree root. The CTest commands below ran from
`build/tests`. Each EXIT is the status of the command before log processing.

| Command | EXIT | Evidence |
|---|---:|---|
| `ctest -N -R '^(SampleEditorDialogTest\|AudioFileProcessorWaveViewTest\|SlicerTWaveformTest)$' > "$LOGS/test-1.log" 2>&1` | 0 | Three configured targets listed |
| `git diff 8e48d6bd35c7c62202d5d0f880e43926500f4e15 4f8883cae9e5cd1d4f05610e3cbe9ea1ec2ac458 -- src/gui/SampleThumbnail.cpp > "$LOGS/fix.patch"` | 0 | Only this cluster's product diff |
| `git apply -R "$LOGS/fix.patch"` | 0 | `patch-1.log`. Red file matched the train byte for byte, including the signed clip-gain code. Regression tests matched the pinned commit. |
| `cmake --build build --target zene SampleEditorDialogTest -j4 > "$LOGS/build-1.log" 2>&1` | 0 | Red build |
| `ctest -R '^SampleEditorDialogTest$' --output-on-failure > "$LOGS/test-2.log" 2>&1` | 8 | One target ran. Both cluster cases failed at their waveform assertions. |
| `git apply "$LOGS/fix.patch"` | 0 | `patch-1.log`. Restored source and tests matched the pinned commit. |
| `cmake --build build --target zene SampleEditorDialogTest AudioFileProcessorWaveViewTest SlicerTWaveformTest NoteBackgroundAudioTest ClipGainEnvelopeTest -j4 > "$LOGS/build-2.log" 2>&1` | 0 | Green build |
| `ctest -R '^(SampleEditorDialogTest\|AudioFileProcessorWaveViewTest\|SlicerTWaveformTest\|NoteBackgroundAudioTest\|ClipGainEnvelopeTest)$' -V > "$LOGS/test-3.log" 2>&1` | 0 | All five targets passed, including both named regressions |
| `c++ -std=c++20 -shared -fPIC "$LOGS/zoom-input.cpp" -o "$TMPDIR/zoom-input.so" $(pkg-config --cflags --libs Qt6Widgets Qt6Test) > "$LOGS/build-3.log" 2>&1` | 0 | Offscreen Qt input helper, compiled outside the product |
| `python3 "$LOGS/waveform-gui.py" build/zene "$TMPDIR/zoom-input.so" "$LOGS/sample-editor-zoom.png" > "$LOGS/gui-1.log" 2>&1` | 0 | Real Zoom In click and control-socket screenshot |
| `FEATURE_CHECK_LOG_DIR="$LOGS/gate-details-1" python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py "$PWD" > "$LOGS/gate-1.log" 2>&1` | 0 | All eight gates passed with the prepared cache for `8e48d6bd35c7c62202d5d0f880e43926500f4e15` |
| `python3 "$LOGS/validate-proof.py" "$LOGS" "$PWD" > "$LOGS/proof-2.log" 2>&1` | 0 | Brief's field contract, pinned diff, named regressions, GUI exit and screenshot hash verified |
| `FEATURE_CHECK_LOG_DIR="$LOGS/submit-gate-details-1" python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py "$PWD" new-p12-213 > "$LOGS/submit-1.log" 2>&1` | 0 | Clean-tree preflight returned PASS before the report update |

The red run reported transparent `#00000000` where it expected white
`#ffffffff` at pixel `(10, 6)` (`tests/src/gui/SampleEditorDialogTest.cpp:325`)
and at `(10, 3)` (`tests/src/gui/SampleEditorDialogTest.cpp:347`). The green
log shows both test names as PASS.

## GUI evidence

The socket harness imported a stereo WAV whose amplitude changes 4:1 at frame
3,000. It opened the Sample Editor without a zoom argument. The Qt input helper
clicked the visible **Zoom In** button wired at `src/gui/SampleEditorDialog.cpp:213`.
The view changed from `[0, 6000)` to `[1498, 4498)`. The 793-pixel waveform
widget represents the whole source at 1,586 pixels after the click, beyond the
finest cache width of 1,200 and distinct from the 6,000-frame direct-draw
width. `window.screenshot` then captured the active dialog. The capture shows
the focused Zoom In button and a visibly taller waveform on the left than on
the right. `gui-pixels-1.log` records waveform fill heights of 143 and 35 pixels.

`sample-editor-zoom.png` has SHA-256
`3b8e78c5d504401ed26ea1ca31d1393fa299e13b13ec770e97316c094474ecef`.
The screenshot entry in `proof.json` has only `kind`, `path` and `sha256`.
The named schema file `/home/kruzzzzy/.config/kads/zene/schemas/proof.json`
is absent in this lane. Validation used the closed field contract reproduced
in the brief. Direct validation against the official file remains unverified.

## Self-check

1. **Red and green.** Both named assertions fail on the train's product file
   (CTest exit 8) and pass after restoring the fixed product file (exit 0).
   `patch-1.log` verifies the train product file, the pinned regression tests
   and related train files during red, and the restored files during green.
2. **Determinism.** Both regression cases pass fixed `SampleFrame` values to
   `SampleThumbnail::visualize` with a `QPainter` on an in-memory `QImage` and
   compare exact pixels. There is no time-based assertion, sleep or concurrent
   action in either case.
3. **Cause and callers.** The fallback now uses frame indices with frame data.
   The cached source is built from a flat pointer and a channel-count-scaled
   length at `src/gui/SampleThumbnail.cpp:117`. Gain is applied after source
   selection at `src/gui/SampleThumbnail.cpp:204`. Reviewed GUI paint sites in
   `src/gui/SampleSelectionView.cpp:157`, `src/gui/clips/SampleClipView.cpp:670`
   and `:837`, `src/gui/TakeWaveform.cpp:76`,
   `src/gui/editors/AutomationEditor.cpp:1237`,
   `src/gui/noteeditor/NoteBackgroundAudio.cpp:92`,
   `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:395`, and
   `plugins/SlicerT/SlicerTWaveform.cpp:133` and `:201`. They share the same
   renderer without converting source indices. The direct-draw sibling is
   documented below.
4. **Scope.** The product diff contains GUI peak calculations only. There are
   no changes to project reading or writing, undo, registered commands,
   audio-thread scheduling, buffer ownership or resource limits. Legacy
   project loading was assessed from the diff. Local verification focused on
   the waveform and the train's clip-gain tests.
5. **Verdict.** The target train reproduces the failure, so the branch is
   submitting the existing product and test changes as FIXED. The
   inherited-file registration is in `tests/upstream-modifications.txt:1161`
   and `:2424`, and the registration gate passed.

## Other findings

- At exactly one pixel per frame, `src/gui/SampleThumbnail.cpp:176` still
  indexes the interleaved float pointer with a frame counter. This is the
  distinct direct-draw branch excluded by the finding. A focused follow-up
  should exercise that branch with unequal stereo channels and a back-half
  transient.
- `src/gui/SampleThumbnail.cpp:185` still caps the cached source's exclusive
  end at the last index. The original-buffer fallback now reaches the frame
  count, so the sample's final frame is aggregated (QA review fix below).

## QA review fix

The review's round-2 point - the fallback's exclusive end stopped at the last
index, leaving the sample's final frame out of the last column - is fixed on
top of this branch: `src/gui/SampleThumbnail.cpp:185` lets the original-buffer
end reach the frame count, and
`originalBufferFallbackReachesTheSamplesFinalFrame`
(`tests/src/gui/SampleEditorDialogTest.cpp:351`) holds it with a peak only in
the sample's final frame. That case alone fails without the new line
(transparent `#00000000` where it expects white `#ffffffff` at pixel `(24, 3)`,
exit 1) and passes with it; with the whole product change reversed all three
cluster cases fail (CTest exit 8).
