FALSE-POSITIVE

# cluster new-p16-286 - "Drag preview can leave stale effects or ghost outlines"

Finding (Luna patrol, `src/gui/ArrangerEditPreview.cpp`:82-83, 126-145, 176-190 as it was then; same lines
now): `layout()` clears preview state, but the no-system-background widget paints no replacement for effects
or a ghost that disappeared, so dragging a clip over another clip and then into empty time can leave the
old trim/crossfade tint in the preview. The finding's fix is to clear the previous preview area to
transparent before painting the updated layout.

## Decision: FALSE-POSITIVE (nothing is left behind; the prescribed clear would paint the arranger black)

No product file changed. The preview is a **child** widget of the scroll viewport, sized to the viewport
and raised above the track content, so it paints onto the viewport's own backing store; Qt repaints the
widgets under a non-opaque child in the dirty region before the child paints. Measured on this machine
with real Qt 6 and real backing-store pixels (`QScreen::grabWindow` after `processEvents()` settles
every paint): with the clip over another clip the wash is drawn; with the state cleared and only
`update()` called the old wash and ghost are gone and the pixels under them are the arranger's own
again (`probe-1-frames.log`, `=== mode=none ===`). The prescribed "clear to transparent" was measured
too - it turns the whole area black over the arranger (`=== mode=clear ===`), so applying it would
create a new defect. (The inverse mistake, `WA_OpaquePaintEvent` instead of `WA_NoSystemBackground`,
does leave the stale wash - `=== mode=opaque ===` - which is why the guard below pins the attribute
contract and not just the paint.)

### The code (read; current line numbers)

- `src/gui/ArrangerEditPreview.cpp:77-89` constructor: parented to `editor->contentWidget()->viewport()`
  (`:78`), `WA_TransparentForMouseEvents` (`:82`), `WA_NoSystemBackground` (`:83`), geometry = viewport
  rect (`:86`), `hide()` until a drag (`:88`). It never sets `WA_OpaquePaintEvent` and never enables
  `autoFillBackground`, so Qt does not treat it as opaque: the track content under it is painted first.
- `layout()` `:126-146` clears `m_effects`/`m_lockedEffects`/`m_ghost`/`m_snapX`/`m_refused` (`:128-132`)
  and rebuilds them from the current drag. `showDrag()` `:91-102` calls `layout()` then `show()`/
  `raise()`/`update()` (`:98-101`); `endDrag()` `:104-111` clears and hides. Every state change is
  followed by a full-overlay `update()`, so there is no path that leaves old paint on screen.
- `paintEvent` `:176-197` draws only the current ghost/effects/snap/refusal and never fills its area.
- The intended contract is the repo's own, written for the sibling range overlay at
  `src/gui/ArrangerOverlays.cpp:94-97`: "The overlay is a transparent child of the viewport it watches,
  and repainting it repaints that viewport, so an unconditional update() here would feed itself
  forever." That is the same mechanism that clears the old effects - and the reason a self-clear in
  `paintEvent` would feed itself. The sibling `ArrangerRangeOverlay` also never clears
  (`ArrangerOverlays.cpp:60,163-178`), and cluster new-p16-285 already established the same verdict for
  the cross-hair overlay (`docs/qwen-fixes-2026-10/cluster-new-p16-285.md`).

### Measured: real Qt 6, real backing store, the real hierarchy

Probe source `probe-source/preview-probe.cpp` builds the exact nesting (QScrollArea > viewport >
content, preview a child of the viewport raised and sized to it, same widget attributes and paint
logic), in three overlay behaviours. It reads the persistent backing store via
`QGuiApplication::primaryScreen()->grabWindow(...)` after pumping events, never a fresh render.
Frame 1 has a wash and a ghost; frame 2 is the cleared state with `update()` only - the finding's case.

