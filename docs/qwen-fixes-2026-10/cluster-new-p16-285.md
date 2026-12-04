FALSE-POSITIVE

# cluster new-p16-285 - "The crosshair can leave guide lines behind"

Finding (Luna patrol, `src/gui/ArrangerAids.cpp`:64, 86-95, 98-104 as it was then; `59-108` now): the cross-hair
overlay has no system background and `paintEvent()` draws only the current guides, so old guide lines can stay on
screen while the pointer moves, or after it leaves the arranger. The finding's fix is to clear the previous guide
area to transparent before drawing.

## Decision: FALSE-POSITIVE (nothing is left behind; the prescribed clear would paint the arranger black)

No product file changed. The overlay is a **child** widget, not a window, so it paints onto the arranger's own
backing store; Qt repaints the widgets under a non-opaque child in the dirty region before the child paints.
Measured on this machine with real Qt 6 and real backing-store pixels: when the guide moves, the old column returns
to the colour of whatever is under it, and when the pointer leaves the arranger no guide pixel is left
(`probe-1-frames.log`). The prescribed "clear to transparent" was measured too - it turns the whole area the overlay
covers black (`=== clear-cousin ===`), so applying it would create a new defect.

### The code (read; current line numbers)

- `src/gui/ArrangerAids.cpp:59-108` `CrosshairOverlay`: `setAttribute(Qt::WA_TransparentForMouseEvents)` at `:67`,
  `setAttribute(Qt::WA_NoSystemBackground)` at `:68`. It never sets `WA_OpaquePaintEvent` and never enables
  `autoFillBackground`, so Qt does not treat it as opaque: the arranger under it is painted first.
- `paintEvent` `:90-99` returns at `:92` when `!rect().contains(m_at)`, else draws the two dashed guides (`:94-98`).
- `follow()` `:102-108` sets `m_at` from the cursor and calls `update()` at `:108` on every change - including the
  change to `(-1, -1)` when the pointer leaves (`:105`). So every state that has old guides on screen is followed by
  a repaint request for the whole overlay; there is no path that leaves old guides painted.
- The intended contract is the repo's own, written for the sibling overlay at `src/gui/ArrangerOverlays.cpp:94-95`:
  "The overlay is a transparent child of the viewport it watches, and repainting it repaints that viewport, so an
  unconditional update() here would feed itself forever." That is the same mechanism that clears the old guides. The
  two established siblings also never clear their own area: `ArrangerEditPreview` (`src/gui/ArrangerEditPreview.cpp:83`
  sets `WA_NoSystemBackground`, its `paintEvent` at `:176` draws its ghost, effects and snap and never fills) and
  `ArrangerRangeOverlay` (`src/gui/ArrangerOverlays.cpp:59`; its `paintEvent` at `:158` fills only the rows it marks).

### Measured: real Qt 6, real backing store

