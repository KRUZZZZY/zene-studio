ALREADY-FIXED

# Cluster new-p17-107 - paint strokes at far zoom already paint every crossed grid cell

## Verdict: ALREADY-FIXED

Finding: `paintAlong()` in `src/gui/noteeditor/NoteCanvasGestures.cpp` (historical
line 80) sampled the stroke every two pixels, so at low zoom with one-tick grid
spacing a short drag could cross many cells while only its sampled endpoints
were painted. The suggested fix - enumerate every crossed grid cell instead of
sampling at a fixed pixel interval - is already on this branch.

## Code evidence (read this session)

- `src/gui/noteeditor/NoteCanvasGestures.cpp:115` `NoteCanvas::paintAlong`
  walks the segment over the grid's own boundaries, not pixel samples: its
  comment at `:117-120` states a cell can be narrower than a pixel, so the
  stroke is walked over tick-cell and row boundaries and every entered cell is
  painted, with `extendPaint(to)` closing the segment.
- `:122-130` seeds the start cell from `tickAtX`/`scrollY` in tick/row units
  (`cellTicks = max(1, gridTicks)`, row height from the grid) and paints it via
  `appendPaintCell` (`:54`, per-`(key, start)` dedupe).
- `:133-143` repeatedly steps whichever axis boundary (`nextBoundaryParam`,
  `:76`) comes first - both on a corner - painting each entered cell, then
  `extendPaint(to)` paints the release cell. No fixed pixel interval exists in
  this function any more.
- `:65` `cellAtStart` handles an exact-boundary backward start (the interior
  cell), completing the earlier boundary-start rounds.
- Callers are the two real mouse paths: move
  `src/gui/noteeditor/NoteCanvasInput.cpp:297` (`Drag::Paint: paintAlong`) and
  release `:370` (release closes the last segment); `pressPaint`
  (`NoteCanvasGestures.cpp:98-105`) paints the press cell. Far zoom is real:
  `include/NoteGrid.h:72` `minPixelsPerTick = 0.02`.
- The walk landed in ancestor commits of this branch's HEAD
  (`git merge-base --is-ancestor e52fb726c7 HEAD`, EXIT=0):
  `7940148658` "paint every grid cell a fast paint stroke crosses, through the
  release", `24de290adc` (vertical), `e52fb726c7` (2-D boundary walk),
  `b2ebc46ea6` (backward boundary start), cluster `new-p9-303-port`.
- Pre-existing regression already on the branch:
  `tests/src/gui/NoteEditorTest.cpp:863`
  `aSparsePaintStrokeAtNarrowZoomPaintsEveryCellThroughTheRelease` (zoom 0.02,
  12-tick cells narrower than a pixel, sparse move + release).

## New probe for the finding's exact scenario

`tests/src/gui/NoteEditorTest.cpp:886`
`aSparsePaintStrokeWithOneTickCellsAtFarZoomPaintsEveryTickItCrosses`:
sets the Paint tool, `setGridTicks(1)`, zoom 0.02 (0.02 px per tick), then a
press at x=6 (tick 300), one sparse move to x=7 (tick 350) and a release at
x=8 (tick 400) - a two-pixel drag spanning 100 one-tick cells. It asserts a
painted note at every tick 300..400 on key 62, exactly 103 notes in the clip
(2 pre-existing + 101 painted), and one undo restoring 2. It passes on this
branch with no product change.

To prove the probe catches the reported defect class, `paintAlong` was
temporarily mutated back to the historical two-pixel sampling
(`steps = max(|dx|,|dy|)/2`, `extendPaint` per sample; patch kept in the run
logs as `mutation-2px.patch`, reverse-applied afterwards, never committed).
Under the mutation the probe FAILS at tick 301
(`NoteEditorTest.cpp:901`, exit 1); restored, it passes (exit 0).

## Commands and exits (logs in runs/new-p17-107.r1/logs)

