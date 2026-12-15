FIXED

# cluster new-p16-288 - "Range selection can convert an out-of-range tick to `tick_t`"

## Verdict and evidence

**REAL, fixed at the cause.** `ArrangerRangeOverlay::tickAt()` computed the tick of a viewport x through a
`double` and cast the result to `tick_t` with a lower clamp only. Above the tick domain the cast is undefined, and
the tick it produced was negative - a tick `range.set` refuses, so the drag selected nothing.

- **The defect**: `src/gui/ArrangerOverlays.cpp:108-117` (HEAD of this branch before the change). The old body:
  `return static_cast<tick_t>(std::max(0.0, std::round(ticks / snap) * snap));` - `std::max(0.0, ...)` bounds the
  bottom, nothing bounds the top, and `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).
- **Where the out-of-range value comes from**: `ticks = m_editor->currentPosition().getTicks() + (x - contentLeft()) *
  TimePos::ticksPerBar() / ppb` (line 111). The view's left edge is a tick that `SongEditor::scrolled(int)` writes
  straight from its argument (`src/gui/editors/SongEditor.cpp:276-281`; it is the slot the arranger's horizontal scroll
  bar drives), and `(x - contentLeft())` is an `int`, so one viewport past the ceiling is out of range.
- **It is undefined, and it was observed**: on the unfixed build the regression test's
  `tickAt(m_overlay->width() - 1)` answered **-2147483648** where the last tick is 2147483647 (`test-1.log`:
  `Actual (m_overlay->tickAt(right)): -2147483648 / Expected (last): 2147483647`). That is the x86-64
  `cvttsd2si` result for an out-of-range conversion, which C++ leaves undefined.
- **What the user saw**: `dispatchRange()` sends both ends to `range.set` (`ArrangerOverlays.cpp:242-244`), whose
  `start`/`end` are `tickProperty()` = integer `0..0x7fffffff` (`src/core/ControlVocabulary.cpp:117-120`), so a wrapped
  negative end is refused by the registry's argument check before the handler and **the drag selected no range**. Step
  4b's reverted run shows exactly that: `FAIL! 'range.active()' returned FALSE (the drag past the last tick selected no
  range)` (`test-8-reverted.log`).
- **The intended answer is the tick domain's ends**: the sibling mapping of the same view-to-tick sum already clamps -
  `Navigator::spanTicks()` returns `std::clamp(..., 0, numeric_limits<tick_t>::max())`
  (`src/gui/ArrangerNavigator.cpp:366-371`). The fix makes `tickAt()` answer the same way.
- **The fix** (`src/gui/ArrangerOverlays.cpp:113,117`, `#include <limits>` at line 21): the rounded value is computed
  once and clamped to `[0.0, double(std::numeric_limits<tick_t>::max())]` **before** the cast. The clamp binds only
  where the old cast was undefined; every in-range point maps to the same tick as before (the existing
  `tickAt(xAt(2 * Bar)) == 2 * Bar` and the range case are unchanged and green).
- **Reachability, stated plainly**: an ordinary drag cannot get there today. The song's content is capped at
  `MaxSongLength = 9999 * DefaultTicksPerBar` (`include/Song.h:81`), the scroll bar's maximum is the song length in
  bars times `ticksPerBar` (`SongEditor.cpp:675-678`), and the least zoom is 4 px per bar (`SongEditor.cpp:86`), so the
  mapping stays in the low millions of ticks. The state is reachable through the editor's own scroll slot with a tick
  near the ceiling, which the regression test drives; the guard is a bound on the mapping, not a change to any
  in-range behaviour. I do not claim a plain-gesture reproduction beyond that.

## Test matrix (checked before editing)

| Path | Case | Result |
| --- | --- | --- |
| normal | range drag 2 bars -> 5 bars over three rows (existing `theRangeToolDragsOutATimeRangeOverTheTracksBetween`) | PASS (test-6.log) |
| normal | `tickAt(xAt(2 * Bar)) == 2 * Bar`, no snapping drift | PASS (new case) |
| failure | release one viewport past the last tick: mapping is `INT32_MAX`, `range.set` takes it, the row is drawn | PASS after the fix, FAIL before it (test-8-reverted.log) |
| lower bound | `tickAt(-1000000) == 0` (unchanged, was already clamped) | PASS |
| exhaustion | the view's left edge at `last - 1 - span/2`, the whole drag past the ceiling | PASS |
| reconfiguration | `SongEditor::scrolled()` moves the view to the ceiling and back to 0 | PASS |
| audio thread | GUI only: no play/process path touched, the change is one branch-free expression (no allocation, no lock, no I/O, no logging) | n/a |
| platforms | `<limits>` + `std::clamp` only, no Qt API and no declaration/definition pair changed, so Qt 5.15 / MSVC / macOS are unaffected | n/a |