Probe source `logs/probe-source/crosshair-backing-store-probe.cpp` builds an overlay with exactly the attributes and
paint logic above, nested three ways (parent paints / viewport-like sibling under a raised overlay / scroll-area-like
cousin, which is the real arranger's shape), plus a case where nothing under the overlay paints.

`QScreen::grabWindow` reads the persistent backing store on this platform, not a fresh render: the discriminator
(`logs/probe-source/grabwindow-discriminator.cpp`, `probe-2-grab-reads-backing-store.log`) grabs a widget that had
been painted twice, the grab caused no further paint (`before grab=2 after grab=2`), and the pixel read back that
widget's green (`pixel in marker=#00a000`).

`probe-1-frames.log`: guide at x=10, then moved to x=100 by `update()` alone, then the pointer leaves and `paintEvent`
returns exactly as `ArrangerAids.cpp:92` does.

- `=== cousin ===` (the real shape): frame1 `at10=#ff0000` (the guide); frame2 `at10=#00a000` (the viewport under it)
  and `at100=#ff0000` (the new guide); frame3 `at10=#00a000 at100=#00a000` - no residue. `parent paints: before=1
  afterFirst=2 afterMove=4`, `parent last region: rects=1 bounds=0,0 400x300`: the widget under the overlay repainted
  the whole overlay area for each update.
- `=== blank ===` (nothing under the overlay paints at all): the old guide still goes - `at10=#efefef`, the window
  background.
- `=== clear-cousin ===` (the finding's fix: fill the widget with `Qt::transparent` in `CompositionMode_Source`
  before drawing): `frame1 at100=#000000`, `frame3 at10=#000000 at100=#000000` - the whole 400x300 area the overlay
  covers is black over the arranger.

### Guard added (deterministic: the area under the overlay is never painted over)

`tests/src/gui/WorkspaceAccessTest.cpp:497-532` `theCrosshairLeavesTheArrangerShowingThrough` installs the real aids
on a canvas widget, shows the cross-hair, and renders the real overlay synchronously (`QWidget::render` - no event
loop, no timer, no cursor polling) into an image pre-filled with the canvas colour, a backing-store stand-in. With no
guide to draw, no pixel may change. GREEN on the unmodified product code (`test-1.log` EXIT=0, `test-3-green.log`
EXIT=0). It bites: with the finding's clear applied to `paintEvent`, it FAILS at `WorkspaceAccessTest.cpp(530)` -
"the overlay painted over 64000 pixels of the arranger" (`test-2-mutant.log` EXIT=8).

## Commands run (worktree `kads-new-p16-285`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-285.r1/logs/`)

| step | command | EXIT |
| --- | --- | --- |
| build the guard slot | `cmake --build build --target WorkspaceAccessTest -j4 > build-1.log 2>&1` | 0 |
| run on the unmodified product code | `cd build/tests && ctest -R '^WorkspaceAccessTest$' --output-on-failure > test-1.log 2>&1` | 0 (1/1 passed) |
| probe build (both probes, `g++` with `pkg-config Qt6Widgets Qt6Gui Qt6Core`) | `g++ -std=c++20 -O1 -fPIC crosshair-backing-store-probe.cpp -o crosshair-probe $(pkg-config --cflags --libs Qt6Widgets Qt6Gui Qt6Core) > probe-0-build.log 2>&1` | 0 (`PROBE_BUILD_EXIT=0`, `DISC_BUILD_EXIT=0`) |
| probe frames, five nestings | `for v in green covered cousin blank clear-cousin; do ./crosshair-probe $v; done > probe-1-frames.log 2>&1` | 0 |
| grab discriminator | `./grab-disc > probe-2-grab-reads-backing-store.log 2>&1` | 0 |
| MUTANT: the finding's clear (fill `Qt::transparent`, `CompositionMode_Source`) added to `paintEvent` | `cmake --build build --target WorkspaceAccessTest -j4 > build-2-mutant.log 2>&1` | 0 |
| MUTANT run | `cd build/tests && ctest -R '^WorkspaceAccessTest$' --output-on-failure > test-2-mutant.log 2>&1` | 8 (FAIL: `WorkspaceAccessTest.cpp(530)`, 64000 pixels painted over) |
| revert the mutant, rebuild | `git checkout -- src/gui/ArrangerAids.cpp`; `cmake --build build --target WorkspaceAccessTest -j4 > build-3-revert.log 2>&1` | 0 |
| re-run after revert | `cd build/tests && ctest -R '^WorkspaceAccessTest$' --output-on-failure > test-3-green.log 2>&1` | 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8 rows PASS) |
| family: build the other test that installs the aids (it was not built yet - the first family run reported it "Not Run", EXIT=8) | `cmake --build build --target TouchLayoutTest -j4 > build-4-family.log 2>&1` | 0 |
| family run | `cd build/tests && ctest -R '^(WorkspaceAccessTest\|TouchLayoutTest)$' --output-on-failure > test-4-family.log 2>&1` | 0 (2/2 passed) |

