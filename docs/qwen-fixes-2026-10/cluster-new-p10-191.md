FIXED

# Cluster new-p10-191: a legacy LED checkbox caption is clipped when the theme's LED artwork is short

This report supersedes the round-1 FALSE-POSITIVE in this file. Round 1 measured the bundled artwork
only. The review is right: the theme directory is the user's, so `led_off` can be shorter than the
caption font, and then the legacy widget was sized - and painted - to the artwork's height.

## Cause (evidence)

- `src/gui/modals/SetupDialog.cpp:901` writes `paths/theme` from the setup dialog's theme directory;
  `src/gui/GuiApplication.cpp:148` puts that directory first on the `artwork` search path, so
  `embed::getIconPixmap("led_off")` (`src/gui/widgets/LedCheckBox.cpp:96`) returns the theme's image.
- Before this commit, `LedCheckBox::onTextUpdated()` took the legacy height from that image alone
  (`int const height = m_legacyMode ? m_ledOffPixmap.height() : ...`), and `paintLegacy()` drew the
  caption in `QRect(m_ledOffPixmap.width() + 3, 0, width(), m_ledOffPixmap.height())`. With 16 x 4
  artwork and the 12 px caption line (`tokens::TextRole::Caption`) the caption was cut to 4 px.
- Measured in the running app (`shot-before-fix.png`): the "Rate enabled" caption of a Bitcrush card
  showed 4 ink rows out of the 10 it needs.

## Fix

`src/gui/widgets/LedCheckBox.cpp` only:

1. `onTextUpdated()`: legacy height is `std::max(artwork height, QFontMetrics(tokens::font(TextRole::Caption)).height())`.
2. `paintLegacy()`: the indicator keeps the artwork's size and is centred vertically in the box, and
   the caption is drawn in `QRect(ledW + 3, 0, width(), height())` - the same height the box got.

Callers and siblings checked:

- Every caller (`plugins/*ControlDialog`, `DeviceCard.cpp:122`, `tests/reference/*`) gets its height
  from this one `setFixedSize()`; there is no second sizing path, and non-legacy callers keep the
  untouched `qMax(m_ledOffPixmap.height(), fm.height())` branch.
- With the shipped 16 x 14 artwork (both themes) `std::max` picks the artwork, so the box stays 14 px
  and no layout moves. Only shorter user artwork grows the box, which is the bug being fixed.
- No audio-thread, undo or control-command change: this is `paintEvent` code, nothing runs per period.

## Regression test

`tests/src/gui/LedCheckBoxLegacyCaptionTest.cpp` (new; registered in `tests/CMakeLists.txt` and
`tests/all-sources.txt`). It writes a 16 x 4 `led_off.png`/`led_green.png` into a `QTemporaryDir`,
puts that directory on the `artwork` search path (inserted first, so its artwork is the one loaded -
the loader reads the first match), clears the pixmap cache and starts the engine, then:

| Case | Path it covers |
| --- | --- |
| `theThemeArtworkIsTheOneLoaded` | fixture identity: the loaded `led_off` is the short one, and the caption font is taller than it |
| `aShortLedStillLeavesRoomForTheCaption` | failure path: the box holds the caption's line |
| `aShortLedDoesNotClipTheCaption` | the paint path: ink rows of the widget match the caption drawn with room |

Normal path (artwork taller than the caption line) is the `std::max` branch that keeps 14 px; it is
unchanged by construction and is what every shipped theme hits. No resource exhaustion or
reconfiguration path applies (the pixmap is re-read per widget; the test restores the search path in
`cleanupTestCase`). The test uses Qt 5 and Qt 6 API only (`QFontMetrics::horizontalAdvance`,
`QWidget::grab`), and no skip, no sleep and no timing.

## RED, GREEN and 4b (this session, logs in the .r2 log folder)

- 4b (the RED run is the same test with the product change reversed): `git diff -- src/gui/widgets/LedCheckBox.cpp > $L/fix.patch` -> `PATCH_EXIT=0`;
  `git apply -R $L/fix.patch` -> `REVERSE_EXIT=0`;
  `cmake --build build --target LedCheckBoxLegacyCaptionTest -j4` -> `BUILD_RED_EXIT=0`;
  `cd build/tests && ./LedCheckBoxLegacyCaptionTest` -> **`TEST_RED_EXIT=2`** (`test-4-red-4b.log`:
  "the legacy box is 4 px for a 12 px caption line"; "Actual (painted): 4, Expected: 10").
- Restore: `git apply $L/fix.patch` -> `APPLY_EXIT=0`;
  `cmake --build build --target LedCheckBoxLegacyCaptionTest -j4` -> `BUILD_GREEN_EXIT=0`;
  `./LedCheckBoxLegacyCaptionTest` -> **`TEST_GREEN_EXIT=0`**, 5 passed, 0 skipped (`test-5-green-4b.log`).
- Family: `cd build/tests && ctest -R LedCheckBox --output-on-failure` -> **`CTEST_LED_EXIT=0`**,
  "100% tests passed out of 1" (`test-7-ledctest.log`). A wider `ctest -R "LedCheckBox|Device"`
  (`test-6-family.log`) returns 8 because 20 of those 25 tests are `***Not Run`: their binaries are
  not built in this tree (`ls build/tests/DevicePanelTest` -> "No such file or directory"). The five
  that exist pass.
- `cmake --build build --target zene -j4` -> `BUILD_ZENE_EXIT=0` (`build-7-zene-green.log`).

## GUI harness (the changed entry point, in use)