## Commands and results

### Round 2 (the GUI capture the review asked for; logs in `.../new-p16-288.r2/logs/`)

The fix is committed on this branch (round 1), so the product patch for step 4b comes from that commit rather than
from the working tree; `git apply -R` on it still reverts exactly the product hunks and nothing else.

| Step | Command | EXIT |
| --- | --- | --- |
| product patch | `git diff 18e9d7a1c0^ 18e9d7a1c0 -- src/gui/ArrangerOverlays.cpp > fix.patch` | 0 (25 lines) |
| 4b revert | `git apply -R fix.patch` | 0 |
| 4b reverted build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > build-1-reverted.log 2>&1` | 0 |
| 4b reverted test | from `build/tests`: `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-1-reverted.log 2>&1` | 1 (`'range.active()' returned FALSE (the drag past the last tick selected no range)`) |
| 4b reverted GUI run | `python3 gui-drive-ceiling-build.py <worktree> <logs> > build-gui-driver-unfixed.log 2>&1` then `QT_QPA_PLATFORM=offscreen gui-drive-ceiling logs/arranger-range-ceiling-unfixed.png > gui-ceiling-unfixed.log 2>&1` | 0 / 1 (`tickAt(1075)=-2147483648`, `range active=0`) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b restored build | `... -j4 > build-2-fixed.log 2>&1` | 0 |
| 4b restored test | `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-2-fixed.log 2>&1` | 0 |
| GUI run, fixed | `python3 gui-drive-ceiling-build.py <worktree> <logs> > build-gui-driver-fixed.log 2>&1` then `QT_QPA_PLATFORM=offscreen gui-drive-ceiling logs/arranger-range-ceiling.png > gui-ceiling-fixed.log 2>&1` | 0 / 0 (`range active=1 start=2147480208 end=2147483647`) |
| ctest family | from `build/tests`: `ctest -R '^Arranger' --output-on-failure > test-3-family.log 2>&1` | 0 (8/8) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 0 (8/8 PASS) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-288 > submit-1.log 2>&1` | see `## Self-check` |

### Round 1 (the original red/green, family and socket harness; logs in `.../new-p16-288.r1/logs/`)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-288.r1/logs/` (each command's output is in the file named;
`EXIT` was read from the shell, never from a pipe).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > build-1.log 2>&1` | 0 |
| RED test | from `build/tests`: `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-1.log 2>&1` | 1 (mapping -2147483648) |
| GREEN build | `... -j4 > build-3.log 2>&1` | 0 |
| GREEN test | `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-3.log 2>&1` | 0 |
| file family | from `build/tests`: `ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > test-6.log 2>&1` | 0 (all 13 cases) |
| family build | `CCACHE_DISABLE=1 cmake --build build --target ArrangerZoomBoundTest ArrangerTakePunchTest ArrangerFileDropTest ArrangerKeysNavigatorTest ArrangerClipboardKeysTest -j4 > build-8-family.log 2>&1` | 0 |
| ctest family | from `build/tests`: `ctest -R '^Arranger' --output-on-failure > test-10-family-full.log 2>&1` | 0 (8/8: both `Arranger*Test` files built here plus `ArrangerZoomNoGestures`; an earlier run, `test-7.log` EXIT=8, had 5 "Not Run" only because their binaries were not built yet) |
| 4b revert | `git diff -- src/gui/ArrangerOverlays.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b reverted build | `... -j4 > build-6-reverted.log 2>&1` | 0 |
| 4b reverted test | `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-8-reverted.log 2>&1` | 1 (`'range.active()' returned FALSE (the drag past the last tick selected no range)`) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b restored build | `... -j4 > build-7-refixed.log 2>&1` | 0 |
| 4b restored test | `./ArrangerOverlaysVideoLaneTest aRangeDraggedPastTheLastTickStopsAtIt > test-9-refixed.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 0 (8/8 PASS) |
| `zene` rebuild | `CCACHE_DISABLE=1 cmake --build build --target zene -j4 > build-9-zene.log 2>&1` | 0 |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 logs/gui-drive.py build/zene <worktree>/tests logs/arranger-range.png > gui-1.log 2>&1` | 0 |
| GUI harness, fixed binary | the same command over the relinked `zene`, output `> gui-2.log 2>&1` | 0 (byte-identical PNG, same sha256) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-288 > submit-1.log 2>&1` | see `## Self-check` |