| Step | Command | EXIT |
|---|---|---:|
| Baseline build `zene NoteEditorTest` | `cmake --build build --target zene NoteEditorTest -j4 > logs/build-1-baseline.log 2>&1` | 0 |
| Baseline suite | `ctest -R '^NoteEditorTest$' -V > logs/test-1-baseline.log 2>&1` (from `build/tests`) | 0 (`Totals: 61 passed`) |
| Probe build | `cmake --build build --target NoteEditorTest -j4 > logs/build-2-probe.log 2>&1` | 0 |
| Probe on current code | `./NoteEditorTest aSparsePaintStrokeWithOneTickCellsAtFarZoomPaintsEveryTickItCrosses > logs/test-2-probe-one-tick.log 2>&1` | 0 |
| Mutation build (first try) | `cmake --build ... > logs/build-3-mutated.log 2>&1` | 2 (unused walk helpers under `-Werror`; helpers then referenced from the mutation) |
| Mutation build | same | 0 |
| Probe under 2-pixel mutation | `./NoteEditorTest aSparsePaintStroke... > logs/test-3-mutated-probe.log 2>&1` | **1** (`no painted note at tick 301`, `NoteEditorTest.cpp:901`) |
| Restore product file | `git diff -- src/gui/noteeditor/NoteCanvasGestures.cpp > logs/mutation-2px.patch` then `git apply -R logs/mutation-2px.patch` | 0 / 0 (`git status` then showed only the test file modified) |
| Rebuild restored | `cmake --build build --target zene NoteEditorTest -j4 > logs/build-4-restored.log 2>&1` | 0 |
| Full suite green | `ctest -R '^NoteEditorTest$' -V > logs/test-4-green.log 2>&1` | 0 (`Totals: 62 passed`) |
| C++ family build | `cmake --build build --target NoteEditorFlTest NoteEditorStepInputTest NoteEditorAccessibleSchemaTest -j4 > logs/build-5-family.log 2>&1` | 0 |
| C++ family run | `ctest -R 'NoteEditorTest$\|NoteEditorFlTest$\|NoteEditorStepInputTest$\|NoteEditorAccessibleSchemaTest$' --output-on-failure > logs/test-6-family-cpp.log 2>&1` | 0 (4 tests) |
| Gates (test-only diff) | `python3 .../feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1` | 0 (all PASS) |
| Gates (with report + registrations) | `python3 .../feature_check.py <worktree> > logs/gate-2-feature-check.log 2>&1` | 0 (all PASS, 4 changed files) |
| Whitespace | `git diff --check` | 0 |

No product (non-test) file is changed by this cluster: the net diff is the new
probe test, this report, and the two registration lines.

## Self-check

- **Regression test fails without the fix, passes with it:** there is no net
  product change to revert (the fix is already on the branch), so the probe was
  validated against a temporary mutation restoring the finding's historical
  two-pixel sampling in `paintAlong`: exit 1, failing at tick 301
  (`test-3-mutated-probe.log`), then exit 0 restored
  (`test-2-probe-one-tick.log`, and the full suite `test-4-green.log` exit 0,
  62 passed). The mutation patch was reverse-applied (exit 0) and is not in
  the commit.
- **Deterministic:** fixed `QTest::mousePress/mouseMove/mouseRelease` points
  (x = 6/7/8, y from the fixture's `point()`), fixed zoom 0.02
  (`NoteGrid::minPixelsPerTick`) and `setGridTicks(1)`; no sleeps on the drag
  path, no wall clock, no threads, no randomness.
- **Cause and siblings:** `paintAlong` (the named function) already enumerates
  crossed cells; both its callers (move `:297`, release `:370`) and `pressPaint`
  were checked and are consistent. The sibling `strokeAlong`
  (`NoteCanvasGestures.cpp:146`, mute/erase) is not a cell painter: it hits
  existing notes, whose drawn rects have a 3 px minimum width
  (`src/gui/noteeditor/NoteCanvas.cpp:214`) in rows at least 6 px tall
  (`include/NoteGrid.h:76-81`), with the `noteAt` touch-target fallback
  (`NoteCanvas.cpp:237-264`) added for narrow notes - the accepted design from
  clusters new-p9-303-port/new-p9-304, left unchanged. No product code changed.
- **No collateral damage:** no product, save/load or project code touched;
  the probe itself verifies one undo step removes all 101 painted notes
  (clip back to its 2 original notes). No limit or check added.
- **ALREADY-FIXED evidence:** `NoteCanvasGestures.cpp:115-144` (boundary walk,
  no pixel sampling), `:65`/`:76` helpers, ancestor commits
  `7940148658`/`24de290adc`/`e52fb726c7`/`b2ebc46ea6`
  (`git merge-base --is-ancestor e52fb726c7 HEAD` EXIT=0), the pre-existing
  narrow-zoom regression at `NoteEditorTest.cpp:863`, and the new one-tick
  probe at `:886` passing with exit 0 on the unmodified product.
- **Realtime/undo/commands:** GUI-thread code only; nothing added on the audio
  thread; no control command added; undo verified one-step by the probe.

## Other findings

- `ctest -R "NoteEditor"` (all five matches) exits 8 in this worktree
  (`test-5-family.log`): the four C++ siblings were initially unbuilt (built
  afterwards, `test-6-family-cpp.log` EXIT=0), and `ControlNoteEditor` fails
  alone too (`test-7-controlnoteeditor.log` EXIT=8) with "a real instrument is
  available for the conversion (devices=[])" - a plugin-scan/environment
  issue in the python driver, unrelated to this change (the net diff contains
  no product code). Not fixed here.
- No GUI screenshot artifact: no product GUI entry point changed; the GUI
  harness is `NoteEditorTest` driving real mouse events on the canvas.
