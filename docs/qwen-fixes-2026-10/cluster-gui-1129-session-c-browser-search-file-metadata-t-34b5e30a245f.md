FIXED

# cluster gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f - the Browser Search rows clipped their controls in the panel's column

Branch `bugs/qwen-gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f`, base `34b5e30a2`.
Log folder `~/.config/kads/zene/state/runs/gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f.r1/logs`
(abbreviated `logs/` below).

## Verdict: REAL

`src/gui/BrowserSearchView.cpp` put the search field, the kind, source, category, tempo and key filters,
the two toggles and the eight action buttons into three fixed `QHBoxLayout` rows
(`top = new QHBoxLayout` at `HEAD:src/gui/BrowserSearchView.cpp:105`; `top->addWidget(m_probe)` at
`HEAD:src/gui/BrowserSearchView.cpp:146` - the line the finding names; the same shape in `buildTempoKeyRow`
and `buildActionRow`). A `QHBoxLayout` cannot wrap and has no overflow path, so the row's minimum width is
the sum of its controls and a narrower panel only clips it.

The panel is a side column and can never be wide enough: `include/DesignTokens.h:126` sets
`browserWidth = 280` and `src/gui/shell/Shell.cpp:210` gives the browser column that width, while
`src/gui/shell/Shell.cpp:205` floors it at 220 px. Widening it, as the sweep tried, cannot reach the row's
minimum.

Measured on the pre-fix code by the regression test (`logs/test-9-red-4b.log`), at the panel's own
280 px:

- `browserSearch` (the field) is **42 px wide** where its own minimum is 54 px - crushed to a sliver;
- `browserSearchMetadata` (the sweep's `c-browser-search-file-metadata-toggle`) is **41 px wide for a
  143 px caption** - exactly the "Search file m..." clipping the sweep saw, and its click lands nowhere;
- at 1200 px the field does not even fill the panel (its old `stretch` was shared with the clipped row).

## Fix

`src/gui/BrowserSearchView.cpp` only (no header, so no other target includes changed):

- a private `BrowserSearchRow` (`QLayout`, anonymous namespace, `src/gui/BrowserSearchView.cpp:101-265`)
  places its items left to right and starts a new row when the next one would pass the right edge. A
  unit - a caption with the control it names, or one control - moves to the next row as a whole, each
  control keeps its whole size (`sizeHint().expandedTo(minimumSize())`), and `hasHeightForWidth()` /
  `heightForWidth()` report the height the rows need, which the view's `QVBoxLayout` honours.
- the three rows use it: the filters (`browserSearchKind`, `browserSearchRoot`, the category facet,
  `browserSearchIndexed`, `browserSearchMetadata`), the tempo/key row ("Tempo" + its bound, "to" + its
  bound, the key filter) and the eight action buttons, each button on its own unit.
- the search field takes a line of its own (`addContentWidget(m_search)`), so it keeps the panel's whole
  width at every width instead of being crushed by the row beside it.
- nothing else changes: same widgets, parents, object names, accessible names, tooltips,
  `controlCommand` properties, signals and tab order; the old `addStretch(1)` markers are gone because
  the rows are left-aligned by construction (the stretch only ever padded the right end).

No control command added or changed, nothing on the audio thread (widget layout, constructed once on the
GUI thread), no saved data or undo path touched.

## Regression test

`tests/src/gui/BrowserSearchRowsTest.cpp` (new, registered in `tests/CMakeLists.txt:1415-1418` and
`tests/CMakeLists.txt:4352`, listed in `tests/all-sources.txt`), three slots:

1. `aNarrowPanelShowsEverySearchControl` - the real `BrowserSearchView`, chromeless as
   `BrowserPanel::addSource` holds it, laid out at the panel's own `tokens::size::browserWidth` (280 px)
   and at the shell's 220 px floor. Every control a person clicks (field, five filters, three tempo/key
   controls, eight buttons) must lie whole inside the view, be at least its `minimumSizeHint()` in both
   directions, and be the widget `childAt` its centre (nothing over it); and the metadata toggle must be
   on a row below the field.
