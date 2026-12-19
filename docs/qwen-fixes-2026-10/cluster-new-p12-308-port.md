FIXED

# cluster new-p12-308-port — Port: Zoom-tool drags snap to the arranger grid

## Verdict: REAL (fixed, ported onto this branch)

This branch (`bugs/qwen-new-p12-308-port-port`, base `7c6da9819`) did not contain the
`new-p12-308` fix (`b025d33fcb` on another lane; `git merge-base --is-ancestor b025d33fcb HEAD`
returned non-zero, and `tickAtUnsnapped` had 0 matches on this branch). It is ported here,
adapted to this branch's `tickAt`, which also carries the `new-p16-288` clamp to the tick
domain.

## Evidence of the bug

- Contract: `include/ArrangerOverlays.h:49-55` — RANGE is "`range.set`, snapped", while ZOOM
  (ED-008) is "the dragged span fills the width - arrangement.zoom". A zoom is view state, so
  the project grid must not quantise it.
- Cause (before the fix): `ArrangerRangeOverlay::finishGesture`, `Tool::Zoom` branch, sent
  both ends through `tickAt()`, which rounds to the snap grid
  (`std::round(ticks / snap) * snap`, snap from `SongEditor::getSnapSize()`). A drag inside
  one snap interval collapsed to `start == end`; `zoom()` then widened it to one tick
  (`src/gui/ControlCommandsArrangerView.cpp:186-188`, `fitSpan` at `:107-113`), filling the
  width and starting on the grid line instead of where the pointer pressed.
- Reproduced (RED, `test-1-red.log`): with snap at 8 bars, a drag from 5 to 11 bars left the
  view starting at 1536 ticks (8 bars) instead of 960 (5 bars).

## Fix

- `src/gui/ArrangerOverlays.cpp:108-112` — `ticksUnder(x)` holds the pointer→tick arithmetic
  that was inside `tickAt` (view start + `(x - contentLeft()) * ticksPerBar / pixelsPerBar`).
- `src/gui/ArrangerOverlays.cpp:114-122` — `tickAt` unchanged in behaviour: rounds
  `ticksUnder(x)` to the snap grid, clamped to `[0, tick_t::max]` (the `new-p16-288` clamp).
- `src/gui/ArrangerOverlays.cpp:124-128` — new `tickAtUnsnapped(x)`: `ticksUnder(x)` with the
  same tick-domain clamp, no grid rounding.
- `src/gui/ArrangerOverlays.cpp:237-245` — the `Tool::Zoom` branch now sends
  `tickAtUnsnapped()` for both ends. RANGE (`dispatchRange`, `:267-268`), SMART and AUDITION
  keep `tickAt()` exactly as before.
- `include/ArrangerOverlays.h:73-75` (public `tickAtUnsnapped`, for tests) and `:88-89`
  (private `ticksUnder`) declare it in the same commit.

No control command was added or changed, so `ControlCommandsSnapshot` does not move. Nothing
on the audio thread is involved (two arithmetic helpers in `src/gui/`); `arrangement.zoom` is
interface state, so undo is unchanged. No save/load field changed, so old projects load as
before.

## Test matrix

