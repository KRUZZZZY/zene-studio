FIXED

# Cluster 4835 - WAV frame counts include chunks after the audio data

## Verdict: REAL, fixed

`render.render` reports `frames` for the WAV it rendered, read back from the file's
RIFF header by the file-local helper `wavFrameCount`
(`src/core/ControlCommandsProject.cpp:186`, the only caller is `renderSession` at
`:496`). The helper computed `audioBytes = fileInfo.size() - info.dataOffset`, i.e.
from the start of the `data` payload to end-of-file. `readWavInfo` had already
parsed the `data` chunk's declared size into `WavInfo::declaredDataSize`
(`:112`, set at `:169-170`), so any chunk written AFTER `data` - a `LIST`/`INFO`
tag, or the RIFF pad byte of an odd-sized data chunk - was counted as audio.

The fix is at the cause (`:191-194`): the audio is the declared data size,
bounded by what the file actually holds.

```cpp
const qint64 available = qMax<qint64>(0, fileInfo.size() - info.dataOffset);
const qint64 audioBytes = info.declaredDataSize >= 0 ? qMin(info.declaredDataSize, available) : available;
```

The bound keeps the old protection for a header that promises more than was
written (a writer still finalising it), which is what the old comment was about;
it no longer lets the file size win over a complete data chunk header.

The reference implementation for the same job, `BounceInPlace::wavFrameCount`
(`src/core/BounceInPlace.cpp:581`), goes through libsndfile and already respects
the data chunk: measured this session, a 100-frame WAV reported 100 frames both
before and after appending a `LIST` chunk. Its callers (`render.realtime`,
`src/core/ControlCommandsRenderRealtime.cpp:309`; mixer freeze,
`src/core/MixerBusFreeze.cpp:140`) are unchanged. The other hand-rolled RIFF walk,
`AudioFileWave::headerHoldsEveryFrame` (`src/core/audio/AudioFileWave.cpp:342`),
compares against the data chunk's own size, so it does not share this defect.

The earlier note on this cluster said the defect could only be reached by
exporting the helper or adding a renderer stub. No product seam was needed: the
test binary answers the render child's command line itself, the existing
`ControlBounceRenderTest` pattern, so `render.render` runs for real and the WAV it
reads back is written byte by byte by the test.

## Test matrix

`tests/src/core/ControlRenderFrameCountTest.cpp` (ctest `ControlRenderFrameCountTest`)

| Path | Check |
|---|---|
| normal | `fmt`, `data`, file ends with the audio: reply `frames` = 1000 (the data chunk's frames) |
| normal + trailing metadata (THE REGRESSION) | `fmt`, `data` (1000 frames), `LIST` after it: reply `frames` = 1000, not 1006 |
| exhaustion / stale header | data header declares 4000 bytes, file holds 2000: reply `frames` = 500, bounded by the file |
| failure | no `data` chunk (`fmt` only): reply `frames` = -1, the existing contract |

The render child is the test binary's own `main()` (`fakeRender`), selected by
`ZENE_FAKE_RENDER_WAV`; the session serialisation, staging, publishing and the
reply are the product's code. No wall-clock timing, sleeps or races: the WAV bytes
are injected, not waited for.

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/4835.r1/logs/`. Builds run
from the worktree root, ctest from `build/tests`.

RED before the product fix (test built, bug present):

```
cmake --build build --target ControlRenderFrameCountTest -j4 > logs/build-4-red.log   EXIT=0
ctest -R ControlRenderFrameCountTest --output-on-failure > logs/test-1-red.log        EXIT=8
```

`test-1-red.log`: `FAIL! : ...aTrailingMetadataChunkIsNotCountedAsAudio() Compared values
are not the same  Actual: 1006  Expected: 1000`; the other three cases passed.

The 4b proof (product patch reversed, rebuilt, then restored):

```
git diff -- src/core/ControlCommandsProject.cpp > logs/fix.patch                      EXIT=0 (26 lines)
git apply -R logs/fix.patch                                                           EXIT=0
cmake --build build --target ControlRenderFrameCountTest -j4 > logs/build-6-red.log   EXIT=0
ctest -R ControlRenderFrameCountTest --output-on-failure > logs/test-3-red.log        EXIT=8
git apply logs/fix.patch                                                             EXIT=0
cmake --build build --target ControlRenderFrameCountTest -j4 > logs/build-7-green.log EXIT=0
ctest -R ControlRenderFrameCountTest --output-on-failure > logs/test-4-green.log      EXIT=0
```

Family, with the fixed `zene` binary rebuilt (`build-9-zene-green.log` EXIT=0):

```
ctest -R 'ControlRenderJobTest|ControlRenderOutputPathTest|ControlRenderFrameCountTest|ControlRenderPresets|ControlRenderSections|ControlRenderOutputPublish|ControlRenderFormatCapability' --output-on-failure > logs/test-7-family-fixed-binary.log   EXIT=0 (7/7 passed)
```

Gates (`feature_check.py`, unpiped):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log   EXIT=0
  PASS  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace / no-tautology / doc-figures
  PASS  complexity  no new item in your files
  PASS  file-length no new item in your files
  RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  Reverted: `test-3-red.log` EXIT=8 (1006 vs 1000). Restored: `test-4-green.log`
  EXIT=0. Before the fix at all: `test-1-red.log` EXIT=8.
- **The test is deterministic.** No wall-clock timing, sleeps or races. The seam is
  the stand-in render child: the test's own `main()` writes a fixed byte WAV
  (selected by `ZENE_FAKE_RENDER_WAV`), and the command is synchronous. The values
  are injected, never measured from time.
- **The fix is at the cause and complete.** The only caller of the local
  `wavFrameCount` is `renderSession` (`:496`). `readWavInfo` is used only by it.
  `BounceInPlace::wavFrameCount` (libsndfile) already respects the data chunk and
  is untouched; `AudioFileWave::headerHoldsEveryFrame` uses the data chunk size and
  is untouched. `WavInfo::declaredDataSize` is now actually consumed.
- **No collateral damage.** No project/save format changed. The `min` keeps the
  file as an upper bound, so a truncated or still-finalising file still reports its
  real frames rather than a header's promise; a complete data chunk is no longer
  over-counted by trailing bytes. The other render tests pass (7/7 above).
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED.
- **Sibling commands in the changed file.** `render.render` is fixed.
  `render.realtime` counts frames through `BounceInPlace::wavFrameCount`
  (libsndfile), not this helper - not affected. `render.sections`, `render.stems`,
  `render.convert`, `render.queue_*` and the `project.*` commands in the same file
  do not read WAV frame counts - not affected.

## Other findings

- `ControlRenderSurround` fails on this host (seen in `test-5-family.log`, EXIT=8,
  and already recorded in `docs/qwen-fixes-2026-10/cluster-5735-port.md`): the CLI's
  refusals for `--channels 9.1` and `exportstems --channels surround` do not carry
  the expected text. It does not touch this fix; its `render.render` surround
  renders report frames normally.