2. `theMetadataToggleTakesAClickInANarrowPanel` - the same containment for the control the sweep named,
   then a real `QTest::mouseClick` that must toggle it (and toggle back).
3. `aWidePanelKeepsTheFiltersOnOneRow` - at 1200 px the field fills the panel's width and the five
   filters share one row, so the wide look is not lost.

Deterministic: fixed sizes, `QLayout::activate()` and one `QCoreApplication::processEvents()`; no timer,
sleep, wall clock or thread. The GUI application runs over a `QTemporaryDir` home
(`GuiTestApplication.h`), so nothing the runner owns is touched.

## Evidence: commands and exit codes (copied from `logs/`)

| Step | Command (from the worktree unless stated) | Result |
| --- | --- | --- |
| build RED (test only, pre-fix product) | `cmake --build build --target zene BrowserSearchRowsTest -j4 > logs/build-2-red.log 2>&1` | EXIT=0 |
| RED | `cd build/tests && ctest -R '^BrowserSearchRowsTest$' --output-on-failure > logs/test-1-red.log 2>&1` | **EXIT=8**, `browserSearch is crushed: 42x27 for a 54x27 minimum` |
| build GREEN | `cmake --build build --target zene BrowserSearchRowsTest -j4 > logs/build-5-green.log 2>&1` | EXIT=0 |
| GREEN | `cd build/tests && ctest -R '^BrowserSearchRowsTest$' --output-on-failure > logs/test-3-green.log 2>&1` | **EXIT=0**, 1/1 passed |
| GREEN, per slot | `cd build/tests && ./BrowserSearchRowsTest > logs/test-4-green-verbose.log 2>&1` | EXIT=0, `Totals: 5 passed, 0 failed, 0 skipped` |
| 4b: export the product patch | `git diff -- src/gui/BrowserSearchView.cpp > logs/fix.patch` | DIFF_EXIT=0, 282 lines |
| 4b: reverse the product only | `git apply -R logs/fix.patch` | **APPLY_R_EXIT=0** |
| 4b: rebuild without the fix | `cmake --build build --target zene BrowserSearchRowsTest -j4 > logs/build-10-red-4b.log 2>&1` | EXIT=0 |
| 4b: RED again | `cd build/tests && ctest -R '^BrowserSearchRowsTest$' --output-on-failure > logs/test-9-red-4b.log 2>&1` | **EXIT=8**, all three slots fail (see the measured numbers above) |
| 4b: re-apply | `git apply logs/fix.patch` | **APPLY_EXIT=0** |
| 4b: rebuild with the fix | `cmake --build build --target zene BrowserSearchRowsTest -j4 > logs/build-11-green-4b.log 2>&1` | EXIT=0 |
| 4b: GREEN again | `cd build/tests && ctest -R '^BrowserSearchRowsTest$' --output-on-failure > logs/test-10-green-4b.log 2>&1` | **EXIT=0**, 1/1 passed |
| browser family (same code) | build `logs/build-9-family.log` (EXIT=0), then `ctest -R '^(BrowserSearchRowsTest\|BrowserTempoKeyGuiTest\|BrowserProjectMediaTest\|BrowserCatalogTest\|BrowserTempoKeyTest\|AccessibilityWalkTest\|HelpAccessTest\|ControlBrowserCommandsTest\|ShellTest\|LibraryMenusTest)$' --output-on-failure > logs/test-8-family-final.log 2>&1` | **EXIT=0**, 10/10 passed |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | **EXIT=0**, 8/8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |

`LibraryMenusTest::theCategoryFilterSitsBesideKindAndSourceAndNarrowsBothQueryModes` pins the contract
that Kind, Where to look and Category are combos of one row, in that order; it failed while I first used
a container widget for the row (it looked for a sub-layout) and passes again unchanged with the private
sub-layout, which is why the fix is an `addContentLayout` row and not a container widget
(`logs/test-7-green.log`, EXIT=0).

## GUI evidence (the changed entry point, driven)

