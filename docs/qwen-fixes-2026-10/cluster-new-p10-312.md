FIXED

# Cluster new-p10-312: long patterns overflow preview arithmetic

## Finding

`src/gui/clips/PatternClipView.cpp` (historical line 177): the repetition
count adds two to an `int` quotient, and note positions are multiplied by
pixels per bar in signed integer arithmetic, so sufficiently long clips or
notes overflow (undefined behaviour / notes drawn in the wrong place).

## Evidence (pre-fix code, this branch before the fix)

- `PatternClipView.cpp:119-122`: `pixelsPerPattern` converted
  `bar_t * pixelsPerBar()` (float) to `int`, `ticksPerPattern` multiplied two
  `int32` values (`bar_t` × `tick_t`, `include/LmmsTypes.h:34-35`) in
  `tick_t`, and the offset pixel value was a float-to-`int` cast modulo the
  int pattern width.
- `PatternClipView.cpp:182-183`: `fullRepetitions + 1 + 1` in `int`. With a
  1-tick MIDI clip inside an INT_MAX-tick pattern clip the quotient is
  INT_MAX and the additions overflow.
- `PatternClipView.cpp:186-187`: `(note->pos().getTicks() + offsetTicks) *
  pixelsPerBar() / TimePos::ticksPerBar()` — the tick sum overflows `int32`
  before the multiplication.
- `PatternClipView.cpp:198,212`: repetition and bar-line steps computed
  `i * pixelsPerPattern` / `x += pixelsPerPattern` in `int`.

Measured on the unfixed build: a pattern clip of INT_MAX ticks over a
1-tick MIDI clip (an earlier draft of the regression) took 40.9 s wall /
40.0 s user for one paint (baseline single test in the same binary: 2.5 s),
because the repetition loop paints ~2^31 off-screen rectangles; the final
pixels happened to be correct, so that draft could not be the regression —
the note-position draft below fails by pixel instead. Logs:
`test-2-red-singleA.log`, `test-3-single-baseline.log`.

## Fix (src/gui/clips/PatternClipView.cpp only)

All preview arithmetic now runs in clamped `int64` through small helpers in
an anonymous namespace at `PatternClipView.cpp:49-125`
(`kMaxPreviewCoord` 4e18 at :58, `ticksToPreviewPixels` at :89,
`visibleRepetitions` at :106):

- Pattern bars / ticks / pixels per pattern are computed in `int64`
  (`:199-205`); the start offset is taken modulo the wide tick count and
  converted through a checked double-to-int64 helper (`:206-211`).
- The repetition quotient is `int64` (`:275-278`, zero-length guard from
  new-p10-311 preserved: a zero-length MIDI clip has no full repetitions).
- Each note's left edge is the wide tick sum times pixels-per-bar over
  ticks-per-bar, clamped, never cast from an out-of-range float (`:280-284`).
- Only repetitions whose rectangle intersects the widget are painted:
  `visibleRepetitions` intersects the original index range [-1,
  fullRepetitions] with the on-screen range (floor/ceil division), so the
  paint loop is bounded by the widget width instead of the clip length
  (`:292-306`). The degenerate step ≤ 0 case draws at most one repetition.
- The bar-line loop steps in `int64` and stops before the step would pass
  the widget (`:314-326`).

For ordinary lengths the truncations are the same as before (the existing
4 px/bar offset test, the zero-length test and the empty-store test in the
same binary all still pass). No header changed, so no other target needed
rebuilding beyond `zene` and the test target, both rebuilt.

## Regression test

`ArrangerTimelineTest::aHugePatternNotePositionStillPreviewsItsNote`
(declaration `tests/src/gui/ArrangerTimelineTest.cpp:294-297`, body
`tests/src/gui/ArrangerTimelineTestParts2.h:129-213`):

- zoom requested 64 px/bar (the editor's zoom step lands on 63; the expected
  pixel is computed from `m_editor->pixelsPerBar()` at runtime, :197);
