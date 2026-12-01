FIXED

# cluster gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f - the Browser Search rows clipped their controls in the panel's column

Branch `bugs/qwen-gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f`, base `34b5e30a2`.
Log folder `~/.config/kads/zene/state/runs/gui-1129-session-c-browser-search-file-metadata-t-34b5e30a245f.r1/logs`
(abbreviated `logs/` below).

## Verdict: REAL

At the base commit `src/gui/BrowserSearchView.cpp` put the search field, the kind, source, category,
tempo and key filters, the two toggles and the eight action buttons into three fixed `QHBoxLayout` rows
(`HEAD:src/gui/BrowserSearchView.cpp:105` `auto* top = new QHBoxLayout;`, and
`HEAD:src/gui/BrowserSearchView.cpp:146` `top->addWidget(m_probe);` - the line the finding names; the same
shape in `buildTempoKeyRow` and `buildActionRow`). A `QHBoxLayout` cannot wrap and has no overflow path,
so the row's minimum width is the sum of its controls and a narrower panel can only clip it.

The panel is a side column and cannot be widened to that row: `include/DesignTokens.h:126` sets
`browserWidth = 280` and `src/gui/shell/Shell.cpp:210` gives the browser column that width, while
`src/gui/shell/Shell.cpp:205` floors it at 220 px. Widening it, as the sweep tried, never reaches the
row's minimum.

Measured on the pre-fix code by the regression test (`logs/test-13-red-4b-final.log`), at the panel's own
280 px:

- `browserSearch` (the field) is **42 px wide** where its own minimum is 54 px - crushed to a sliver;
- `browserSearchMetadata` (the sweep's `c-browser-search-file-metadata-toggle`) is **41 px wide for a
  143 px caption** - exactly the "Search file m..." clipping the sweep saw, and its click lands nowhere;
- at 1200 px the field does not even fill the panel (its old `stretch` was shared with the clipped row).

## Fix

Two new product files plus the view (`src/gui/CMakeLists.txt:272` registers the new source):

- `include/BrowserSearchRow.h:43` / `src/gui/BrowserSearchRow.cpp`: `BrowserSearchRow`, a `QLayout` that
  places its items left to right and starts a new row when the next one would pass the right edge. A
  unit - a caption with the control it names, or one control - moves to the next row as a whole, each
  control keeps its whole size (`sizeHint().expandedTo(minimumSize())`), and `hasHeightForWidth()` /
  `heightForWidth()` report the height the rows need, which the view's `QVBoxLayout` honours. It is the
  same shape as the accepted `MixerModeBarLayout`, but with the browser's own units and minimum (the
  mixer's class is mixer-specific and widget-parented, so it cannot be a sub-layout here).
- `src/gui/BrowserSearchView.cpp:104,146-152` (filters), `buildTempoKeyRow`, `buildActionRow`: the three
  rows are `BrowserSearchRow`s - kind, source, category, the two toggles, "Tempo"+its bound, "to"+its
  bound, the key filter, and each action button, every one on its own unit.
- the search field takes a line of its own (`addContentWidget(m_search)`), so it keeps the panel's whole
  width at every width instead of being crushed against the row beside it.
- nothing else changes: same widgets, parents, object names, accessible names, tooltips,
  `controlCommand` properties, signals and creation order; the old `addStretch(1)` markers are gone
  because the rows are left-aligned by construction (the stretch only padded the right end).

No control command added or changed, nothing on the audio thread (widget layout, built once on the GUI
thread), no saved data, model or undo path touched.

## Regression test

`tests/src/gui/BrowserSearchRowsTest.cpp` (new; registered `tests/CMakeLists.txt:1415-1418` and
`tests/CMakeLists.txt:4352`; listed in `tests/all-sources.txt`), three slots:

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
| 4b: export the final product patch vs the base | `git diff 34b5e30a2 -- include/BrowserSearchRow.h src/gui/BrowserSearchRow.cpp src/gui/BrowserSearchView.cpp src/gui/CMakeLists.txt > logs/fix.patch` | DIFF_EXIT=0, 380 lines |
| 4b: reverse the product only | `git apply -R logs/fix.patch` | **APPLY_R_EXIT=0** (worktree back to `auto* top = new QHBoxLayout;`) |
| 4b: rebuild without the fix | `cmake --build build --target BrowserSearchRowsTest -j4 > logs/build-14-red-4b-final.log 2>&1` | EXIT=0 (`BrowserSearchView.cpp` recompiled) |
| 4b: RED | `cd build/tests && ctest -R '^BrowserSearchRowsTest$' --output-on-failure > logs/test-13-red-4b-final.log 2>&1` | **EXIT=8**, `Totals: 2 passed, 3 failed`; `browserSearch is crushed: 42x27 for a 54x27 minimum`, `browserSearchMetadata is crushed: 41x18 for a 143x18 minimum`, `the search field does not fill the panel` |
| 4b: re-apply | `git apply logs/fix.patch` | **APPLY_EXIT=0** |
| 4b: rebuild with the fix | `cmake --build build --target zene BrowserSearchRowsTest ... (ten targets) -j4 > logs/build-15-green-4b-final.log 2>&1` | EXIT=0 |
| 4b: GREEN + family | `cd build/tests && ctest -R '^(BrowserSearchRowsTest\|BrowserTempoKeyGuiTest\|BrowserProjectMediaTest\|BrowserCatalogTest\|BrowserTempoKeyTest\|AccessibilityWalkTest\|HelpAccessTest\|ControlBrowserCommandsTest\|ShellTest\|LibraryMenusTest)$' --output-on-failure > logs/test-14-family-final2.log 2>&1` | **EXIT=0**, 10/10 passed |
| GREEN, per slot (same code, earlier extraction) | `cd build/tests && ./BrowserSearchRowsTest > logs/test-4-green-verbose.log 2>&1` | EXIT=0, `Totals: 5 passed, 0 failed, 0 skipped` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1` | **EXIT=0**, 8/8 rows PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`) |

