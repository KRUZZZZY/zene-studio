# Cluster new-p12-213 — FIXED

## Verdict

FIXED. The finding is real: the original-buffer fallback of `SampleThumbnail::visualize()` indexed the
channel-interleaved float array with frame indices, so a stereo sample only contributed its first half
(left channel) to the drawn waveform.

## Evidence

- `src/gui/SampleThumbnail.cpp:117-119` (constructor) — the cache is built from the flat buffer and knows the
  interleaving: `flatBufferSize = m_buffer->size() * DEFAULT_CHANNELS` (2 channels).
- `src/gui/SampleThumbnail.cpp:155` — `finerThumbnailWidth = useOriginalBuffer ? m_buffer->size() : ...`, i.e. the
  source width of the fallback is a count of FRAMES (line 135 before the fix), so `beginIndex`/`endIndex` (lines
  170-171) are frame indices as well.
- `src/gui/SampleThumbnail.cpp:156-162` before the fix — the fallback aggregated
  `std::minmax_element(flatBuffer + beginIndex, flatBuffer + endIndex)` over `m_buffer->data()->data()`, which is the
  interleaved array of `m_buffer->size() * DEFAULT_CHANNELS` floats. Frame `n` lives at flat offsets `2n` and `2n+1`,
  so the whole scan stayed inside the first `size()` floats = the left channel. Zoomed past the finest cached
  thumbnail (width `size * 2 / 10`), `src/gui/SampleThumbnail.cpp:143` (line 123 before the fix) selects this
  fallback and every column of a stereo waveform was drawn from the left channel's first half, stretched over the
  full width.
- `include/SampleFrame.h:189` — `SampleFrame` is `std::array<sample_t, DEFAULT_CHANNELS>`, and
  `SampleBuffer::data()` (`include/SampleBuffer.h:80`) returns `const SampleFrame*`, so the fallback can index frames
  directly instead of the flat float array.
- The exactly-one-pixel-per-frame branch (`src/gui/SampleThumbnail.cpp:142-147` before the fix, `162-167` after) is
  untouched: the finding's `when` excludes it ("but not to exactly one pixel per frame").

The fix adds a file-local helper `peakOfFrameRange()` (`src/gui/SampleThumbnail.cpp:40-59`) that walks
`SampleFrame`s and takes the true minimum and maximum over both channels of every frame in `[beginIndex, endIndex)` —
the same extremes `std::minmax_element` produced, so every other waveform path renders identically. The call site is
`src/gui/SampleThumbnail.cpp:177-182`.

## Regression

`tests/src/gui/SampleEditorDialogTest.cpp:239` `originalBufferFallbackAggregatesEveryInterleavedChannel()`
(`ctest -R '^SampleEditorDialogTest$'`) renders a
100-frame stereo sample whose first 50 frames are `+0.5` and last 50 frames are `-0.5` into a 21-pixel image. The
finest cached thumbnail is 20 pixels wide, so rendering takes the original-buffer fallback at ~4.76 frames per column;
column 10 spans frames 47..52 and straddles the sign change. Before the fix the pixels at rows 6 and 14 are
transparent (`#00000000`, only a single point was drawn at row 5); with the fix the column spans both peaks and both
pixels are white. QtTest totals for the target: 18 passed, 1 failed before the fix; 19 passed, 0 failed after
(`./SampleEditorDialogTest`, `.../logs/test-12.log`, exit 0).

## Validation

All commands were run from the worktree root unless a `cwd` is given. Log folder:
`/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/runs/new-p12-213.r1/logs`.