The test in `tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp` is `aRangeDraggedPastTheLastTickStopsAtIt`: the view's
left edge is put a hair under the ceiling through `SongEditor::scrolled` (the product slot), the press lands inside the
tick range and the release - a real `QTest::mousePress`/`mouseMove`/`mouseRelease` on the overlay with the RANGE tool
chosen - rounds past it. It asserts the range became active, ends at `INT32_MAX`, starts below it, is drawn, and that
the far-left mapping is still tick 0. The case restores the view through `scrolled(0)` at the end (the project has no
clips, so the scroll bar itself has no range and `init()` could not move it back - that leak showed up as
`theZoomToolFillsTheWidthWithTheDraggedSpanAndIgnoresAJitter` failing in `test-4.log` before the restore was added).

## Files changed

- `src/gui/ArrangerOverlays.cpp` (the clamp; 3 lines of code, 4 of comment, one include)
- `tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp` (the regression case, `<cmath>`/`<limits>` includes)
- this report

`src/gui/ArrangerOverlays.cpp` is a fork file already listed in `tests/fork-sources.txt`; the test file is an existing
fork test. No new file needs registering, no command was added, no header/definition pair changed, and no save or load
code was touched.

## GUI evidence

### The gesture, driven at the tick ceiling (round 2 - this supersedes the socket capture below)

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-288.r2/logs/arranger-range-ceiling.png` (1600x1000, 122022 bytes,
sha256 `38f744fb1d53dbda3ed3589685cd6f53e64faa28171ecde0e894edf19ac4192d`). The driver runs the tree's own GUI
launch (`tests/src/gui/GuiTestApplication.h`, the real `GuiApplication`, main window and main window show path), adds
three tracks, chooses the RANGE tool through `arrangement.set_tool` (what the toolbar button and the tool menu
dispatch), puts the arranger's left edge at tick 2147481877 with `SongEditor::scrolled` - the slot the editor's
horizontal scroll bar drives, and the only seam that reaches the ceiling, since the scroll bar's own maximum is the
song's length - and then drives **the changed widget itself** with real mouse events:

```
QTest::mousePress(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(0, 16));
QTest::mouseMove(overlay, QPoint(1075, 16));
QTest::mouseRelease(overlay, Qt::LeftButton, Qt::NoModifier, QPoint(1075, 16));
```

The gesture leaves `range active=1 start=2147480208 end=2147483647` (the last tick) on a 715 px row
(`gui-ceiling-fixed.log`), and the capture is the control surface's own `window.screenshot`, invoked through
`ControlRegistry` - the same handler the socket exposes - so the PNG is the window as rendered after the gesture. The
ruler in the image reads bars 1184803..1184819, the tick ceiling's neighbourhood, and the teal range band runs from the
left edge to where the release's tick sits. `gui-drive-ceiling` exited 0.

**Contrast, same driver, same gesture, same build with only the product change reverted** (`git apply -R fix.patch`,
rebuilt): `tickAt(1075)` answered `-2147483648`, `range active=0 start=0 end=0` (`gui-ceiling-unfixed.log`), the driver
exited **1**, and the capture `logs/arranger-range-ceiling-unfixed.png` (sha256
`0bc740917c326df276f35f5423e6cd297295aacb5ff6a30e10962041587f2d41`) shows the same arranger at the same ceiling with
**no range band** - the defect as the user met it.

The driver is not product code and is not registered with CMake: `logs/gui-drive-ceiling.cpp` is built by
`logs/gui-drive-ceiling-build.py`, which reuses this tree's own recipe for `ArrangerOverlaysVideoLaneTest` - its
`compile_commands.json` entry for the flags, and its `link.txt` plus `objects1.rsp` for the object list, with the test's
two objects swapped for the driver's. Both files sit in the round-2 log folder for a reviewer to rebuild and re-run; the
widget gesture cannot be synthesised over the socket because the control surface has no input command, and no command
can put the view at the ceiling either, which is exactly why the driver runs the real application in process.

### The socket capture from round 1 (superseded: it set the range with `range.set` instead of driving the drag)

`/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-288.r1/logs/arranger-range.png` (1600x1000, 146697 bytes,
sha256 `943052cbc8fe7bd949e31752db3cf30f142f62e4d59a465f879cb66144efc205`): the real `zene` binary under
`QT_QPA_PLATFORM=offscreen`, three tracks, the RANGE tool chosen (`arrangement.set_tool`, i.e.
`ArrangerRangeOverlay::setTool`, what makes the overlay take the mouse), the ticks a drag from bar 2 to bar 8 maps to
(`range.set`, the command the drag dispatches), and `window.screenshot` of the result - the teal range over every row
from bar 2 to bar 8. It was taken twice: with the tree's existing `zene`, and again after `--target zene` relinked the
binary with this fix (`build-9-zene.log`, `gui-2.log`) - both runs exited 0 and wrote the same bytes. It is kept for the
record; it called the command the gesture dispatches rather than driving the gesture, which is what the review sent
back, so it is not the evidence for this fix.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R fix.patch` EXIT=0, rebuild EXIT=0, test EXIT=**1** (`FAIL! 'range.active()' returned FALSE`).
  Restored: `git apply fix.patch` EXIT=0, rebuild EXIT=0, test EXIT=**0**. Full case list green: `ctest -R
  '^ArrangerOverlaysVideoLaneTest$'` EXIT=0, and the whole `^Arranger` family (8 tests, after building the five
  binaries that were missing from this tree) EXIT=0.