`LibraryMenusTest::theCategoryFilterSitsBesideKindAndSourceAndNarrowsBothQueryModes` pins the contract
that Kind, Where to look and Category are combos of one row, in that order. It failed while the row was a
*container widget* (the test looks for a sub-layout) and passes unchanged with the sub-layout row, which
is why the fix is an `addContentLayout` row and not a container widget (`logs/test-11-extract.log`,
EXIT=0). That contract also decided the reused class: `MixerModeBarLayout` is a widget's own layout and
cannot be added as a sub-layout without changing the mixer's file.

## Two mistakes made on the way (no result above depends on them)

- `logs/test-12-red-4b-final.log` (EXIT=0) is a void RED: my first 4b patch was `git diff HEAD`, and
  `HEAD` already carried an in-file version of the fix from my first commit, so reversing it restored a
  *fixed* tree. I regenerated the patch against the base commit `34b5e30a2` and redid RED/GREEN; the
  numbers in the table are from that rerun.
- `logs/gates-2.log` (EXIT=1) failed `fork-sources` and `all-sources-reproduce` only because the two new
  files were still untracked, so the manifests' recipes did not derive them. After `git add` the same
  gates pass (`logs/gates-3.log`, EXIT=0).
- The first commit's version kept the layout class inside `BrowserSearchView.cpp`, which pushed that file
  from about 490 to 592 *code* lines and tripped the file-length ratchet (reported by
  `submit_check.py`). Extracting the class into its own files put the view back under the cap; the gate
  now lists 4 files over 500 lines, none of them mine (`build/feature-check/file-length.log`,
  `PASS (check mode: no regressions)`).

## GUI evidence (the changed entry point, driven)

The same socket harness `tests/control-shell.py` uses started the real `build/zene` headless, and the
driver `logs/browser-search-shot.py` drove it: `browser.remember_source` for arrange/mix/edit,
`window.set_view mix` then `arrange` (so the panel restores the Search source), `window.get_state` (the
browser panel is on show), `browser.query {"text": "kick", "limit": 5}`, then `window.screenshot`.

