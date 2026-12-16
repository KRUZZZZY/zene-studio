FIXED

# Cluster 5054 - DPI scaling can double-scale widget geometry

Verdict: FIXED (REAL). The finding is correct: `scaledPixels()` multiplied a
design size by the screen device-pixel ratio and the result was handed to
widget-geometry APIs, which already take device-independent (logical)
pixels. Qt then rendered the already-scaled size at the device pixel ratio
again, so every hard-coded size came out at factor-squared physical pixels.

## Evidence

- `include/DpiHelper.h:48-51` (before the fix) - `scaledPixels()` returned
  `lround(designPixels * displayScaleFactor())`, where
  `displayScaleFactor()` (`:41-45`) is `primaryScreen()->devicePixelRatio()`.
- Every caller feeds widget geometry, never a pixel buffer:
  - `src/gui/tracks/TrackView.cpp:153,330,388` - `setFixedHeight(std::max(scaledPixels(m_track->getHeight()), ...))`;
    `:318` spacer height, `:466,470,559` default-height comparisons,
    `:757` resize minimum, `:759` `m_track->setHeight(unscaledPixels(height() - spacer))`.
  - `src/gui/editors/TrackContainerView.cpp:702` - `totalHeightOfTracks()` sums `scaledPixels(track height)`.
  - `src/gui/widgets/ComboBox.cpp:57` - `setFixedHeight(scaledPixels(ComboBox::DEFAULT_HEIGHT))`.
  - `src/gui/editors/SongEditor.cpp:171` - ruler style-sheet `min-height: scaledPixels(32)px`.
  - `tests/src/gui/ArrangerTimelineTestParts1.h:420` - the ruler assertion used the same helper.
  No other caller exists (multi_grep over `src/`: the six files above).
- Qt contract (Qt 6.12 docs, `highdpi.html`, read this session): "creating a
  QWindow or QWidget, and setting its size to 200x200 covers 200x200 display
  pixels on a standard density display (with a device pixel ratio of 1.0),
  but covers 400x400 pixels on a high-density display (with a device pixel
  ratio of 2.0). This model applies to most units in higher-level Qt GUI,
  Widgets, and Quick APIs, including widget and item geometry". `QScreen::
  devicePixelRatio` (`qscreen.html`) is "the ratio between physical pixels
  and device-independent pixels ... Prefer using QWindow::devicePixelRatio()"
  - i.e. it converts logical to physical; it is not a widget-size multiplier.
- The one knob that would make the old code right - disabling Qt's own
  scaling - is absent: `src/core/main.cpp:711-714` enables
  `AA_EnableHighDpiScaling` on Qt 5 (always on in Qt 6), and the startup
  scale is applied as `QT_SCALE_FACTOR` (`src/core/Appearance.cpp:240-246`),
  which Qt folds into the device pixel ratio. So at 2x there is no mode in
  which the geometry was not double-scaled.
- Behaviour measured this session with a standalone harness against the
  unfixed header (`logs/dpi-run*.log`): at `QT_SCALE_FACTOR=2` offscreen,
  `devicePixelRatio=2.0`, `scaledPixels(20)=40`, and a widget given
  `setFixedHeight(scaledPixels(20))` reports height 40 logical px - i.e. it
  renders at 80 physical px for a 20 px design size. At 1.0 the same calls
  are identities, which is why the bug was invisible offscreen at 1x.
- The helper's intent comment (`DpiHelper.h:36-40`) stated the opposite of
  the Qt model ("hard-coded design sizes have to be scaled by this factor
  to follow the display scaling"); the commit that introduced it
  (`b90a0fa856`, "Fix hard-coded widget sizes not following display
  scaling") rests on that premise. The sibling that already does it right
  is `src/gui/embed.cpp:74-84`: the device pixel ratio scales an SVG into a
  `QImage` and is then attached with `pixmap.setDevicePixelRatio(...)` - the
  one place a physical pixel buffer genuinely needs the factor. The fix
  keeps `displayScaleFactor()` for exactly that use and removes the factor
  from the geometry helpers.

The fix (smallest at the cause, header only): `scaledPixels()` and
`unscaledPixels()` now return their argument unchanged, with the
logical-vs-physical contract written where every caller reads it. Every
call site above is therefore consistent without touching it: at any scale
the widget is laid out at its design size in logical pixels and the
compositor renders it at factor x design physical pixels. Model values
(track heights) were already stored in design units and converted back by
`unscaledPixels`, so project files are unchanged.

## Regression test

`tests/src/gui/DpiHelperTest.cpp` (new), registered in `tests/CMakeLists.txt`
with `QT_SCALE_FACTOR=2` (offscreen reports a 2.0 device pixel ratio with no
hardware), plus entries in `tests/fork-sources.txt` and
`tests/all-sources.txt` (both ending in a newline). Slots:
`scaledScreenIsReallyScaled` (the 2x premise itself),
`scaledPixelsKeepsLogicalSize`, `unscaledPixelsKeepsLogicalSize`,
`widgetGeometryStaysLogical` (a probe widget and a real `ComboBox`), and
`shippedWidgetsStayLogicalAt2x` (the real `GuiApplication`: ruler minimum
height 32, track-row height, `totalHeightOfTracks()`, and a
`window.screenshot` capture of the shell - triggered in the test itself
under `ZENE_EVIDENCE_DIR`, falling back to the window's `grab()` only when
offscreen names no active window). No sleeps or races: the screenshot slot
waits on QtTest's window-exposed sync, and every assertion reads geometry
the test itself just laid out.

RED (test + registration only, product header still unfixed) and the 4b
reversal both fail at the first geometry assertion:

```
cmake --build build --target DpiHelperTest -j4        # build-3-red.log, BUILD_EXIT=0
cd build/tests && ctest -R '^DpiHelperTest$' --output-on-failure
                                                      # test-1-red.log, TEST_EXIT=8
