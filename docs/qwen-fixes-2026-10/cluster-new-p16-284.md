FALSE-POSITIVE

# cluster new-p16-284 - "Changing or clearing a range can leave its old highlight visible"

Finding (Luna patrol, `src/gui/ArrangerOverlays.cpp`:59, 156-169 as it was then; `:60`, `:163-178` now): the range
overlay has no system background and paints only the current range rows, so it does not clear the old pixels when the
range changes or is cleared; a moved/cleared range can stay tinted over the arranger. The finding's fix is to clear
the invalidated overlay area to transparent or repaint the underlying viewport before drawing the new range.

## Decision: FALSE-POSITIVE (nothing is left behind; the prescribed clear would paint the arranger black)

No product file changed. The overlay is a **child** widget of the `QScrollArea` viewport
(`editor->contentWidget()->viewport()`, `include/TrackContainerView.h:81-84`), not a window, so it paints onto the
viewport's own backing store; a non-opaque child (no `WA_OpaquePaintEvent`, no `autoFillBackground`) is repainted
over whatever is under it in the dirty region. Measured on this machine with real Qt 6 and real backing-store
pixels (offscreen `QScreen::grabWindow` reads the same backing store the paint wrote): after the range moves from
row1 to row2 the old row reads its track colour again, and after clearing both rows read their track colours
(`probe-1-offscreen.log`). The prescribed "clear to transparent" was measured too in the sibling cross-hair unit
(new-p16-285, `probe-1-frames.log`, `=== clear-cousin ===`): it turns the whole area the overlay covers black, so
applying it would create a new defect.

### The code (read; current line numbers)

- `src/gui/ArrangerOverlays.cpp:55-69` constructor: parent is `editor->contentWidget()->viewport()` (`:56`),
  `setAttribute(Qt::WA_NoSystemBackground)` at `:60`. It never sets `WA_OpaquePaintEvent` and never enables
  `autoFillBackground`, so Qt does not treat it as opaque: the viewport under it is painted first.
- `paintEvent` `:163-178` draws only the current rows (`fillRect` + edge lines); with no active range
  `rangeRows()` (`:137-154`) returns `{}` (guard at `:140`), so it draws nothing.
- Every range change calls `update()` on the overlay: `ArrangerRange::set`/`clear`
  (`src/core/ArrangementEdits.cpp:578`, `:586`) emit `changed()`, connected to `QWidget::update` at
  `ArrangerOverlays.cpp:65`; zoom emits `pixelsPerBarChanged`, also connected (`:66`); scrolling/zooming repaints
  the viewport, and `eventFilter` `:92-99` calls `update()` when the rows moved (`:97`). So every state that has
  old highlight on screen is followed by a repaint request for the whole overlay; there is no path that leaves the
  old fill painted. The contract is the repo's own, written at `:95-96`: "The overlay is a transparent child of the
  viewport it watches, and repainting it repaints that viewport".
- The scroll area is plain `QScrollArea` subclass (`TrackContainerView.h:187-199`): frame style only
  (`TrackContainerView.cpp:673`), horizontal policy off (`:674`), `setWidgetResizable(true)` (`:123`) - no
  `WA_PaintOnScreen`/`WA_StaticContents` anywhere in the tree (fff grep, 0 matches) that could make the viewport
  paint directly on screen and skip the backing-store composite. The sibling overlays use the same pattern and
  never clear: `ArrangerEditPreview` (`src/gui/ArrangerEditPreview.cpp:83`, `paintEvent :176` never fills) and
  `ArrangerAids` cross-hair (`src/gui/ArrangerAids.cpp:68`, `:90-99`), measured false-positive in new-p16-285.

### Measured: real Qt 6, real backing store