- **The test is deterministic.** No timers, sleeps, `QTRY_*` or event-loop waits: the state is injected through
  `SongEditor::scrolled` (the editor's own slot), the geometry comes from `init()`'s fixed 40 px/bar zoom, the snap is
  read back and the drag's span asserted to be more than four snaps before it is used, and `QTest::mousePress/Move/Release`
  deliver their events synchronously.
- **The GUI capture drives the changed widget, not the command it dispatches (round-1 send-back).**
  `logs/gui-drive-ceiling.cpp` sends `QTest::mousePress`/`mouseMove`/`mouseRelease` to `ArrangerRangeOverlay` itself with
  the view at the tick ceiling and captures with `window.screenshot`; the fixed run exits 0 with
  `range active=1 end=2147483647`, and the identical run on the reverted build exits 1 with `range active=0` and a PNG
  that shows no band. No `range.set` call appears in the driver.
- **The fix is at the cause and complete.** The one conversion is `tickAt`; its callers are `mousePressEvent`
  (audition position), `finishGesture` (the zoom tool's span) and `dispatchRange` (the range's start and end), all of
  which now receive a tick inside the domain. The command that receives the value, `range.set`, keeps its schema
  (`tickProperty`, 0..INT32_MAX) - unchanged. The sibling of the same sum, `Navigator::spanTicks()`
  (`ArrangerNavigator.cpp:366-371`), already clamps to the same ends, so this file now matches it. No header changed, so
  no declaration/definition pair moves; `zene` was relinked with the change anyway (`build-9-zene.log`, EXIT=0), and
  the GUI harness was re-run over that binary.
- **No collateral damage.** No save or load path was touched, so old projects load as before. The clamp binds only
  where the old cast was undefined (above INT32_MAX); every point inside the domain maps exactly as before, and the
  lower clamp (0) is preserved in the same expression. `range.set` still accepts every tick from 0 to INT32_MAX, so no
  caller that legitimately exceeds the song length is rejected.
- **ALREADY-FIXED / FALSE-POSITIVE evidence**: does not apply - the verdict is FIXED, and the file:line evidence is in
  "Verdict and evidence" above.
- **Completion check (`submit_check.py`)**: round 2, `python3 .../submit_check.py <worktree> new-p16-288 >
  /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-288.r2/logs/submit-1.log 2>&1` EXIT=**0**,
  `RESULT: PASS - submit`, no FAIL item, working tree clean at `0b230501a0`; the five ASK items are answered by the
  bullets above (the GUI one by "The GUI capture drives the changed widget").

  ```
  PRE-SUBMIT CHECK for new-p16-288
    PASS  commits on the branch
    PASS  working tree clean
    PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-288.md
    PASS  tests added or changed - tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp
    PASS  gates (feature_check.py)
  RESULT: PASS - submit
  ```
- **Realtime / undo / commands**: nothing added to an audio path (this is a QWidget event handler; the changed
  expression allocates nothing, locks nothing, waits on nothing and logs nothing). No control command was added or
  changed, so the `ControlCommandsSnapshot` canary does not move, and `range.set` is `mutating = false` - the range is
  interface state, so undo is untouched.

## Other findings (not fixed here)

- `SongEditor::updateScrollBar(int len)` computes `len * TimePos::ticksPerBar()` in `int`
  (`src/gui/editors/SongEditor.cpp:675-678`): it overflows for a song longer than ~2.79 million bars.
- `ArrangerRangeOverlay::rangeRows()` places a row with `contentLeft() + static_cast<int>((tick -
  m_editor->currentPosition().getTicks()) * ppb / TimePos::ticksPerBar())` (`ArrangerOverlays.cpp:141-143`), an `int`
  product that overflows for a range end near the ceiling - the reverse mapping of the one this job fixed.
- `zoom()` does `begin + 1` and `fitSpan()` does `end - begin` in `tick_t` (`src/gui/ControlCommandsArrangerView.cpp:189-199`),
  so a zoom span that starts near the ceiling wraps.