`python3 $L/control-led-checkbox-theme.py <worktree>/build/zene $L/theme-short-led $L/shot-after-fix.png`
-> **`GUI_EXIT=0`** (`gui-2-after.log`, last line "PASS: legacy LED checkbox theme driver (every check
held)"). The driver starts this build's `zene` over a throwaway home whose `paths/theme` is a copy of
the default theme with 16 x 4 LED artwork - the value SetupDialog's theme picker writes and
GuiApplication reads - loads Bitcrush (two `BoolModel` parameters, each a legacy `LedCheckBox` in
`DeviceCard.cpp:122`), selects the track so the Devices panel draws the card, and captures
`window.screenshot`.

- `shot-after-fix.png` (1600 x 1000, sha256
  `0eb86136d5e3350489dd83d0f1d3e1e281c77cca8607d9d1d953274641724a8d`): "Rate enabled" and
  "Depth enabled" are whole - 10 ink rows (y 877-886) in x 270-440.
- `shot-before-fix.png` (same driver, unfixed binary, sha256
  `df31d225b554871b10a11a4fd9e21f29e0e1e9618dbbae03e5c7694e228aecd6`): the same captions show
  4 ink rows (y 875-878). Crops `crop-after-strip.png` / `crop-before-strip.png` were opened and
  checked before this was written.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` ->
**`GATE_EXIT=0`**, `RESULT: PASS` (`gate-2.log`): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity
PASS (no new item in your files), file-length PASS (no new item in your files).

## Self-check

- **Round-1 review, "the measurements cover the bundled artwork, not a user theme":** answered above -
  the regression test and the harness theme both use 16 x 4 artwork supplied through the `artwork`
  search path, the same path `GuiApplication.cpp:148` installs from `paths/theme`
  (`SetupDialog.cpp:901`).
- **Round-1 review, "the probe did not drive the application theme-selection workflow":** the harness
  now starts the real `zene` with that theme and drives track/plugin/panel selection through the
  control socket; the screenshot shows the effect card it drew.
- **Round-1 review, "no product-change reversal or regression test available":** the 4b cycle above
  records both directions with exit codes (2 then 0).
- **Round-1 review, "impact of a taller box on fixed-position callers unverified":** with the shipped
  16 x 14 artwork the height expression still yields 14, so no caller moves; the only geometry change
  is for artwork shorter than 12 px, which is the defect. Callers that position by hand do so through
  layouts created around that same height.
- **Test proves the bug:** the test fails with the product change reversed (exit 2) and passes with it
  (exit 0), same binary path, same command.
- **ASK "the regression test fails with the product change reverted and passes with it":** yes -
  `TEST_RED_EXIT=2` with `git apply -R $L/fix.patch` in place (`test-4-red-4b.log`), `TEST_GREEN_EXIT=0`
  after `git apply $L/fix.patch` (`test-5-green-4b.log`), both re-built first
  (`build-5-red.log`, `build-6-green-4b.log`, both `EXIT=0`).
- **ASK "the test is deterministic":** it injects the artwork instead of waiting for anything - the seam
  is Qt's `artwork` search path (`QDir::addSearchPath("artwork", <QTemporaryDir>)` plus
  `QPixmapCache::clear()`), filled with a fixed 16 x 4 PNG written by the test, and `Engine::init(true)`
  for the models. No timer, no sleep, no thread, no file in the source tree, no wall-clock value; the
  only measurement is ink-row counting on `QWidget::grab()` output.
- **ASK "the fix is at the cause and complete":** both halves of the cause are fixed - the size
  (`onTextUpdated()`) and the paint rect (`paintLegacy()`), so a box that is tall enough is also
  painted in. The callers list above is exhaustive for this widget (`LedCheckBox::onTextUpdated()` is
  the only sizing site; `paintLegacy()`/`paintNonLegacy()` are the only paint sites), and the
  non-legacy branch is untouched.
- **ASK "no collateral damage":** no project file, save format or serialisation is touched, so old
  projects load exactly as before. No limit or check was added. The only behaviour that changes is a
  legacy box whose theme artwork is shorter than the 12 px caption line, which previously clipped; for
  the shipped 16 x 14 artwork the height is still 14 px and every layout stays where it was.
- **ASK "ALREADY-FIXED or FALSE-POSITIVE evidence":** not applicable - the verdict is FIXED on this
  branch by commit `4a2b558735`, and the round-1 FALSE-POSITIVE is retracted above with the code that
  contradicts it (`SetupDialog.cpp:901`, `GuiApplication.cpp:148`).
- **No weakened check, no skip:** the new test contains no `QSKIP`/`QEXPECT_FAIL`/`GTEST_SKIP`, and its
  QTest totals read "5 passed, 0 failed, 0 skipped".
- **Registration:** new product file `tests/src/gui/LedCheckBoxLegacyCaptionTest.cpp` is in
  `tests/all-sources.txt` and `tests/CMakeLists.txt`; no inherited file is modified, so
  `tests/upstream-modifications.txt` needs no entry; `all-sources-reproduce` PASS.

## Other findings

- `LedCheckBox` legacy boxes are 14 px tall with the shipped artwork, against the 24 px
  `size::target` used elsewhere in the shell; not changed here.
- The width expression's `std::max(..., QFontMetrics(tokens::font(TextRole::Caption)).horizontalAdvance(text()))`
  is a no-op for the bundled text sizes (the caption token is the smaller font); left as it is.
- Widgets built without a `GuiApplication` get a 1 x 1 `led_off` pixmap, so tests that do not call
  `Engine::init` cannot exercise this sizing; noted, not changed.