- a note at tick 384 (Note arguments are length, pos: `Note(TimePos(36),
  TimePos(384), …)`) in a MIDI clip and an outer pattern clip of
  2147483328 ticks (11184809 bars, leaving room for `lengthOfPattern`'s
  round-up to a whole bar);
- renders the real `PatternClipView` (fixed to 256×40) off-screen. The
  pattern length plus the note's 384 ticks takes the old int32
  note-plus-offset sum past INT_MAX; correctly, the previous-bar repetition
  lands at pixel 126. Unfixed, the wrapped sum paints it off-screen and the
  scan finds no note pixel (-1).

Deterministic: no timers, sleeps, threads or wall-clock reads. Inputs are
the injected zoom, note position/length, clip lengths and fixed widget
size; the pixel scan is a fixed loop.

The test also carries env-gated proof pictures (off by default, the
gui-1201 pattern): with `NEW_P10_312_PROOF_PNG` set it saves the clip
view's own grab and a `window.screenshot` of the main window. Both were
opened this session: the clip grab shows the orange pattern clip with its
single magenta note at centre; the window screenshot shows the same note
inside the Pattern 0 clip in the arranger.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-312.r1/logs/`.
ctest commands were run from `build/tests`.

RED (test added, product unfixed):

| Command | EXIT | Result |
| --- | --- | --- |
| `cmake --build build --target ArrangerTimelineTest -j4 > build-6-red.log 2>&1` | 0 | built |
| `./ArrangerTimelineTest aHugePatternNotePositionStillPreviewsItsNote > test-6-red-singleB.log 2>&1` | 1 | FAIL: `notePixelX = -1`, expected 126 |
| `ctest -R '^ArrangerTimelineTest$' --output-on-failure > test-7-red-full.log 2>&1` | 8 | only the new test FAILED; the rest of the family passed |

GREEN (fix applied):

| Command | EXIT | Result |
| --- | --- | --- |
| `cmake --build build --target zene ArrangerTimelineTest -j4 > build-7-green.log 2>&1` | 0 | built |
| `./ArrangerTimelineTest aHugePatternNotePositionStillPreviewsItsNote > test-8-green-singleB.log 2>&1` | 0 | PASS |
| `ctest -R '^ArrangerTimelineTest$' --output-on-failure > test-9-green-full.log 2>&1` | 0 | 1/1 passed |
| `ctest -R '^ArrangerTimelineTest$' -V > test-10-green-verbose.log 2>&1` | 0 | `Totals: 54 passed, 0 failed` (incl. the p10-310 offset, p10-311 zero-length and empty-store previews) |
| `NEW_P10_312_PROOF_PNG=…/logs/proof-312 ./ArrangerTimelineTest aHugePatternNotePositionStillPreviewsItsNote > test-11-screenshot.log 2>&1` | 0 | wrote `proof-312-clip.png` and `proof-312-window.png` (window.screenshot of the main window) |

Proof the test catches the bug (4b) — product patch reversed, then restored:

| Command | EXIT | Result |
| --- | --- | --- |
| `git diff -- src/gui/clips/PatternClipView.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix removed (one pre-existing whitespace warning) |
| `cmake --build build --target ArrangerTimelineTest -j4 > build-8-unfixed.log 2>&1` | 0 | built unfixed |
| `./ArrangerTimelineTest aHugePatternNotePositionStillPreviewsItsNote > test-12-unfixed-red.log 2>&1` | 1 | FAIL again: `notePixelX = -1`, expected 126 |
| `git apply logs/fix.patch` | 0 | fix restored |
| `cmake --build build --target zene ArrangerTimelineTest -j4 > build-9-refixed.log 2>&1` | 0 | built fixed |
| `./ArrangerTimelineTest aHugePatternNotePositionStillPreviewsItsNote > test-13-refixed-green.log 2>&1` | 0 | PASS |

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1-feature-check.log 2>&1` — **EXIT=0**, all eight checks PASS (`RESULT: PASS`), including complexity and file-length (no new item in the changed files).

## Files changed

- `src/gui/clips/PatternClipView.cpp` — wide/clamped preview arithmetic, visible-repetition painting.
- `tests/src/gui/ArrangerTimelineTest.cpp` — regression slot declaration.
- `tests/src/gui/ArrangerTimelineTestParts2.h` — regression slot.
- `tests/upstream-modifications.txt` — two registration lines (product + test), tab-separated, file still ends with a newline.
- `docs/qwen-fixes-2026-10/cluster-new-p10-312.md` — this report.

## Self-check

- **Regression fails with the product change reverted and passes with it.**
  Reverted: `test-12-unfixed-red.log` EXIT=1 (`notePixelX = -1` vs 126) and
  full-family `test-7-red-full.log` EXIT=8 (only the new test failed).
  Restored: `test-13-refixed-green.log` EXIT=0, full family
  `test-10-green-verbose.log` EXIT=0 with `Totals: 54 passed, 0 failed`.
- **Deterministic, no wall-clock timing, sleeps or races.** The test sets
  the zoom, note (tick 384), both clip lengths (2147483328 ticks) and the
  fixed view size, renders once, and scans a fixed pixel loop; the expected
  x is computed from the editor's actual pixels-per-bar at runtime
  (`ArrangerTimelineTestParts2.h:197`). No timers or threads.
- **Fix at the cause and complete; every caller/sibling checked.** The only
  product file is the one named in the finding. Inside its `paintEvent`
  every arithmetic sibling was converted together: pattern ticks/pixels
  (`:203-205`), offset modulo and its sub-2px adjustment (`:206-215`),
  repetition quotient (`:275-278`), note tick sum and pixel product
  (`:280-284`), repetition stepping (`:292-306`, bounded to repetitions
  intersecting the widget) and the bar-line stepping loop (`:314-326`).
  The float spacings are bounded by the widget height and the editor zoom
  range (4–400 px/bar) and were left alone. The zoom-multiplied view width
  in `ClipView::updateLength` and the bar round-up inside
  `PatternStore::lengthOfPattern` are different files/functions and are
  listed under Other findings, not changed here.
- **No collateral damage.** No model, load or save code changed; old
  projects load and paint as before (normal lengths truncate identically —
  the p10-310 (4 px/bar), p10-311 (zero-length) and empty-store previews in
  the same binary pass). The only new limits clamp coordinates at 4e18
  (far past any widget) and intersect repetitions with the original
  [-1, fullRepetitions] range, so no repetition that was visible before is
  dropped; off-screen rectangles painted nothing visible before either.
- **Verdict evidence.** FIXED, not ALREADY-FIXED/FALSE-POSITIVE: the
  unfixed code at the lines cited under Evidence reproduces the defect in
  this session's RED runs (`notePixelX = -1` where 126 is expected), and
  the same test passes with the fix restored (4b table above).
- **Realtime / undo / commands.** `paintEvent` runs on the GUI thread; the
  helpers are pure arithmetic (no allocation, lock, log, signal or I/O
  added — paint actually issues fewer `fillRect` calls). No undoable model
  change and no control command was added or touched.

## Other findings

- `ClipView::updateLength` (`src/gui/clips/ClipView.cpp:335`) converts
  `length * pixelsPerBar / ticksPerBar` to `int` for the view width; at
  INT_MAX ticks and high zoom that conversion overflows the same way (the
  test logs show Qt clamping the resulting width). Shared by all clip
  views; outside this finding's file, not changed here.
- `TimePos::nextFullBar` (`include/TimePos.h:93`) adds a bar of ticks in
  `tick_t` before dividing, so a clip length within one bar of INT_MAX
  overflows inside `PatternStore::lengthOfPattern`. The regression
  deliberately uses a length that leaves room; fixing the round-up belongs
  to that function, not to the preview.