Probe source `logs/probe-source/range-overlay-probe.cpp` builds the exact nesting (window -> `QScrollArea` ->
content widget with three distinctly coloured rows -> `WA_NoSystemBackground` overlay child of the viewport with
the same `eventFilter`/`paintEvent` logic, fill alpha 60). `QScreen::grabWindow` reads the persistent backing
store on this platform (discriminator and three nestings in new-p16-285's `probe-1-frames.log` /
`probe-2-grab-reads-backing-store.log`).

`probe-1-offscreen.log` (offscreen platform; the real X display is unavailable here - `Xvnc :83` segfaults in the
NVIDIA EGL DRI3 init, `xvnc.log`, probe exit 134):

- `frame1(range=row1) screen old=#3caa00 new=#0000aa` - row1 tinted (blend of fill over `#00aa00`), row2 plain.
- `frame2(range=row2) screen old=#00aa00 new=#3c2882` - **old row back to its track colour**, new row tinted.
- `frame3(range=cleared) screen old=#00aa00 new=#0000aa` - both plain.
- `grab-overlay-cleared center=#000000 alpha=0` - `QWidget::grab()` renders fresh, so it cannot show a trail; the
  `grabWindow` frames above are the persistent store.

### Guard added (deterministic: the overlay never paints over the tracks under it)

`tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp` slot `aClearedRangeLeavesNoHighlightBehind` (after
`theRangeToolDragsOutATimeRangeOverTheTracksBetween`): with the range cleared, renders the real overlay
synchronously (`QWidget::render` - no event-loop waits, no timers) onto an image pre-filled with the track
colour, a backing-store stand-in, and requires no pixel changed. GREEN on the shipped product code
(`test-1.log` EXIT=0, `test-3-green.log` EXIT=0). It bites: with the finding's prescribed clear
(`CompositionMode_Source` fill `Qt::transparent` in `paintEvent`) applied, it FAILS at
`ArrangerOverlaysVideoLaneTest.cpp(260)` - "a cleared range painted over 64000 pixels" (`test-2-mutant.log`
EXIT=8). The mutant was reverted with `git checkout -- src/gui/ArrangerOverlays.cpp` and does not appear in the
commit.

## Commands run (worktree `kads-new-p16-284`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-284.r1/logs/`)