| Proof | Exact command | Exit | Evidence |
|---|---|---:|---|
| RED build (`cwd`: worktree) | `cmake --build build --target SampleEditorDialogTest > .../logs/build-1.log 2>&1; echo EXIT=$?` | 0 | Regression binary built from unfixed sources |
| RED (`cwd`: `build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` | 8 | `FAIL!  : SampleEditorDialogTest::originalBufferFallbackAggregatesEveryInterleavedChannel()  Actual (image.pixelColor(10, 6)): #00000000  Expected: #ffffffff`; Totals: 18 passed, 1 failed |
| Save and reverse the product patch (`cwd`: worktree) | `git diff -- src/gui/SampleThumbnail.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 | Source reverted to the unfixed implementation |
| RED rebuild (`cwd`: worktree) | `cmake --build build --target zene > .../logs/build-6.log 2>&1; echo EXIT=$?` | 0 | Product rebuilt without the fix |
| RED test build (`cwd`: worktree) | `cmake --build build --target SampleEditorDialogTest > .../logs/build-7.log 2>&1; echo EXIT=$?` | 0 | Fresh regression binary |
| RED (inverse-patch proof) (`cwd`: `build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` | 8 | Only the new regression fails: `Actual #00000000`, Totals: 18 passed, 1 failed |
| Reapply the product patch (`cwd`: worktree) | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 | Fix restored |
| GREEN rebuild (`cwd`: worktree) | `cmake --build build --target zene > .../logs/build-8.log 2>&1; echo EXIT=$?` | 0 | Product rebuilt with the fix |
| GREEN test build (`cwd`: worktree) | `cmake --build build --target SampleEditorDialogTest > .../logs/build-9.log 2>&1; echo EXIT=$?` | 0 | Fresh regression binary |
| GREEN (`cwd`: `build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?` | 0 | 1/1 affected CTest target passed |
| Affected-family GREEN (`cwd`: worktree) | `cmake --build build --target SampleEditorDialogTest AudioFileProcessorWaveViewTest SlicerTWaveformTest > .../logs/build-18.log 2>&1; echo EXIT=$?` | 0 | Every target that includes `SampleThumbnail.cpp` rebuilt |
| Affected-family GREEN (`cwd`: `build/tests`) | `ctest -R '^(AudioFileProcessorWaveViewTest\|SampleEditorDialogTest\|SlicerTWaveformTest)$' --output-on-failure > .../logs/test-11.log 2>&1; echo EXIT=$?` | 0 | 3 tests run, 3 passed — the three registered targets that render waveforms through `SampleThumbnail::visualize` (`src/gui/clips/SampleClipView.cpp:443`, `src/gui/editors/AutomationEditor.cpp:1230`, `plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp:362`, `plugins/SlicerT/SlicerTWaveform.cpp:132`) |
| Wider family check (`cwd`: `build/tests`) | `ctest -R '^(AutomationEditorEditingTest\|SlicerTWaveformTest\|AudioFileProcessorWaveViewTest\|SampleEditorDialogTest)$' --output-on-failure > .../logs/test-8.log 2>&1; echo EXIT=$?` | 8 | 3 passed, `AutomationEditorEditingTest` fails in `initTestCase` with `'!m_track.isEmpty()' returned FALSE. (no instrument to drive (LMMS_TEST_PLUGIN_DIR))` — this worktree's `build/plugins` contains no built plugin libraries |
| Same failure without the patch (`cwd`: worktree) | `git apply -R .../logs/fix.patch; echo EXIT=$?` then `cmake --build build --target zene > .../logs/build-13.log 2>&1` (0), `cmake --build build --target AutomationEditorEditingTest > .../logs/build-14.log 2>&1` (0), `ctest -R '^AutomationEditorEditingTest$' --output-on-failure > .../logs/test-9.log 2>&1` | 8 | Identical `initTestCase` failure with the patch reversed, so it does not depend on this change (no `.so` under `build/plugins`) |
| Complexity gate (`cwd`: worktree) | `bash tests/complexity-gate.sh --check > .../logs/complexity-gate-2.log 2>&1; echo EXIT=$?` | 1 | FAILS, pre-existing: the 6 reported regressions are in `tests/src/gui/XyPadPairTest.cpp`, `src/core/DawProjectReadTracks.cpp`, `src/core/ControlCommandsMixerTools.cpp`, `src/core/ControlCommandsMixerStrip.cpp`, `src/core/ProjectRevisions.cpp`, `src/gui/ControlCommandsShortcuts.cpp` — none of them this change (first run: `.../logs/complexity-gate-1.log`, also exit 1) |
| Complexity gate on the unpatched source (`cwd`: worktree) | `git apply -R .../logs/fix.patch` (0), `bash tests/complexity-gate.sh --check > .../logs/complexity-gate-base.log 2>&1; echo EXIT=$?` (1), `git apply .../logs/fix.patch` (0) | 1 | `diff` of the `REGRESSION`/`FAIL:` lines of the two logs is empty: byte-identical with and without the fix |
| File-length gate (`cwd`: worktree) | `bash tests/file-length-gate.sh --check > .../logs/file-length-gate-2.log 2>&1; echo EXIT=$?` | 1 | FAILS, pre-existing: the 14 reported files are `src/core/TakeLane.cpp`, `src/core/SmfInterchangeReader.cpp`, `tests/src/core/*.cpp`, `tests/src/gui/ArrangerTimelineTest.cpp` — neither changed file is listed (`tests/src/gui/SampleEditorDialogTest.cpp` is 487 lines) (first run: `.../logs/file-length-gate-1.log`, also exit 1) |
| File-length gate on the unpatched source (`cwd`: worktree) | `git apply -R .../logs/fix.patch` (0), `bash tests/file-length-gate.sh --check > .../logs/file-length-gate-base.log 2>&1; echo EXIT=$?` (1), `git apply .../logs/fix.patch` (0) | 1 | `diff` of the `REGRESSION`/`FAIL:` lines of the two logs is empty: byte-identical with and without the fix |
| Upstream-regression gate (`cwd`: worktree) | `bash tests/no-upstream-regression-gate.sh > .../logs/no-upstream-regression-gate-1.log 2>&1; echo EXIT=$?` | 0 | Both changed files are declared divergences with the new reasons |

Both ratchet gates were re-run after the final edit and both exit 1 on this branch. Neither changed file is in the
gates' source manifest (`tests/fork-sources.txt` names neither `src/gui/SampleThumbnail.cpp` nor
`tests/src/gui/SampleEditorDialogTest.cpp`, so neither is measured by the fork scope), and each gate's regression list
is identical before and after the change — the failures are inherited from the merged train, not caused by this fix.
No gate limit, baseline or exemption was touched.

Affected test count: the family is 3 registered CTest targets (`SampleEditorDialogTest` 19 QtTest cases,
`AudioFileProcessorWaveViewTest`, `SlicerTWaveformTest`); 3 tests run, 3 passed. Plus one extra run of
`AutomationEditorEditingTest` (6 QtTest cases: 5 passed, 1 failed for a missing plugin build, identical without the
fix).

## Files committed

- `src/gui/SampleThumbnail.cpp`
- `tests/src/gui/SampleEditorDialogTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p12-213.md`