| Path | What it exercises | Evidence |
|---|---|---|
| normal | snap 8 bars, zoom drag 5→11 bars: view starts at the press tick (960) and shows the dragged six bars (1142 ticks) | `test-2-green.log`, `test-6-final.log`, `gui-capture.log` (PROBE line) |
| collapse (the bug) | both ends snap onto one grid line (asserted in the test before the drag) | `test-1-red.log`, `test-4-red-after-revert.log` (FAIL, exit 8) |
| sibling gesture | RANGE tool over the same grid still snaps to [8, 16) bars | `theZoomToolKeepsTheSpanSnappingWouldCollapse` (`tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp:352-358`), PASS in `test-6-final.log` |
| jitter / tap | ≤4 px press-release still invokes nothing | existing `theZoomToolFillsTheWidthWithTheDraggedSpanAndIgnoresAJitter` (PASS) |
| reconfiguration | snap read per gesture via `getSnapSize()`; `init()` resets the snap model to the fresh-config default "1/4 Bar" (`ArrangerOverlaysVideoLaneTest.cpp:138-140`) so tests cannot leak snap state | `test-6-final.log` (all 14 cases green) |
| exhaustion / tick domain | no allocation, loop or recursion; both mappings clamp to `[0, tick_t::max]` before the float→int conversion | `src/gui/ArrangerOverlays.cpp:121,127`; `aRangeDraggedPastTheLastTickStopsAtIt` still PASS |
| audio thread | nothing in `src/gui/` runs per period; no render path touched | `git diff --stat` (3 files: header, overlay cpp, test) |
| platforms | Qt 5.15/6-compatible only (`std::round`, `std::clamp`); declaration and definition in one commit; every includer rebuilt (zene + 8 arranger tests) | `build-2-zene.log`, `build-4-family.log`, `test-3-family.log` |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-308-port.r2/logs`. Every
command below was run without a pipe; the exit code is the command's own.

| Step | Command (run in the worktree unless noted) | Exit |
|---|---|---|
| RED build | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 — `Actual: 1536`, `Expected (5 * Bar): 960` |
| GREEN build (zene) | `cmake --build build --target zene -j4 > logs/build-2-zene.log 2>&1` | 0 |
| GREEN build (test) | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-3-test.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| family build | `cmake --build build -j4 --target ArrangerTimelineTest ArrangerZoomBoundTest ArrangerTakePunchTest ArrangerFileDropTest ArrangerKeysNavigatorTest ArrangerClipboardKeysTest ClipWaveformEditTest > logs/build-4-family.log 2>&1` | 0 |
| family run | `cd build/tests && ctest -R '^(ArrangerKeysNavigatorTest\|ArrangerOverlaysVideoLaneTest\|ArrangerTimelineTest\|ClipWaveformEditTest\|ArrangerZoomBoundTest\|ArrangerFileDropTest\|ArrangerClipboardKeysTest\|ArrangerTakePunchTest)$' --output-on-failure > logs/test-3-family.log 2>&1` | 0 (8/8 passed) |
| 4b diff | `git diff -- src/gui/ArrangerOverlays.cpp include/ArrangerOverlays.h > logs/fix.patch` (3658 bytes) | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild (zene) | `cmake --build build --target zene -j4 > logs/build-5-revert-zene.log 2>&1` | 0 |
| 4b rebuild (test) | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-6-revert-test.log 2>&1` | 0 |
| 4b RED | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > logs/test-4-red-after-revert.log 2>&1` | 8 — `Actual: 1536`, `Expected (5 * Bar): 960` |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b rebuild (zene) | `cmake --build build --target zene -j4 > logs/build-7-reapply-zene.log 2>&1` | 0 |
| 4b rebuild (test) | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-8-reapply-test.log 2>&1` | 0 |
| 4b GREEN | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > logs/test-5-green-after-reapply.log 2>&1` | 0 |
| GUI capture build | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-9-probe.log 2>&1` | 0 |
| GUI capture | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangerOverlaysVideoLaneTest probeZoomScreenshot > logs/gui-capture.log 2>&1` | 0 |
| final build (probe removed) | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > logs/build-10-final.log 2>&1` | 0 |
| final run | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > logs/test-6-final.log 2>&1` | 0 (14 passed, 0 failed, 0 skipped) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8/8 gates PASS) |

## GUI evidence (src/gui change)

The changed entry point is `ArrangerRangeOverlay`'s zoom gesture, driven as a widget: a
temporary `probeZoomScreenshot()` in the same GUI test harness set snapping to 8 bars,
pressed at 5 bars and released at 11 bars on the overlay (`QTest::mousePress` /
`QTest::mouseRelease`), and captured the shell through the registry command
`window.screenshot` (the command the control socket serves) before and after the drag. The
probe was removed afterwards; the final build and run above are without it.

Probe output (`logs/gui-capture.log`):

```
PROBE the zoom tool dragged from 5 bars to 11 bars: the view starts at 960 ticks and shows 1142 ticks (snap is 8 Bars); screenshots gui-before.png and gui-after.png
```

- `logs/gui-before.png` — sha256 `74dd4e730a482da0945b0f24bbb70e112dbd260379d44ab3f73c12448faba19f`
  (bars 1..19 in view at 40 px per bar).
- `logs/gui-after.png` — sha256 `ec7b7a1b802ce06e1b2bab34246d04218200109982d4df11c2ee9eb82f203c9f`
  (the same window after the drag: the view starts at bar 6 in the ruler's 1-based labels —
  tick 960, i.e. 5 bars from 0 — and shows the six bars dragged, bars 6..11).
- Driver command: `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangerOverlaysVideoLaneTest probeZoomScreenshot` — EXIT=0.

Both images were opened and checked: the before image shows the full width from bar 1; the
after image shows the ruler starting at bar 6 with bars 6..11 filling the width, i.e. the
dragged span, not the 8-bar grid line both ends snap onto.

## Self-check

- **The regression test FAILS without the product change and PASSES with it.**
  `test-1-red.log` / `test-4-red-after-revert.log`: exit 8, `Actual: 1536`,
  `Expected (5 * Bar): 960` at `ArrangerOverlaysVideoLaneTest.cpp:365`.
  `test-5-green-after-reapply.log` / `test-6-final.log`: exit 0. The 4b revert/re-apply
  commands and exit codes are in the table above (`APPLY_REVERSE_EXIT=0`, rebuilds 0,
  `CTEST_RED_EXIT=8`, `APPLY_FORWARD_EXIT=0`, `CTEST_GREEN_EXIT=0`).
- **Deterministic, no timing/sleeps/races.** The test drives the widget with
  `QTest::mousePress`/`mouseRelease` in-thread and reads state synchronously
  (`currentPosition()`, `arrangerzoom::visibleTicks()`); coordinates come from the ruler's
  own `markerX()` (`xAt()`); the tolerance `Bar / 4` covers px→tick rounding, not time.
- **Fix at the cause, complete.** Every caller of the mapping was checked: `mousePressEvent`
  (audition position, `src/gui/ArrangerOverlays.cpp:213`) and `dispatchRange` (range,
  `:267-268`) keep `tickAt`, so edit-gesture snapping is unchanged (asserted in the new
  test); only `Tool::Zoom` uses `tickAtUnsnapped`. Sibling pointer→tick mappings are already
  unsnapped (`arrangerzoom::tickAtGlobal`, `src/gui/ArrangerZoom.cpp:108-113`; the
  navigator's `tickAt`, `src/gui/ArrangerNavigator.cpp:212`). The `arrangement.zoom` command
  is untouched, so its `fit` / `pixels_per_bar` / `step` paths behave as before.
- **No collateral damage.** No serialised field, model or command schema changed; the diff is
  `include/ArrangerOverlays.h`, `src/gui/ArrangerOverlays.cpp` and the test file. No new
  limit or check was added — `tickAtUnsnapped` clamps at the same tick-domain ends as
  `tickAt`. All 8 header-including arranger tests in the family pass (`test-3-family.log`).
- **Not ALREADY-FIXED / FALSE-POSITIVE.** Verdict REAL: this branch had no `tickAtUnsnapped`
  and the RED runs above show the snapped collapse on this branch. (The same fix exists as
  `b025d33fcb` on another lane; it is not an ancestor of this branch, so this is a port, not
  a duplicate claim.)
- **Gates.** `feature_check.py` exit 0, `RESULT: PASS` (8/8), unpiped exit code recorded in
  `logs/gates-1.log`. No new control commands, so no canary movement.

## Other findings (not fixed here)

- `mousePressEvent` still snaps the AUDITION tool's `transport.audition_start` position
  (`src/gui/ArrangerOverlays.cpp:213`). It is an edit-adjacent gesture and out of this bug's
  scope; whether an audition should begin on the grid or at the pointer was not decided here.
- `src/gui/ControlCommandsArrangerView.cpp:187` (`std::max(begin + 1, end)`) silently widens
  a genuinely zero-width `arrangement.zoom` span to one tick, which lands on the maximum
  zoom. Left alone: it is the command's typed contract for a malformed span, and the zoom
  tool no longer produces one.
