FIXED

# new-p12-213 · Original-buffer waveform fallback

The defect is real on the target train, `8e48d6bd35c7c62202d5d0f880e43926500f4e15`. At
non-1:1 zoom past the finest cache, the renderer used a width in frames
with a pointer to interleaved floats. Its scan covered the first half of
the source. The branch's frame-indexed fix starts both extrema from the
two channels of the first frame and scans both channels of every later
frame in the column (`src/gui/SampleThumbnail.cpp:42`, `:155`, `:194`).

The cap from the old scan also excluded the final frame. For a 100-frame
source rendered at 25 pixels, the last column used `[96,99)`. The review
fix already present at the start of round 4 (`58c61220da592e16b248517751ef11d854545a20`)
lets the original-buffer end reach 100, so the column scans `[96,100)`.
The renderer clamps the range before passing it to the helper, which
returns zero extrema for an empty range. The cached source retains its
last-index cap (`src/gui/SampleThumbnail.cpp:44`, `:182`, `:185`, `:200`).

## Test matrix

The six related CTest targets were listed before the source reversal.
The matrix was recorded in `matrix.md` before the reversal.

| Path | Verification |
| --- | --- |
| Normal and cached rendering | The existing Sample Editor and related waveform tests exercise the shared renderer. The GUI fixture starts with a whole-source width within the cache. |
| Original-buffer fallback | Three deterministic `SampleEditorDialogTest` cases exercise a sign change in the back half, unequal channels in the first frame of a column, and a peak only in the final frame. |
| Range limit and exhaustion | The endpoint case reverses only the end cap and checks the last column. Code inspection covers the empty range at `src/gui/SampleThumbnail.cpp:44`. |
| Reconfiguration | A real Zoom In click and a wheel event on the waveform show source frames `[3000,6000)`. Both endpoint variants use the same GUI interaction and fixture. |
| Realtime and state | The renderer runs in GUI paint paths. The product diff is limited to bounds and extrema over the existing sample buffer. |
| Supported builds | Local Linux x86-64 with Qt 6.12.0. The product uses existing C++ and QPainter interfaces. Qt 5.15, MSVC, macOS, and TSan were outside the local run. |

## Self-check

1. **Red and green.** See the assertion results and command exit codes below. The full
   reversal restored the train's `SampleThumbnail.cpp` byte for byte. Both
   reversals kept the test source from the branch.
2. **Determinism.** The fixtures are vectors of 100 fixed stereo frames.
   Each case passes the sample and its image rectangle to
   `SampleThumbnail::visualize` and compares exact pixels in an in-memory
   `QImage`. Test inputs and checks are synchronous. The GUI evidence
   harness separately waits for the socket and the requested view state.
3. **Cause and callers.** Reviewed `SampleSelectionView.cpp:157` (Sample
   Editor), `clips/SampleClipView.cpp:670` and `:837` (ordinary and warped
   clips), `TakeWaveform.cpp:76`, `editors/AutomationEditor.cpp:1237`, and
   `noteeditor/NoteBackgroundAudio.cpp:92`, all under `src/gui/`. Also reviewed
   `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:395` and
   `plugins/SlicerT/SlicerTWaveform.cpp:133` and `:201`. They pass rectangles
   and optional sample ranges, reversal, or gain to the same renderer.
   Cache construction uses the float count (`src/gui/SampleThumbnail.cpp:117`).
   The fallback pairs a frame count with frame storage, including when callers
   crop or reverse the view. Column gain still applies after peak aggregation
   (`:207`). The separate browser peak cache indexes its flat block by
   frame times channel count plus channel (`src/core/BrowserPeakCache.cpp:119`).
   The direct-draw sibling is recorded under Other findings.
4. **Collateral effects.** The product diff adds sample reads and comparisons
   in GUI rendering only. Project formats, loading, audio-period work, undo,
   command registrations, and resource limits are outside the product diff.
   Legacy loading and audio-thread behavior were assessed by inspection.
   The inherited-file registrations are at `tests/upstream-modifications.txt:1161`
   and `:2424`.
5. **Verdict.** The failure is reproducible against the actual train file. The
   FIXED verdict covers the branch's cumulative product and regression changes,
   including the terminal-frame change that was committed before this session.

## Regression evidence

With the endpoint cap alone restored, the final-frame case exited 1.
At `tests/src/gui/SampleEditorDialogTest.cpp:367`, pixel `(24, 3)` was
transparent `#00000000` instead of white `#ffffffff`.

With the entire product patch reversed, CTest exited 8. All three cases
reported the same transparent-versus-white mismatch.

| Regression | Pixel | Assertion |
| --- | --- | --- |
| `originalBufferFallbackAggregatesEveryInterleavedChannel` | `(10, 6)` | `tests/src/gui/SampleEditorDialogTest.cpp:325` |
| `originalBufferFallbackKeepsFirstFrameLargerChannelPeak` | `(10, 3)` | `tests/src/gui/SampleEditorDialogTest.cpp:347` |
| `originalBufferFallbackReachesTheSamplesFinalFrame` | `(24, 3)` | `tests/src/gui/SampleEditorDialogTest.cpp:367` |

With the product patch restored, the final-frame case passed on its own
(QtTest exit 0). All three regressions passed in the six-target CTest run
(exit 0). All eight feature gates passed (exit 0).

## GUI evidence