- `=== mode=none ===` (the shipped code): frame1 effect `#6f3e68` (the wash over the clip), frame2
  effect `#2060a0` (the clip's own colour), ghost-top back to the track background `#181818` - no residue.
- `=== mode=clear ===` (the finding's fix: `CompositionMode_Source` fill of the previous area with
  `Qt::transparent` before drawing): frame1 effect `#5a0000`, frame2 `#000000` - the whole area the
  overlay covers is black over the arranger.
- `=== mode=opaque ===` (`WA_OpaquePaintEvent` instead of `WA_NoSystemBackground`): frame2 effect stays
  `#6f3e68` - the stale wash the finding describes, created by making the widget opaque, which the
  shipped code does not do.

## Guard added (deterministic: the empty preview paints over nothing)

`tests/src/gui/ArrangerTimelineTestParts2.h` `theDragPreviewLeavesNoStalePaintWhenItsAreaClears`
(declared in `ArrangerTimelineTest.cpp`), reusing the existing drag-preview fixture: overlap mode trim,
one clip over another (the preview has one effect and a ghost), then the clip moved to empty time and
back to its start tick (the state `layout()` leaves: no effects, no ghost, no snap line, not refused).
It then renders the real overlay synchronously (`QWidget::render` - no event loop, no timer, no
pointer) onto an image pre-filled with the arranger colour, a backing-store stand-in, and requires
that no pixel changed. Green on the unmodified product code (`test-1-slot.log` EXIT=0, `test-3-slot.log`
EXIT=0, `ctest` EXIT=0). It bites: with the finding's clear added to `paintEvent` it FAILS -
"the empty drag preview painted over 421792 pixels of the arranger" (`test-2-mutant.log` EXIT=1,
`ArrangerTimelineTestParts2.h:531`). Note the slot asserts the ghost case correctly: dragging into
empty time keeps the ghost at the clip's start tick (that is the ghost's job, `layout()` `:137`), so
the cleared state is the drag back on its start tick, not merely empty time.

## Commands run (worktree `kads-new-p16-286`; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-286.r1/logs/`)

| step | command | EXIT |
| --- | --- | --- |
| probe build | `g++ -std=c++20 -O1 -fPIC preview-probe.cpp -o preview-probe $(pkg-config --cflags --libs Qt6Widgets Qt6Gui Qt6Core) > probe-0-build.log` | 0 |
| probe frames, three modes | `for m in none clear opaque; do PREVIEW_MODE=$m ./preview-probe; done > probe-1-frames.log` | 0 (`RESULT mode=none clean`, `mode=clear` black, `mode=opaque STALE-PRESENT`) |
| build the guard slot | `cmake --build build --target ArrangerTimelineTest -j4 > build-1.log` | 0 |
| run the guard slot on the unmodified product | `./ArrangerTimelineTest theDragPreviewLeavesNoStalePaintWhenItsAreaClears > test-1-slot.log` | 0 (PASS, `test-1-slot.log:22`) |
| full family on the unmodified product | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > test-1.log` | 0 (1/1 passed; an earlier run failed only on a test-scenario error - the ghost at the start tick - fixed in the test, product untouched) |
| MUTANT: the finding's clear added to `paintEvent` | `cmake --build build --target ArrangerTimelineTest -j4 > build-2-mutant.log` | 0 |
| mutant run | `./ArrangerTimelineTest theDragPreviewLeavesNoStalePaintWhenItsAreaClears > test-2-mutant.log` | 1 (FAIL: 421792 pixels painted over, `ArrangerTimelineTestParts2.h:531`) |
| revert the mutant, rebuild | `git checkout -- src/gui/ArrangerEditPreview.cpp`; `cmake --build build --target ArrangerTimelineTest -j4 > build-3-revert.log` | 0 |
| re-run after revert | `./ArrangerTimelineTest theDragPreviewLeavesNoStalePaintWhenItsAreaClears > test-3-slot.log`; `ctest -R '^ArrangerTimelineTest$' > test-3-green.log` | 0 / 0 (1/1 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log` | 0 (`RESULT: PASS`, 8 rows PASS) |