`git diff --stat` after the revert: `tests/src/gui/WorkspaceAccessTest.cpp | 39 +++++`, nothing under `src/`,
`include/` or `plugins/`.

## Files committed

- `tests/src/gui/WorkspaceAccessTest.cpp` (two includes + the guard slot; the file is already listed in
  `tests/fork-sources.txt`, so no registration change).
- `docs/qwen-fixes-2026-10/cluster-new-p16-285.md` (this report).

No product file changed; the mutant edit to `src/gui/ArrangerAids.cpp` was reverted with `git checkout --` and does
not appear in the commit.

Nothing under `src/gui` changed, so there is no changed GUI entry point to drive and no harness screenshot to take;
the picture evidence here is the backing-store pixel frames in `probe-1-frames.log`.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** The verdict is FALSE-POSITIVE:
  there is no product change, so there is nothing to revert. The equivalent proof is the mutation: with the finding's
  prescribed fix applied (`build-2-mutant.log` EXIT=0, `test-2-mutant.log` EXIT=8, `WorkspaceAccessTest.cpp(530)`)
  the guard FAILS; with the product code as shipped (`build-1.log`/`test-1.log` EXIT=0, `build-3-revert.log`/
  `test-3-green.log` EXIT=0) it PASSES.
- **The test is deterministic.** No wall clock, no `qWait`, no sleep, no timer, no `QCursor` polling: the slot calls
  `installArrangerAids`/`showCrosshair` and then `QWidget::render` synchronously. Its only inputs are the widget's
  geometry and its paint logic. The probe injects the three frame states directly (guide at x=10, at x=100, pointer
  outside) instead of moving a real pointer.
- **The fix is at the cause and complete; callers and siblings checked.** Nothing was changed in product code. The
  overlay has one construction path, `installArrangerAids` (`src/gui/ArrangerAids.cpp:168-182`), called from
  `src/gui/WorkspaceMenus.cpp:252` and from tests; its two siblings in the same arranger use the same transparent-child
  pattern (`ArrangerEditPreview.cpp:83,176`, `ArrangerOverlays.cpp:59,94-95`) and were read to confirm the contract.
- **No collateral damage.** No product, saved-data, limit or check changed; the commit is one test slot and this
  report. The slot does not touch the config store or undo: it calls `showCrosshair` directly, as the existing
  `theCrosshairIsAPreference` slot calls `installArrangerAids`, and it turns the cross-hair off again at the end.
- **FALSE-POSITIVE evidence.** Code: `src/gui/ArrangerAids.cpp:67-68` (transparent, non-opaque child), `:90-99`
  (`paintEvent`), `:102-108` (`update()` on every guide change). Contract: `src/gui/ArrangerOverlays.cpp:94-95`
  ("repainting it repaints that viewport"), plus the two sibling overlays that never clear. Measurement:
  `probe-1-frames.log` (no residue in any nesting, including the pointer leaving) and `probe-2-grab-reads-backing-store.log`
  (the pixel source is the persistent backing store, not a fresh render). The prescribed fix measured black over the
  whole arranger (`probe-1-frames.log`, `=== clear-cousin ===`).
- **Realtime.** No audio-thread code touched; the changed file is a GUI test.

## Other findings

- Every moved guide calls `update()` on a full-arranger overlay (30 Hz poll, `src/gui/ArrangerAids.cpp:80,108`), and
  repainting the overlay repaints the arranger under it (`parent last region: bounds=0,0 400x300` in
  `probe-1-frames.log`). A moving pointer therefore repaints the whole arranger up to 30 times a second. That is
  performance, not this finding, and is not changed here.
- `window.screenshot` renders with `QWidget::grab()` (`src/gui/ControlCommandsShell.cpp:419`), a fresh render, so it
  cannot show backing-store artefacts such as trails; those need `QScreen::grabWindow`, as `MixerMeteringTest` does
  behind `ZENE_TEXTFLOAT_SHOT_DIR`. Worth knowing for anyone reproducing a paint artefact.