The control-socket harness imported a 6,000-frame WAV with unequal stereo
channels and a single loud transient at frame 5,999. It opened the Sample
Editor, clicked the visible **Zoom In** button
(`src/gui/SampleEditorDialog.cpp:213`), and wheel-panned the waveform
(`src/gui/SampleSelectionView.cpp:282`). The view moved from `[0,6000)`
to `[3000,6000)`. The 793-pixel viewport then represented the whole source
at 1,586 pixels, past the 1,200-column cache and below the 6,000-pixel
direct-draw width.

`window.screenshot` captured the active dialog after the interaction.
The image shows two waveform heights across the source's back half and a
tall transient at the far right, following a quiet interval. At the last
column, 45 of 45 sampled pixels above the baseline show the transient.
With the cap reverted, 0 of 45 do. See `gui-2.log` and `gui-3.log`.
The initial harness run (`gui-1.log`, exit 1) reached the intended view but
failed the image geometry assertion. The rerun mapped the waveform to its
own top-level window and verified the reverted screenshot.

`sample-editor-final-frame.png` has SHA-256
`4c3396542c99aa1548b11c8673053d7ce77eb63dec4e79e096240e93beb00fb1`.
The named schema file at `/home/kruzzzzy/.config/kads/zene/schemas/proof.json`
was absent. The manifest validator uses the field contract in the brief
when the file is unavailable.

## Commands and exit codes

The logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-213.r4/logs`.
The patch named `fix.patch` is the train-to-branch diff for
`src/gui/SampleThumbnail.cpp`. The patch named `final-frame.patch` is the
same file's diff from `9e3a63caee75de2cabab686a459f71ea9ac78523` through the
initial round-4 tip. Builds and gate commands ran from the worktree root.
CTest and direct QtTest invocations ran from `build/tests`.

In the command block, `$LOGS` is the log path above and `$WORKTREE` is the worktree root.

```bash
# test-1.log  EXIT=0
ctest -N -R '^(SampleEditorDialogTest|SampleEditorDocsTest|AudioFileProcessorWaveViewTest|SlicerTWaveformTest|NoteBackgroundAudioTest|ClipGainEnvelopeTest)$'
# patch-1.log  EXIT=0
git apply -R $LOGS/final-frame.patch
# patch-2.log  EXIT=0
git diff --exit-code HEAD\^ -- src/gui/SampleThumbnail.cpp
# build-1.log  EXIT=0
cmake --build build --target zene SampleEditorDialogTest -j4
# test-2.log  EXIT=1
./SampleEditorDialogTest originalBufferFallbackReachesTheSamplesFinalFrame
# build-2.log  EXIT=0
c++ -std=c++20 -shared -fPIC "$LOGS/zoom-input.cpp" -o "$LOGS/zoom-input.so" $(pkg-config --cflags --libs Qt6Widgets Qt6Test)
# gui-1.log  EXIT=1
python3 $LOGS/waveform-gui.py build/zene $LOGS/zoom-input.so $LOGS/sample-editor-cap-reverted.png missing
# build-3.log  EXIT=0
bash -c c++\ -std=c++20\ -shared\ -fPIC\ \"\$1/zoom-input.cpp\"\ -o\ \"\$1/zoom-input.so\"\ \$\(pkg-config\ --cflags\ --libs\ Qt6Widgets\ Qt6Test\) _ $LOGS
# gui-2.log  EXIT=0
python3 $LOGS/waveform-gui.py build/zene $LOGS/zoom-input.so $LOGS/sample-editor-cap-reverted-2.png missing
# patch-3.log  EXIT=0
git apply $LOGS/final-frame.patch
# patch-4.log  EXIT=0
git apply -R $LOGS/fix.patch
# patch-5.log  EXIT=0
git diff --exit-code 8e48d6bd35c7c62202d5d0f880e43926500f4e15 -- src/gui/SampleThumbnail.cpp
# patch-6.log  EXIT=0
git diff --exit-code HEAD -- tests/src/gui/SampleEditorDialogTest.cpp
# build-4.log  EXIT=0
cmake --build build --target zene SampleEditorDialogTest -j4
# test-3.log  EXIT=8
ctest -R \^SampleEditorDialogTest\$ -V
# patch-7.log  EXIT=0
git apply $LOGS/fix.patch
# patch-8.log  EXIT=0
git diff --exit-code HEAD -- src/gui/SampleThumbnail.cpp tests/src/gui/SampleEditorDialogTest.cpp
# build-5.log  EXIT=0
cmake --build build --target zene SampleEditorDialogTest SampleEditorDocsTest AudioFileProcessorWaveViewTest SlicerTWaveformTest NoteBackgroundAudioTest ClipGainEnvelopeTest -j4
# test-4.log  EXIT=0
./SampleEditorDialogTest originalBufferFallbackReachesTheSamplesFinalFrame
# test-5.log  EXIT=0
ctest -R \^\(SampleEditorDialogTest\|SampleEditorDocsTest\|AudioFileProcessorWaveViewTest\|SlicerTWaveformTest\|NoteBackgroundAudioTest\|ClipGainEnvelopeTest\)\$ -V
# gui-3.log  EXIT=0
python3 $LOGS/waveform-gui.py build/zene $LOGS/zoom-input.so $LOGS/sample-editor-final-frame.png visible
# gate-1.log  EXIT=0
env FEATURE_CHECK_LOG_DIR=$LOGS/gate-details-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WORKTREE
```


The post-commit completion check is recorded with its command and exit
code in `submit-1.log`. The manifest and its validation log are
`proof.json` and `proof-1.log`.

## Other findings

At exactly one pixel per frame, the direct-draw path indexes the
interleaved float pointer using a frame counter
(`src/gui/SampleThumbnail.cpp:176`). That zoom condition is outside the
reported fallback. A separate test for it could use unequal stereo
channels and a back-half transient.