`git diff --stat` after the revert: `tests/src/gui/ArrangerTimelineTest.cpp` and
`tests/src/gui/ArrangerTimelineTestParts2.h` only; nothing under `src/` or `include/`.

## Files committed

- `tests/src/gui/ArrangerTimelineTest.cpp` (the slot declaration),
  `tests/src/gui/ArrangerTimelineTestParts2.h` (the slot definition) - both already listed in
  `tests/fork-sources.txt`, so no registration change.
- `docs/qwen-fixes-2026-10/cluster-new-p16-286.md` (this report).

No product file changed; the mutant edit to `src/gui/ArrangerEditPreview.cpp` was reverted with
`git checkout --` and does not appear in the commit.

Nothing under `src/gui` changed, so there is no changed GUI entry point to drive and no harness
screenshot to take; the picture evidence here is the backing-store pixel frames in `probe-1-frames.log`.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** The verdict is
  FALSE-POSITIVE: there is no product change, so there is nothing to revert. The equivalent proof is
  the mutation: with the finding's prescribed fix applied (`build-2-mutant.log` EXIT=0,
  `test-2-mutant.log` EXIT=1, `ArrangerTimelineTestParts2.h:531`) the guard FAILS; with the product
  code as shipped (`build-1.log`/`test-1-slot.log` EXIT=0, `build-3-revert.log`/`test-3-slot.log`
  EXIT=0) it PASSES.
- **The test is deterministic.** No wall clock, no `qWait`, no sleep, no timer: the slot calls
  `ArrangerEditPreview::showDrag` and then `QWidget::render` synchronously, and drives the drag state
  by moving the clip itself. The probe injects the two frame states directly instead of moving a real
  pointer.
- **The fix is at the cause and complete; callers and siblings checked.** Nothing was changed in
  product code. The preview has one construction path, `installArrangerOverlays`
  (`src/gui/ArrangerOverlays.cpp:282`), and one caller of `showDrag`, `ClipView::mouseMoveEvent`
  (`src/gui/clips/ClipView.cpp:936`), which always goes through `layout()` + `update()`; its two
  siblings in the same viewport use the same transparent-child pattern
  (`ArrangerRangeOverlay` `ArrangerOverlays.cpp:60,163-178`; `CrosshairOverlay`
  `ArrangerAids.cpp:67-68,90-99`) and were read to confirm the contract.
- **No collateral damage.** No product, saved-data, limit or check changed; the commit is one test
  slot and this report. The slot ends the drag (`endDrag`) so it leaves no preview behind for the
  next case.
- **FALSE-POSITIVE evidence.** Code: `src/gui/ArrangerEditPreview.cpp:82-88` (transparent,
  non-opaque child of the viewport), `:126-146` (`layout()` clears and rebuilds), `:176-197`
  (`paintEvent`). Contract: `src/gui/ArrangerOverlays.cpp:94-97` ("repainting it repaints that
  viewport"). Measurement: `probe-1-frames.log` - no residue in `mode=none`, black over the arranger
  in `mode=clear`, and the stale wash only under `mode=opaque`, which the shipped code does not set.
- **Realtime.** No audio-thread code touched; the changed files are a GUI test.

## Other findings

- Every drag move calls `update()` on a full-viewport overlay (`ArrangerEditPreview.cpp:101`), and
  repainting the overlay repaints the track content under it, so a clip drag repaints the whole
  viewport on every mouse move. That is performance, not this finding, and is not changed here
  (the same note as cluster new-p16-285's cross-hair).
- `window.screenshot` renders with `QWidget::grab()`, a fresh render, so it cannot show
  backing-store artefacts such as trails; those need `QScreen::grabWindow`, as `probe-1-frames.log`
  uses. Worth knowing for anyone reproducing a paint artefact.
