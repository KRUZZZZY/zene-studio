FIXED

# cluster new-p15-237 — Saved video dimensions can overflow thumbnail sizing

## Finding and verdict
`src/gui/VideoLane.cpp:59` (the finding's line; the body sits at `:61` before this change) computed a tile's
width as `height * clip.width / clip.height` in **signed `int`**. `clip.width` and `clip.height` are loaded from
the project file with no bounds check: `src/core/VideoReference.cpp:193-194` reads them with
`element.attribute("width").toInt()` / `("height").toInt()` (`readAttachmentAttributes`), so any value an `int`
can hold reaches the multiplication. REAL, and it reproduces on this build: for a project that saved
`width="920350135" height="1"`, `28 * 920350135` wraps to `4` (the lane's strip is 28 px high), `std::max(8, 4)`
gives an 8 px tile, and the strip is drawn as a row of 8 px slivers. Evidence from this session: the RED run and
the reverse-patched screenshot below (`video-lane-extreme-before.png`).

Not already fixed: the code at `src/gui/VideoLane.cpp:61` before this change was the `int` product, unchanged
since the fork added the lane. Not a false positive: signed overflow is undefined behaviour, and the visible
effect is a wrong strip, as the screenshots show.

## The fix (product change, one file)
`src/gui/VideoLane.cpp:58-69`:

```cpp
//! No tile is wider than this, whatever the project's saved dimensions claim: the lane is a few hundred pixels
//! wide, and a saved width that is far too large must not put the tile arithmetic out of range.
constexpr qint64 MaxTileWidth = 4096;

//! A tile's width: the lane's height at the clip's aspect (16:9 while it is unknown), clamped to 8..MaxTileWidth.
int tileWidth(int height, const VideoAttachment& clip)
{
	// Widened: the dimensions are read from the project file, so their product can be far outside int.
	const qint64 width = clip.width > 0 && clip.height > 0
		? static_cast<qint64>(height) * clip.width / clip.height : static_cast<qint64>(height) * 16 / 9;
	return static_cast<int>(std::clamp<qint64>(width, 8, MaxTileWidth));
}
```

Widened arithmetic plus the clamp the finding asks for. `MaxTileWidth` (4096) is far above any real aspect at a
28-30 px strip (a 3:1 clip is 84 px, 16:9 is 49 px), so no legitimate project changes; the floor `8` is kept.
Only the display geometry changes: the model keeps the saved metadata exactly as written, so old projects load
and re-save as before (no format, save or load change in this commit).

## The regression test
`tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp`, new slot
`theStripOfExtremeSavedDimensionsIsNotCutIntoSlivers()` plus three helpers (`savedAspect()`, `tileGaps()` in the
file's anonymous namespace, `gapsForSavedAspect()` in its private section). It attaches a clip whose saved
dimensions are the extreme ones (path `/nowhere/aspect.mkv`, so every tile is the plain block), repaints the real
`VideoLane` with `QWidget::grab()` and counts the 1 px ground lines the tiles leave inside the span the lane
reports through `drawnSpan()`:

- 160 x 90: the first ground line is `span.first + 28*160/90 - 1` — the ordinary aspect's 49 px tile, unchanged.
- 920350135 x 1, 460175067 x 1, 153391689 x 1 (each one wraps the `int` product to 4, -12 and -4): **no** ground
  line inside the strip, because widened and clamped one tile covers it.
- 3 x 1 (a real 3:1 aspect): the first ground line is `span.first + 28*3 - 1`, i.e. the 84 px tile — the clamp
  does not touch a legitimate aspect.

RED before the fix (log `test-02-red.log`, `TEST_EXIT=8`):

```
FAIL!  : ArrangerOverlaysVideoLaneTest::theStripOfExtremeSavedDimensionsIsNotCutIntoSlivers() 'gaps.isEmpty()'
         returned FALSE. (saved 920350135 x 1: 23 ground lines inside the strip, the first at x=425)
   Loc: [../../tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp(440)]
```

## Commands and EXIT codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-237.r1/logs`)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4` (baseline, no change yet) | `0` | `build-01-baseline.log` |
| 2 | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure` (baseline) | `0` | `test-01-baseline.log` — "100% tests passed out of 1" |
| 3 | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4` (test added, product unchanged) | `0` | `build-02-red.log` |
| 4 | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure` (RED) | `8` | `test-02-red.log` — the FAIL above |
| 5 | `cmake --build build --target zene ArrangerOverlaysVideoLaneTest -j4` (first fix attempt) | `2` | `build-04-green.log` — `error: no matching function for call to 'clamp(const qint64&, int, const qint64&)'`; fixed with `std::clamp<qint64>` |
| 6 | `cmake --build build --target zene ArrangerOverlaysVideoLaneTest -j4` (fix) | `0` | `build-05-green.log` |
| 7 | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure` (GREEN) | `0` | `test-05-green.log` — "100% tests passed out of 1" |
| 8 | `./ArrangerOverlaysVideoLaneTest theStripOfExtremeSavedDimensionsIsNotCutIntoSlivers` | `0` | `test-06-green-direct.log` — "PASS : …theStripOfExtremeSavedDimensionsIsNotCutIntoSlivers()" |
| 9 | `cmake --build build --target ArrangerOverlaysVideoLaneTest VideoClipsGuiTest VideoClipsTest VideoTrackTest VideoFfmpegTest VideoTestClipTest -j4` | `0` | `build-07-family.log` |
| 10 | `cd build/tests && ctest -R '^(ArrangerOverlaysVideoLaneTest\|VideoClipsGuiTest\|VideoClipsTest\|VideoTrackTest\|VideoFfmpegTest\|VideoTestClipTest)$' --output-on-failure` | `0` | `test-07-family.log` — "100% tests passed out of 6" |
| 11 | `git diff -- src/gui/VideoLane.cpp > logs/fix.patch` | `0` | 25-line patch |
| 12 | `git apply -R logs/fix.patch` (step 4b: product patch reversed) | `0` | |
| 13 | `cmake --build build --target zene ArrangerOverlaysVideoLaneTest -j4` | `0` | `build-08-red-reverted.log` |
| 14 | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure` (RED again) | `8` | `test-08-red-reverted.log` — same FAIL: "saved 920350135 x 1: 23 ground lines inside the strip, the first at x=425" |
| 15 | `git apply logs/fix.patch` (restored) | `0` | |
| 16 | `cmake --build build --target zene ArrangerOverlaysVideoLaneTest -j4` | `0` | `build-09-green-restored.log` |
| 17 | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure` (GREEN again) | `0` | `test-09-green-restored.log` — "100% tests passed out of 1" |
| 18 | `./ArrangerOverlaysVideoLaneTest theStripOfExtremeSavedDimensionsIsNotCutIntoSlivers` | `0` | `test-10-green-direct.log` |
| 19 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `0` | `gates-01.log` — all 8 rows PASS ("complexity", "file-length": "no new item in your files") |

## GUI harness and screenshots
The change is under `src/gui`, so the video lane itself was driven through the real binary. The driver
(`logs/gui/shot.py`) uses the repo's shared socket harness `tests/control_socket_harness.py`, starts `build/zene`
with `--control-socket`, and goes through the load the finding's "when" describes: `project.open` of a project
saved with `<video path="/nowhere/aspect.mkv" offset="384" fps="25" duration="8" width="920350135" height="1"/>`
(inside `<song>`, the shape `Song::saveProjectSections` writes; the base project came from the app's own
`project.save` — `gui-shot-01-save.log`), then `video.get_state` (which confirms the loaded `width=920350135
height=1`), then `window.set_view arrange` and `window.screenshot`.

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 20 | `QT_QPA_PLATFORM=offscreen python3 logs/gui/save-base.py build/zene` | `0` | `gui-shot-01-save.log` |
| 21 | `python3 logs/gui/craft.py logs/gui/base.mmp logs/gui/extreme.mmp 920350135 1 384` | `0` | |
| 22 | `QT_QPA_PLATFORM=offscreen python3 logs/gui/shot.py build/zene logs/gui/extreme.mmp logs/gui/video-lane-extreme-after.png` (fixed binary) | `0` | `gui-shot-03-after.log` — "PASS: project with saved dimensions 920350135 x 1 is drawn by the video lane" |
| 23 | same, with the reverse-patched binary from #13 | `0` | `gui-shot-04-before.log` → `logs/gui/video-lane-extreme-before.png` |
| 24 | same, final binary | `0` | `gui-shot-05-after-final.log` → `logs/gui/video-lane-extreme-after.png` |

- `logs/gui/video-lane-extreme-after.png` sha256 `e84dba47e2e321c0e56eeef7abcee15d10d651aa398544b1e045326bc4cb7551`
  — the video lane's strip at y=261 is **one** colour run, x=837..1317 in `rgb(41,45,51)` (the plain tile),
  between the lane's own ground `rgb(23,25,29)`: the whole clip span is one clamped tile.
- `logs/gui/video-lane-extreme-before.png` sha256 `f6a4c1e960cae3d900496c17a6e62602de2dadf47b6a68c2c6cb7887210f087f`
  — the same project and the same `window.screenshot` call on the reverse-patched binary: the same row is **156**
  colour runs, the strip cut into `837..842`, `844..850`, `852..858`, `860..866`, … `1308..1314` — 7 px cells with
  a 1 px ground line between them, i.e. an 8 px tile, the sliver the finding describes. Both images are 1600x1000
  from the same project file (`logs/gui/extreme.mmp`, sha256
  `04f4ae04cb759c47fe544022c973564b1d3d8485ea78e972f440a87ad807d5b7`), so the difference is the fix; the row
  measures are decoded from the two PNGs with `zlib` (no manual reading).
- The fixed image is byte-identical across two runs (#22 and #24), so the rendering the screenshot shows is
  repeatable.

## Scope check
`git diff --stat 34b5e30a2 .. HEAD` after this commit lists only
`docs/qwen-fixes-2026-10/cluster-new-p15-237.md`, `src/gui/VideoLane.cpp` and
`tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp`. No command, no `ControlCommands*` file, no
`tools/mcp-zene-control/zene_control/commands_snapshot.json` change; `src/gui/VideoLane.cpp` is already a
registered fork source (`tests/fork-sources.txt`), so no registration list changed and the gate agrees
(`fork-sources PASS`).

## Self-check
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Fresh step 4b
  above: `git diff -- src/gui/VideoLane.cpp > logs/fix.patch` EXIT `0`, `git apply -R logs/fix.patch` EXIT `0`,
  rebuild EXIT `0` (`build-08-red-reverted.log`), `ctest -R '^ArrangerOverlaysVideoLaneTest$'` **TEST_EXIT 8**
  with `FAIL! … (saved 920350135 x 1: 23 ground lines inside the strip, the first at x=425)`
  (`test-08-red-reverted.log`); `git apply logs/fix.patch` EXIT `0`, rebuild EXIT `0`
  (`build-09-green-restored.log`), the same `ctest` **TEST_EXIT 0** ("100% tests passed out of 1",
  `test-09-green-restored.log`) and the direct run of the slot EXIT `0` (`test-10-green-direct.log`). The
  manifest in `logs/proof.json` records `red_exit 8`, `green_exit 0`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It injects the saved dimensions
  (`savedAspect(width, height)` → `VideoReference::instance().set()`), fixes the play position at tick 0, pumps
  queued events (`QCoreApplication::processEvents`, no timers waited on, no `QTest::qWait`), and reads colour
  equality on a synchronously painted `QWidget::grab()`. The clip's path does not exist, so no decoder result is
  involved and no thumbnail ever arrives: every cell is the palette's `control` colour and each gap the
  `panel` colour. No wall-clock value, sleep or random ordering takes part.
- **The fix is at the cause and complete: every caller and sibling was checked.** `tileWidth()` has exactly one
  caller, `VideoLane::paintClippedStrip` (`src/gui/VideoLane.cpp:185`), which is reached from `paintEvent` only;
  both branches of the function (the saved aspect and the 16:9 fallback) were widened together, and the floor
  (`8`) and the clamp are applied on that one return. The only other uses of these fields in the tree are the
  save/load attributes (`src/core/VideoReference.cpp:169-170, 193-194`) and the `video.get_state` reply
  (`src/core/ControlCommandsVideo.cpp:93-94`); neither does arithmetic on them, so no sibling computes the same
  product. `grep clip.width` / `clip.height` / `video.width` / `video.height` over the worktree finds no other
  arithmetic site.
- **No collateral damage.** The project format, `VideoReference::save`/`load` and the validator are untouched:
  the saved metadata is restored exactly as before (the GUI run's `project.open` reports
  `loaded_with_errors=false`, `error_count=0`, `unclaimed=[]` for the crafted project, and the app's own save
  round-trips — `gui-shot-01-save.log`, `gui-shot-03-after.log`). The ordinary aspect keeps its exact geometry
  (the test pins 160 x 90 → 49 px tile and 3:1 → 84 px tile, both unchanged), and the clamp can only be reached
  by a computed width above 4096 px, i.e. an aspect above ~136:1 at this lane's height — no real video, and no
  other caller reads `tileWidth()`.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED, and the code that was wrong is
  `src/gui/VideoLane.cpp:61` before this commit (shown in the RED evidence above).
- **Not on the audio thread, no undo, no command.** The change is inside a `QPainter` paint path
  (`paintClippedStrip`, called from `paintEvent`): no allocation, lock, wait, I/O or signal is added (the
  arithmetic is integer only). Nothing in the undo stack or the control command surface is touched, so undo stays
  one honest step and `ControlCommandsSnapshot` does not move.

## Completion check
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-237` run at commit
`2c22c1f7a4` (the commit that carries the product code, the test and the first revision of this report — this
revision only edits prose), log `logs/submit-02.log`, **SUBMIT_EXIT 0**:

```
PRE-SUBMIT CHECK for new-p15-237
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p15-237.md
  PASS  tests added or changed - tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

`git status --short` printed nothing after that commit. The five ASK items are answered in the Self-check
section above, each with a command and its exit code.

## Other findings
- `VideoReference::readAttachmentAttributes` (`src/core/VideoReference.cpp:193-194`) accepts any `int` for
  `width`/`height` from the project file. Left as is on purpose: it is the model's tolerated metadata, old
  projects must load exactly as they are, and the only consumer that turns it into geometry is the tile width
  fixed here. No other component does arithmetic on those fields.
- `docs/qwen-fixes-2026-10/cluster-new-p16-231.md` records the same false-negative shape (a log line that says
  the build failed while the test then ran a stale binary); here `build-04-green.log` EXIT `2` was caught before
  reading the test result.