| step | command | EXIT |
| --- | --- | --- |
| probe build (`g++ -std=c++20 -O1 -fPIC`, `pkg-config Qt6Widgets Qt6Gui Qt6Core`) | `g++ ... range-overlay-probe.cpp -o range-probe ... > probe-0-build.log 2>&1` | 0 |
| probe frames, offscreen (real backing store) | `QT_QPA_PLATFORM=offscreen ./range-probe > probe-1-offscreen.log 2>&1` | 0 |
| probe frames, real X display attempt | `Xvnc :83 ...; DISPLAY=:83 QT_QPA_PLATFORM=xcb ./range-probe > probe-2-xcb.log 2>&1` | 134 (server segfaults in NVIDIA EGL DRI3 init, `xvnc.log`; no display on this box) |
| build the guard slot | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > build-1.log 2>&1` | 0 (first attempt EXIT=2: missing `<QPainter>` include, added; then 0) |
| run on the unmodified product code | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > test-1.log 2>&1` | 0 (1/1 passed) |
| MUTANT: the finding's clear (`CompositionMode_Source`, fill `Qt::transparent`) added to `paintEvent` | `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > build-2-mutant.log 2>&1` | 0 |
| MUTANT run | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > test-2-mutant.log 2>&1` | 8 (FAIL: `ArrangerOverlaysVideoLaneTest.cpp(260)`, 64000 pixels painted over) |
| revert the mutant, rebuild | `git checkout -- src/gui/ArrangerOverlays.cpp`; `cmake --build build --target ArrangerOverlaysVideoLaneTest -j4 > build-3-revert.log 2>&1` | 0 |
| re-run after revert | `cd build/tests && ctest -R '^ArrangerOverlaysVideoLaneTest$' --output-on-failure > test-3-green.log 2>&1` | 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8 rows PASS) |

`git diff --stat` after the revert: `tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp | 38 +++++`, nothing under
`src/`, `include/` or `plugins/`.

## Files committed

- `tests/src/gui/ArrangerOverlaysVideoLaneTest.cpp` (one `<QPainter>` include + the guard slot; the file is
  already listed in `tests/fork-sources.txt`, so no registration change).
- `docs/qwen-fixes-2026-10/cluster-new-p16-285.md` is the sibling report; this report is
  `docs/qwen-fixes-2026-10/cluster-new-p16-284.md`.

No product file changed; the mutant edit to `src/gui/ArrangerOverlays.cpp` was reverted with `git checkout --` and
does not appear in the commit.

Nothing under `src/gui` changed, so there is no changed GUI entry point to drive and no harness screenshot to
take; the picture evidence here is the backing-store pixel frames in `probe-1-offscreen.log`. A real-display
capture was attempted and is impossible on this box (Xvnc segfaults in the NVIDIA EGL DRI3 path, `xvnc.log`).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** The verdict is
  FALSE-POSITIVE: there is no product change, so there is nothing to revert. The equivalent proof is the
  mutation: with the finding's prescribed fix applied (`build-2-mutant.log` EXIT=0, `test-2-mutant.log` EXIT=8,
  `ArrangerOverlaysVideoLaneTest.cpp(260)`) the guard FAILS; with the product code as shipped
  (`build-1.log`/`test-1.log` EXIT=0, `build-3-revert.log`/`test-3-green.log` EXIT=0) it PASSES.
- **The test is deterministic.** No wall clock, no `qWait`, no sleep, no timer: the slot clears the range, pumps
  the event loop a fixed number of passes (`QCoreApplication::processEvents`, as the file's other slots do), and
  renders synchronously via `QWidget::render`. The probe injects the three range states directly (row1, row2,
  cleared) instead of driving a real pointer.
- **The fix is at the cause and complete; callers and siblings checked.** Nothing changed in product code. The
  overlay has one construction path (`ArrangerOverlays.cpp:55-69`); its repaint entry points are
  `ArrangerRange::changed` (`:65`), `pixelsPerBarChanged` (`:66`) and the viewport-Paint filter (`:97`), all read.
  Siblings checked: `ArrangerEditPreview.cpp` (`:83`, `:176`) and `ArrangerAids.cpp:67-68,90-108` use the same
  transparent-child pattern and never clear.
- **No collateral damage.** No product, saved-data, limit or check changed; the commit is one test slot and this
  report. The slot creates its own overlay on a scratch canvas and deletes it; it does not touch the config store
  or undo.
- **FALSE-POSITIVE evidence.** Code: `src/gui/ArrangerOverlays.cpp:56` (child of the viewport), `:60`
  (`WA_NoSystemBackground`), `:65-66` (`update()` on every range/zoom change), `:97` (update when rows move),
  `:140` (empty rows with no range), `:163-178` (`paintEvent` fills only the current rows). Contract: `:95-96`
  ("repainting it repaints that viewport"). Measurement: `probe-1-offscreen.log` (no residue after move or clear
  in the real scroll-area nesting). The prescribed fix measured black over the whole area
  (`test-2-mutant.log`, 64000 pixels).
- **Realtime.** No audio-thread code touched; the changed file is a GUI test.

## Other findings

- Every range change and every viewport repaint that moves the rows calls `update()` on a full-viewport overlay,
  and repainting the overlay repaints the viewport under it (new-p16-285's `probe-1-frames.log`). A drag therefore
  repaints the whole arranger per step. That is performance (`ArrangerOverlays.cpp:65-66,97`), not this finding,
  and is not changed here.
- No real X display is usable on this box: `Xvnc :83` segfaults in the NVIDIA EGL DRI3 init (`xvnc.log`, probe
  EXIT=134) and there is no `Xvfb`. Backing-store artefacts were measured offscreen instead, which reads the same
  persistent store (`QScreen::grabWindow` discriminator in new-p16-285).
