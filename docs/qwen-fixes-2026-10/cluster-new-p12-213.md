# Cluster new-p12-213 — FIXED

## Verdict

FIXED, in two rounds.

1. **Round 1 (commit `87605e434`).** The original-buffer fallback of `SampleThumbnail::visualize()` indexed the
   channel-interleaved float array with frame indices, so a stereo sample only contributed its first half (left
   channel) to the drawn waveform. Fixed by walking `SampleFrame`s.
2. **Round 2 (Luna's REWORK, this commit).** The new helper `peakOfFrameRange()` initialised `maxPeak` from the first
   frame's *smaller* channel value. When the first frame's channels differ, its larger value was dropped from the
   column's maximum, so a column opening with `(left 0.8, right 0.2)` followed by `-0.5` frames drew its top at `0.2`.
   Fixed: `maxPeak` now starts from the first frame's larger channel.

## Evidence

- `src/gui/SampleThumbnail.cpp:42-57` — `peakOfFrameRange()`: walks the frames in `[beginIndex, endIndex)` and takes
  the minimum and maximum over both channels.
- `src/gui/SampleThumbnail.cpp:47` — the round-2 fix: `auto maxPeak = std::max(frames[beginIndex].left(), frames[beginIndex].right());`.
  Before it was `auto maxPeak = minPeak;` (the first frame's `min(left, right)`).
- `src/gui/SampleThumbnail.cpp:176-181` — the call site on the original-buffer branch.
- `src/gui/SampleThumbnail.cpp:35` — `AggregationPerZoomStep = 10`. The finest cached thumbnail of a 100-frame stereo
  sample is `2 * 100 / 10 = 20` columns wide, so any view wider than 20 px takes the original-buffer fallback
  (`src/gui/SampleThumbnail.cpp:143`).
- At 25 px the fallback scale is `100 / 25 = 4.0` exactly (`:155-156`), so column `c` covers frames `[4c, 4c+4)`. Column 10
  is frames 40..43; its neighbours are frames 36..39 and 44..47.
- `src/gui/SampleThumbnail.cpp:171` — `endIndex` is clamped to `finerThumbnailWidth - 1`. See "Not changed" below.

## Regressions

**Round 2 — `tests/src/gui/SampleEditorDialogTest.cpp:259`
`originalBufferFallbackKeepsFirstFrameLargerChannelPeak()`.** A 100-frame sample with frame 40 = `(0.8, 0.2)`, frames 41–43
= `(-0.5, -0.5)`, and everything else silent, is drawn into a 25×40 image. Column 10 must show the positive peak at row 3
(`+0.8`) and the negative trough at row 29 (`-0.5`). Both pixels are asserted white.

- Before the fix (product reverted): `SampleEditorDialogTest.cpp:277` fails with `Actual (image.pixelColor(10, 3)): #00000000`.
- After the fix: passes.

Draft note. The first draft used 21 px and frames 47–52. It failed at `(10,3)` with `#7fffffff`, not `#00000000`: column 9's
3-px line covers frame 47 and half-covered that pixel, so the probe did not isolate column 10. The 25-px geometry above
keeps both neighbours silent in the probed rows. The draft is not in the commit.

**Round 1 — `SampleEditorDialogTest.cpp:239`
`originalBufferFallbackAggregatesEveryInterleavedChannel()`** (21 px; frames 0–49 = `+0.5`, 50–99 = `-0.5`). It is unchanged
in this round.

## Validation

Log folder (`LOGS`): `/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/runs/new-p12-213.r2/logs`. Every command ran from the
worktree root unless marked `build/tests`. `build` is the configured tree; nothing was configured.

**Build environment note.** Builds in this session need `CCACHE_TEMPDIR=/tmp/ccache-tmp-new-p12-213`. ccache's default
temp directory (`/run/user/1000/ccache-tmp`) is not writable from this sandbox, and `build-1` and `build-2` failed with
`ccache: error: failed to create temporary file ... Permission denied` (EXIT 2) before any code was compiled. `CCACHE_TMPDIR`
is not the variable ccache reads (`build-2`), so `CCACHE_TEMPDIR` is the one that worked. No product or build-config change
was made for this.

| Step | Command | EXIT | Evidence |
|---|---|---:|---|
| Build attempt (draft test) | `cmake --build build --target zene SampleEditorDialogTest -j2 > LOGS/build-1.log 2>&1; echo EXIT=$?` | 2 | ccache temp-file permission error; no compile |
| Build attempt with `CCACHE_TMPDIR` | same, `> LOGS/build-2.log` | 2 | Same error; `CCACHE_TMPDIR` is not honoured |
| Build (draft test, `CCACHE_TEMPDIR` set) | same, `> LOGS/build-3.log` | 0 | Draft superseded; not a result |
| RED build (final test, unfixed `zene`) | same, `> LOGS/build-4.log` | 0 | `SampleEditorDialogTest.cpp.o` rebuilt from the final test |
| **RED** (`build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > LOGS/test-2.log 2>&1; echo EXIT=$?` | **8** | `FAIL! : SampleEditorDialogTest::originalBufferFallbackKeepsFirstFrameLargerChannelPeak()`, `Actual (image.pixelColor(10, 3)): #00000000`, `Loc: [SampleEditorDialogTest.cpp(277)]`; Totals 19 passed, 1 failed |
| Save product fix as patch | `git diff -- src/gui/SampleThumbnail.cpp > LOGS/fix.patch; echo EXIT=$?` | 0 | `fix.patch` = the one-line change at `:47` |
| Reverse the fix | `git apply -R LOGS/fix.patch; echo EXIT=$?` | 0 | `:47` is back to `auto maxPeak = minPeak;` |
| Reversed-fix build | `cmake --build build --target zene SampleEditorDialogTest -j2 > LOGS/build-5.log 2>&1; echo EXIT=$?` | 0 | |
| **Reversed-fix test** (`build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > LOGS/test-3.log 2>&1; echo EXIT=$?` | **8** | Same failure at `SampleEditorDialogTest.cpp(277)`: `#00000000`; Totals 19 passed, 1 failed |
| Reapply the fix | `git apply LOGS/fix.patch; echo EXIT=$?` | 0 | `:47` is `std::max(...)` again |
| Fixed build | `cmake --build build --target zene SampleEditorDialogTest -j2 > LOGS/build-6.log 2>&1; echo EXIT=$?` | 0 | |
| **GREEN** (`build/tests`) | `ctest -R '^SampleEditorDialogTest$' --output-on-failure > LOGS/test-4.log 2>&1; echo EXIT=$?` | **0** | `100% tests passed, 0 tests failed out of 1` |
| Family build | `cmake --build build --target zene AudioFileProcessorWaveViewTest SampleEditorDialogTest SlicerTWaveformTest -j2 > LOGS/build-7.log 2>&1; echo EXIT=$?` | 0 | Every registered target that renders through `SampleThumbnail` rebuilt |
| Family GREEN (`build/tests`) | `ctest -R '^(AudioFileProcessorWaveViewTest\|SampleEditorDialogTest\|SlicerTWaveformTest)$' -V > LOGS/test-5.log 2>&1; echo EXIT=$?` | 0 | `AudioFileProcessorWaveViewTest` 3 passed; `SampleEditorDialogTest` 20 passed; `SlicerTWaveformTest` 7 passed; 0 failed |
| Complexity gate (fixed tree) | `bash tests/complexity-gate.sh --check > LOGS/gate-complexity-1.log 2>&1; echo EXIT=$?` | 1 | Fails on other files; see below |
| File-length gate (fixed tree) | `bash tests/file-length-gate.sh --check > LOGS/gate-filelength-1.log 2>&1; echo EXIT=$?` | 1 | Fails on other files; see below |
| Complexity gate (fix reversed) | `git apply -R LOGS/fix.patch` (0); `bash tests/complexity-gate.sh --check > LOGS/gate-complexity-base.log 2>&1; echo EXIT=$?` | 1 | Failure messages identical to the fixed run (see below) |
| File-length gate (fix reversed) | `bash tests/file-length-gate.sh --check > LOGS/gate-filelength-base.log 2>&1; echo EXIT=$?` | 1 | Failure messages identical to the fixed run |
| Reapply the fix | `git apply LOGS/fix.patch; echo EXIT=$?` | 0 | Tree matches the fixed state |
| Failure-message comparison | `rg -h "REGRESSION\|FAIL:" <fixed logs> > LOGS/gate-msgs-with.txt`; same for the base logs; `diff` | 0 | 121 lines each, byte-identical |
| Upstream-regression gate | `bash tests/no-upstream-regression-gate.sh > LOGS/no-upstream-regression-gate-1.log 2>&1; echo EXIT=$?` | 0 | `PASS: every change to upstream-inherited code ... is declared`; covers the `upstream-modifications.txt` edit |

**Gates.** Both ratchet gates exit 1 on this branch, with and without the fix. Neither failure names
`src/gui/SampleThumbnail.cpp` or `tests/src/gui/SampleEditorDialogTest.cpp`. Neither file is in `tests/fork-sources.txt`
(both are only in `tests/all-sources.txt`), so the gates do not measure them.

- Complexity: six reported regressions, all in other files: `tests/src/gui/XyPadPairTest.cpp` (`dotCentreAlong`, CCN 16),
  `src/core/DawProjectReadTracks.cpp` (`parseNotes`, 13), `src/core/ControlCommandsMixerTools.cpp` (`adjust`, 12),
  `src/core/ControlCommandsMixerStrip.cpp` (`setStrip`, 11), `src/core/ProjectRevisions.cpp` (`rotateProjectRevision`),
  `src/gui/ControlCommandsShortcuts.cpp` (`importedOverrides`). The helper `peakOfFrameRange` is not in the output.
- File length: 14 reported files over 500 code lines, all in other files (`src/core/TakeLane.cpp`,
  `src/core/SmfInterchangeReader.cpp`, `tests/src/core/*.cpp`, `tests/src/gui/ArrangerTimelineTest.cpp`).
  `SampleEditorDialogTest.cpp` has 509 physical lines and is not named.

No gate limit, baseline or exemption was touched.

**Affected test count.** The family is three registered CTest entries: `AudioFileProcessorWaveViewTest`,
`SampleEditorDialogTest`, `SlicerTWaveformTest`. Three ran; three passed. Their QtTest cases: 3 + 20 + 7 = 30 passed, 0 failed.
Round 1's wider check of `AutomationEditorEditingTest` was not repeated in this round.

## Not changed

- `src/gui/SampleThumbnail.cpp:171` clamps `endIndex` to `finerThumbnailWidth - 1`, which makes the last frame of the
  sample unreachable in the fallback (for the last column the exclusive end is `size - 1`). Observed by reading the
  arithmetic; not tested; not part of this finding. The cached-thumbnail branch uses the same clamp.
- Round 1's probes at `SampleEditorDialogTest.cpp:255-256` may share pixels with neighbouring columns, as the draft above
  did. Not re-checked in this round.

## Files committed

- `src/gui/SampleThumbnail.cpp`
- `tests/src/gui/SampleEditorDialogTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p12-213.md`