| Step | Command (from `<worktree>/tests`) | Result |
| --- | --- | --- |
| first attempt (toggled an already visible panel off) | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=$PWD python3 logs/browser-search-shot.py ../build/zene logs > logs/gui-harness-1.log 2>&1` | EXIT=1, screenshot not used |
| harness run used (final binary) | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=$PWD python3 logs/browser-search-shot.py ../build/zene logs > logs/gui-harness-3.log 2>&1` | **EXIT=0**, `PASS: gui-1129 browser search screenshot` |
| screenshot | `logs/browser-search-280px.png`, 1600x1000, `sha256 f11e41c564867e8fd85af7e3b511ab15414a6ad2caf3cc32c1f98638c456ed1b` | the Search source in its 280 px column: field full width, Any kind / Everywhere, Any category / Whole library, **Search file metadata whole**, Tempo Any to Any / Any key, Back, Forward, Save as Collection..., Project Media, Unused Only, Clean Up Selected..., Rescan Library, Gallery all reachable |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` (**APPLY_R_EXIT=0**), rebuilt
  (`logs/build-14-red-4b-final.log` EXIT=0, `BrowserSearchView.cpp` recompiled), `ctest -R
  '^BrowserSearchRowsTest$'` **EXIT=8** (`logs/test-13-red-4b-final.log`, three failures with the
  measured numbers above). Restored: `git apply logs/fix.patch` (**APPLY_EXIT=0**), rebuilt
  (`logs/build-15-green-4b-final.log` EXIT=0), the same `ctest` **EXIT=0** and the family 10/10
  (`logs/test-14-family-final2.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Fixed widget sizes,
  `QLayout::activate()` and one `QCoreApplication::processEvents()`, then geometry reads; no
  `QTest::qWait`, timer, thread or file outside a `QTemporaryDir`. The only input is the panel width
  (`tokens::size::browserWidth`, 220, 1200).
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  non-wrapping `QHBoxLayout`; all three rows of the view are converted, not just the one the finding
  names (the same clipping hit the tempo/key row and the buttons, whose labels the sweep saw cut).
  Callers of the new class: only `BrowserSearchView.cpp` (three rows); the header is new, and every
  target that includes it (`zene`, and the tests that link `lmmsobjs`) was rebuilt. Siblings checked:
  `BrowserSearchViewMedia.cpp` (Project Media's enable/disable and columns - no layout),
  `LibraryMenusTest`'s row contract (passes unchanged), the accessibility walk (`AccessibilityWalkTest`),
  the shell (`ShellTest`), the panel (`ControlBrowserCommandsTest`), the browser engine GUI tests
  (`BrowserTempoKeyGuiTest`, `BrowserProjectMediaTest`) and the engine halves (`BrowserCatalogTest`,
  `BrowserTempoKeyTest`) - all EXIT=0 in `logs/test-14-family-final2.log`.
- **No collateral damage.** Widgets, parents, object names, accessible names, tooltips, `controlCommand`
  properties, signals and creation order are unchanged, so projects, saved data and commands are
  untouched (the diff contains no file format, model or command code). The only width limit the fix adds
  is `BrowserSearchRow::minimumSize()` = the widest single unit (about 160 px for "Search file
  metadata"), below the shell's 220 px floor, so no legitimate panel width is rejected and a row keeps
  the one line it had at any width where the old row also fit (asserted at 1200 px).
- **ALREADY-FIXED / FALSE-POSITIVE: not claimed.** The verdict is FIXED; the pre-fix behaviour is in
  `logs/test-13-red-4b-final.log`.

## Other findings (not fixed here)

- `m_status`/`m_scanStatus` are single-line `QLabel`s: a long status ("Showing the first 500 of 1200
  results") still elides at 280 px. Pre-existing, outside this finding's control rows.
- The tempo spin boxes are wide for their content ("[Any      ]" with the ` BPM` suffix); they fit the
  column, so nothing is clipped, but a narrower spin box would read better.
- `BrowserSearchRowsTest`'s teardown prints `QWidget::setMinimumSize: (/lmms::gui::PositionLine) Negative
  sizes` from `GuiApplication` teardown; the same warning appears in the pre-existing GUI tests that use
  `guitest::startGui`, and the test still passes.
- `tests/control-shell.py`'s `check_regions` toggles the browser panel unconditionally; on a build where
  the browser is on by default that section hides it. It passes, so I left it alone.