`tests/control-shell.py`'s harness (the same socket harness) started the real `build/zene` headless and
the driver `logs/browser-search-shot.py` drove it: `browser.remember_source` for arrange/mix/edit,
`window.set_view mix` then `arrange` (so the panel restores the Search source), `window.get_state`
(the browser panel is on show), `browser.query {"text": "kick", "limit": 5}`, then `window.screenshot`.

| Step | Command (from `<worktree>/tests`) | Result |
| --- | --- | --- |
| first attempt (toggled the panel off, no evidence) | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=$PWD python3 logs/browser-search-shot.py ../build/zene logs > logs/gui-harness-1.log 2>&1` | EXIT=1 - `window.toggle` hid an already visible panel; screenshot not used |
| harness run used | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=$PWD python3 logs/browser-search-shot.py ../build/zene logs > logs/gui-harness-2.log 2>&1` | **EXIT=0**, `PASS: gui-1129 browser search screenshot` |
| screenshot | `logs/browser-search-280px.png`, 1600x1000, `sha256 f11e41c564867e8fd85af7e3b511ab15414a6ad2caf3cc32c1f98638c456ed1b` | shows the Search source in its 280 px column: field full width, Any kind / Everywhere, Any category / Whole library, **Search file metadata whole**, Tempo Any to Any / Any key, and Back..Gallery all reachable |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` (APPLY_R_EXIT=0), rebuilt (`logs/build-10-red-4b.log`
  EXIT=0), `ctest -R '^BrowserSearchRowsTest$'` **EXIT=8** with three concrete failures
  (`logs/test-9-red-4b.log`). Restored: `git apply logs/fix.patch` (APPLY_EXIT=0), rebuilt
  (`logs/build-11-green-4b.log` EXIT=0), the same `ctest` **EXIT=0** (`logs/test-10-green-4b.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It sets fixed widget sizes,
  calls `QLayout::activate()` and `QCoreApplication::processEvents()` once, and reads geometry; no
  `QTest::qWait`, no timer, no thread, no file outside a `QTemporaryDir`. The seam is the layout itself:
  the panel width is the only input (`tokens::size::browserWidth`, 220, 1200).
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  non-wrapping `QHBoxLayout`; all three rows of the view are converted, not just the one the finding
  names (the same clipping hit the tempo/key row and the buttons - the sweep saw the button labels cut).
  Callers of the changed code: nothing outside `BrowserSearchView.cpp` (the class is file-private, the
  header is untouched), so no other target recompiled for it. Siblings checked: `BrowserSearchViewMedia.cpp`
  (Project Media's enable/disable and columns - no layout), `LibraryMenusTest`'s layout contract (passes
  unchanged), the accessibility walk (`AccessibilityWalkTest` EXIT=0), the shell (`ShellTest` EXIT=0) and
  the panel (`ControlBrowserCommandsTest`, `BrowserProjectMediaTest`, `BrowserTempoKeyGuiTest`,
  `BrowserCatalogTest`, `BrowserTempoKeyTest` all EXIT=0, `logs/test-8-family-final.log`).
- **No collateral damage.** Widgets, parents, object names, accessible names, tooltips, `controlCommand`
  properties, signals and creation order are unchanged, so saved data, projects and commands are
  untouched (no file format, model or command code in the diff). The only width limit is
  `BrowserSearchRow::minimumSize()` = the widest single unit (about 160 px for "Search file metadata"),
  which is below the shell's 220 px floor, so no legitimate panel width is rejected and the scroll/row
  behaviour is unchanged at any width where the old row also fit.
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is FIXED, so no code reference is needed;
  the pre-fix behaviour is in `logs/test-9-red-4b.log`.

## Other findings (not fixed here)

- `m_status`/`m_scanStatus` are single-line `QLabel`s: a long status ("Showing the first 500 of 1200
  results") still elides at 280 px. Pre-existing, outside this finding's control rows.
- The tempo spin boxes are wide for their content ("Tempo [Any      ]" with the ` BPM` suffix); they fit
  the column, so no control is clipped, but a narrower spin box would read better.
- `BrowserSearchRowsTest`'s teardown prints `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative
  sizes` from `GuiApplication` teardown; the same warning appears in the pre-existing GUI tests that use
  `guitest::startGui`, and the test still passes.