# FAIL! scaledPixelsKeepsLogicalSize() Actual (scaledPixels(20)): 40 Expected (20)
# FAIL! unscaledPixelsKeepsLogicalSize() Actual (unscaledPixels(20)): 10 Expected (20)
# FAIL! widgetGeometryStaysLogical() Actual (probe.height()): 40 Expected (20)

git diff --cached -- include/DpiHelper.h > .../logs/fix.patch   # DIFF_EXIT=0
git apply -R --cached .../logs/fix.patch                        # UNSTAGE_EXIT=0
git apply -R .../logs/fix.patch                                 # REVERSE_EXIT=0
cmake --build build --target DpiHelperTest -j4                  # build-13-red.log, BUILD_EXIT=0
cd build/tests && ctest -R '^DpiHelperTest$' --output-on-failure
                                                      # test-9-red.log, TEST_EXIT=8
# FAIL! scaledPixelsKeepsLogicalSize() ... (same)
# FAIL! shippedWidgetsStayLogicalAt2x() Actual (ruler->minimumHeight()): 64 Expected (32)
git apply .../logs/fix.patch                                    # APPLY_EXIT=0
cmake --build build --target DpiHelperTest -j4                  # build-14-green.log, BUILD_EXIT=0
cd build/tests && ctest -R '^DpiHelperTest$' --output-on-failure
                                                      # test-10-family.log, TEST_EXIT=0
```

GREEN family (the header is included widely, so the product and both
neighbouring suites rebuilt):

```
cmake --build build --target zene ArrangerTimelineTest AppearanceStartupTest -j4
                                                      # build-9-family.log, BUILD_EXIT=0
cd build/tests && ctest -R '^(DpiHelperTest|AppearanceStartupTest|ArrangerTimelineTest)$' --output-on-failure
                                                      # test-6-family.log, TEST_EXIT=0 (3/3 passed)
# direct run with the screenshot: Totals: 7 passed, 0 failed
# (test-11-direct-final.log, EXIT=0; "captured the shell with
#  window.screenshot window=active")
```

Screenshot evidence (fixed tree, 2x): `logs/evidence-final/dpi-helper-shell.png`
- the shell with the arranger ruler and one instrument track row at their
logical heights. No unfixed screenshot is claimed: the unfixed run fails at
the ruler assertion before capture (`test-9b-unfixed-shot.log`, EXIT=1, no
PNG written - deliberately left that way rather than reorder the assertion
to capture a wrong picture).

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/5054.r1/logs`)

| # | command | log | EXIT |
|---|---|---|---|
| 1 | harness build + runs at QT_SCALE_FACTOR unset/2/1.5/1.25 | `dpi-build.log`, `dpi-run*.log` | build 0; runs printed dpr/scaled values above |
| 2 | `cmake --build build --target AppearanceStartupTest -j4` | `build-2.log` | 0 |
| 3 | `cmake --build build --target DpiHelperTest -j4` (RED, after `lmms::` fix) | `build-4-red.log` | 0 |
| 4 | `ctest -R '^DpiHelperTest$'` RED | `test-1-red.log` | 8 |
| 5 | `ctest -R '^(DpiHelperTest\|AppearanceStartupTest\|ArrangerTimelineTest)$'` first GREEN attempt | `test-2-green.log` | 8 (test segfaulted constructing `ComboBox` without `Engine::init`; fixed by booting the real `GuiApplication`) |
| 6 | `ctest -R '^DpiHelperTest$'` GREEN (direct binary) | `test-3b-direct.log` | 0, 6/6 |
| 7 | 4b first cycle: `git diff > fix.patch`, `git apply -R`, rebuild, ctest, `git apply`, rebuild, ctest | `build-7-red4b.log`, `test-4-red4b.log`, `build-8-green4b.log`, `test-5-green4b.log` | 0 / 8 / 0 / 0 |
| 8 | `cmake --build build --target zene ArrangerTimelineTest AppearanceStartupTest -j4` | `build-9-family.log` | 0 |
| 9 | family ctest | `test-6-family.log` | 0, 3/3 |
| 10 | expanded test build (two compile fixes: `qEnvironmentVariable` const char*, `QPixmap::save` format) | `build-10-expanded.log`, `build-11-expanded.log` | 2, then 0 |
| 11 | direct run with screenshot (grab fallback) | `test-7-direct-fixed.log`, `evidence-fixed/` | 0, 7/7 |
| 12 | direct run with screenshot (window.screenshot) | `test-8-direct-fixed.log`, `evidence-fixed2/` | 0, 7/7 |
| 13 | 4b second cycle (expanded test): diff/apply -R/build/ctest | `build-13-red.log`, `test-9-red.log` | 0 / 8 |
| 14 | `git apply fix.patch`, rebuild incl. `zene` | `build-14-green.log` | 0 |
| 15 | family ctest, direct screenshot run | `test-10-family.log`, `test-11-direct-final.log` | 0, 0 (7/7) |
| 16 | `python3 .../feature_check.py <worktree>` | `gates-1.log` | 0 - 8/8 PASS |
| 17 | `python3 .../submit_check.py <worktree> 5054` | `submit-1.log` | see Self-check |

## Self-check

- **Regression test fails without the fix and passes with it.** RED
  `test-1-red.log` EXIT=8 and the 4b reversal `test-9-red.log` EXIT=8
  (`scaledPixels(20)` returns 40 at the test's 2x display; the shipped ruler
  reports a 64 px minimum). Restored: `test-10-family.log` EXIT=0, and the
  direct run `test-11-direct-final.log` EXIT=0 with `Totals: 7 passed`.
- **Deterministic: no wall-clock timing, sleeps or races.** The scale is
  injected by `QT_SCALE_FACTOR=2` at process start (ctest ENVIRONMENT in
  `tests/CMakeLists.txt`), not by a clock; geometry is read synchronously
  after layout; the only waits are QtTest's window-exposed sync and a 50 ms
  drain of the shell's own singleShot pass, neither of which any assertion
  depends on for its value.
- **Fix at the cause, complete.** The cause is the helper's contract; the
  fix is in `include/DpiHelper.h` only. Every caller was enumerated
  (multi_grep `scaledPixels|unscaledPixels|displayScaleFactor` over `src/`):
  TrackView (9 sites), TrackContainerView, ComboBox, SongEditor - all feed
  widget geometry, so all become correct through the one seam; the
  pixel-buffer sibling (`src/gui/embed.cpp:74-84`) never used the helper and
  is untouched. `displayScaleFactor()` is kept for genuine physical-pixel
  uses.
- **No collateral damage.** Model/track heights are unchanged (design units
  in, design units out - the round trip is now the identity instead of
  scale-then-unscale, so saved projects load identically); at 1x every call
  is byte-identical to before. The `ArrangerTimelineTest` family (3/3,
  `test-6-family.log` / `test-10-family.log`) and the `zene` binary build
  pass. No limit, check or gate was added or weakened.
- **Realtime/undo/commands.** Nothing on the audio thread changed: the
  helper is GUI-thread header code, now simpler (no screen query on the
  multiply path). No control command was added; no undo path touched.
- **Registration and gates.** New test file registered this commit in
  `tests/fork-sources.txt`, `tests/all-sources.txt` (both newline-terminated)
  and `tests/CMakeLists.txt`; `feature_check.py` (`gates-1.log`) EXIT=0,
  8/8 PASS including fork-sources and all-sources-reproduce.
- **GUI evidence.** `logs/evidence-final/dpi-helper-shell.png` was captured
  by the regression test itself through the product's `window.screenshot`
  command (`test-11-direct-final.log`: "captured the shell with
  window.screenshot window=active"), showing the arranger ruler and the
  instrument track row at logical heights under the 2x test display. The
  earlier grab()-fallback captures (`evidence-fixed/`, `evidence-fixed2/`)
  are superseded and not claimed.

## Other findings

- The standalone-harness first build aborted (SIGABRT) because it linked
  `QGuiApplication` where `QApplication` was required for `QWidget`;
  corrected and re-run (`logs/dpi-build.log`). Harness artefact, not product.
- A first custom GUI-driver binary picked up QTest's `main` from the linked
  test objects and its hand-rolled relink fought the object list
  (`logs/dpi-gui-*.txt`); abandoned in favour of driving the real shell from
  the regression test itself, which is the stronger proof anyway.
- `docs/specs/AGENT-SURFACE-INVENTORY.md:411` still lists a planned
  `lmms.settings.setDpiScale(factor)` command next to `include/DpiHelper.h:48`
  - a docs/spec note outside this cluster, left untouched.
- `include/DpiHelper.h` has 0.00 coverage in `tests/coverage-baseline.tsv`
  (7 lines); the new test exercises 6 of 7 (the no-screen branch of
  `displayScaleFactor()` is unreachable with a display present). Baseline
  ratchet left as-is - not this cluster's to re-anchor.
