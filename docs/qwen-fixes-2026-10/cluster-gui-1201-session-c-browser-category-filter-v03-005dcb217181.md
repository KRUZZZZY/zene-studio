FIXED

# gui-1201-session-c-browser-category-filter-v03-005dcb217181: Browser Search rows squeezed together in a short pane

## Verdict and cause

REAL. Luna's symptom is right (wrapped rows drawn over each other in a short Browser pane) but the cause it names
is not the one that acts. `BrowserSearchRow::minimumSize()` (src/gui/BrowserSearchRow.cpp:161) does report only the
tallest single row, but nothing reads it: `SideBarWidget` puts its contents widget in place with
`m_contents->setGeometry(...)` from `resizeEvent` (src/gui/SideBarWidget.cpp:94-102), and Qt derives a non-window
widget's minimum size from its layout only for windows (QLayout::activate, `SetDefaultConstraint`). The contents are
always exactly the pane's height; when that is less than the wrapped rows need, the `QVBoxLayout` squeezes the rows'
allotment below their `heightForWidth` while `BrowserSearchRow::setGeometry` still places every button, so the
tempo/key row starts at y=160 while the filter row still has a control at y=151. Fixing `minimumSize()` alone cannot
help (tried in round 1: the failing geometry was identical).

## Round 2: what changed and why

Round 1 made the contents taller than the pane and clipped the rest (SideBarWidget::keepContentsWhole). A reviewer
showed that at the shell's 1600x1000 window in accessible mode that pushed the Results list off the pane with
nothing to scroll. **That change is reverted** (include/SideBarWidget.h and src/gui/SideBarWidget.cpp are back to the
base; their upstream-modifications entries are removed).

Now (new `BrowserFilterScroll`, include/BrowserFilterScroll.h, src/gui/BrowserFilterScroll.cpp): the three wrapping
rows (filters, tempo/key, action buttons) sit in a `QScrollArea` inside the view (src/gui/BrowserSearchView.cpp,
`m_filterRows`). Its `sizeHint()` asks for the height the rows wrap to at its width (QScrollArea's own hint is capped
at a few lines), its `minimumSizeHint()` is the rows' own minimum, and `widgetResizable` makes the rows' host take the
viewport's width and, wrapped, their whole height (QScrollArea honours a height-for-width layout). A short pane
therefore gives part of that height to the results list (which stays on screen) and scrolls the rest of the rows,
each at its own whole size: nothing is squeezed, nothing is pushed off. A tall pane shows all rows as before. The
search field, status lines, collections list and results stay in the view's own column, unchanged.

## Evidence (commands and EXIT codes, from the logs)

Test: `BrowserSearchRowsTest::aShortNarrowPanelKeepsTheRowsWholeAndTheResultsReachable`
(tests/src/gui/BrowserSearchRowsTest.cpp): the real view, chromeless, 220 px x 500 px. It requires (1) no two visible
controls/labels overlap (a control's rectangle is cut to the scroll viewport it sits in), (2) the results list is on
the pane with at least 60 px, and (3) every row control scrolled with `ensureWidgetVisible` lies whole inside the
viewport. It uses no API this change adds (it finds a `QScrollArea` generically), so it builds against the base.
Product files for the proof: include/BrowserFilterScroll.h, src/gui/BrowserFilterScroll.cpp, include/BrowserSearchView.h,
src/gui/BrowserSearchView.cpp, src/gui/CMakeLists.txt, taken as `git diff 8e48d6bd35 HEAD -- <those>` (against the base,
so the round-1 change and its reversal are both covered).

- RED (product reversed): `git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target BrowserSearchRowsTest -j4`
  EXIT=0 (logs/build-red.log); `cd build/tests && ctest -R BrowserSearchRows --output-on-failure` EXIT=8 (logs/test-red.log):
  `FAIL! : ...aShortNarrowPanelKeepsTheRowsWholeAndTheResultsReachable() 'noneOverlap(content, shown, why)' returned FALSE. (browserSearchMetadata (0,151 143x18) overlaps browserSearchTempoMin (44,160 114x30))`, Loc BrowserSearchRowsTest.cpp(306); 5 passed, 1 failed.
- GREEN: `git apply logs/fix.patch` EXIT=0; `cmake --build build --target BrowserSearchRowsTest BrowserFeaturesWindowTest AccessibleShellSizingTest FileBrowserPreviewTeardownTest zene -j4` EXIT=0 (logs/build-green.log);
  `ctest -R "BrowserFeaturesWindow|AccessibleShellSizing|FileBrowserPreviewTeardown|BrowserSearchRows|ControlBrowserSearchRows|ControlAccessibleShell"` EXIT=0, 6/6 passed (logs/test-green.log).
  An earlier green run of `BrowserSearchRowsTest` + `ControlBrowserSearchRows`: logs/test-g2.log EXIT=0.
- Not verified: that the *results-list* and *scroll-to-reach* assertions (2) and (3) fail on the round-1 clipping build;
  the red above stops at assertion (1) on the base. They hold on this build.
- GUI harness: `QT_QPA_PLATFORM=offscreen python3 tests/control-browser-search-rows.py build/zene logs/shots` EXIT=0
  (logs/driver-1.log); screenshot logs/shots/browser-search-rows.png, sha256
  8aacb811b273160266b7587ae234bab0439632f49015b2c87fb359007fde0435 (accessible mode, 1600x1000 window). I opened it: the
  filter rows show whole with a scrollbar at their right edge (Back..Clean Up Selected visible, Rescan Library and
  Gallery reached by scrolling), the "No library index yet" line is whole under them, and the Results list header
  (Name / Kind / Size) is on the pane below it (about 70 px of list). Nothing draws over anything. The driver cannot
  type a search or size a pane (no control command does), so it is a capture of the state it can drive, not the proof:
  the proof is BrowserSearchRowsTest (red at EXIT=8 on the reverted product). The driver also passes on the reverted
  product; it is a harness, not the regression.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (logs/gate-2.log). The first run (gate-1.log)
  failed on tests/all-sources.txt, which must list the two new files; I regenerated it with the recipe in its own
  header (diff: those two lines only).

## Test matrix

normal (tall pane: the three existing cases pass, wide panel unchanged); short pane at the 220 px floor (new case:
rows whole, results on pane, every control scrollable into view); reconfiguration (a width change re-asks the scroll
area's hint via `resizeEvent` -> `updateGeometry`; the rows' hfw is re-read on each layout pass); audio thread: GUI
only, nothing realtime touched; undo/commands: none; platforms: plain Qt widget API (QScrollArea,
heightForWidth), identical in Qt 5 and Qt 6. Not covered: Windows/macOS rendering.

## Self-check

1. Red/green: with the five product files reverted the test fails (ctest EXIT=8, logs/test-red.log: browserSearchMetadata overlaps browserSearchTempoMin); with them it passes (EXIT=0, logs/test-green.log).
2. Deterministic: no timers or sleeps; the view is resized to a fixed 220x500, laid out with `activate()` + one `processEvents()`, and rectangles are compared; `ensureWidgetVisible` is synchronous. No wall-clock input.
3. Cause and siblings: the cause is that the pane, not the rows' wrapped need, decided the rows' height (the contents' geometry is set directly). All three `BrowserSearchRow` users (filters, tempo/key, actions) are in the one scroll area; no other view uses `BrowserSearchRow`. `SideBarWidget` and every other sidebar are unchanged from the base. BrowserSearchViewMedia.cpp, BrowserPanel (which moves the search field out of the view) and the tests that find widgets with `findChild` still work (they search descendants): BrowserFeaturesWindowTest, FileBrowserPreviewTeardownTest, AccessibleShellSizingTest pass.
4. No collateral: GUI layout only, no saved data and no limit added; tall panes lay out as before (existing three test cases and ControlAccessibleShell pass). Nothing runs on the audio thread and no control command was added.
5. Not applicable: the verdict is FIXED.

## Other findings

- `BrowserSearchRow::minimumSize()` still reports only the tallest row. That is the Qt convention for a
  height-for-width layout and it is not read by anything for the contents, so it was left alone.
- The shell's Browser column cannot be sized or typed into over the control socket, so no harness can drive the exact
  short-pane search state of the finding end to end.
- With a very short pane (shorter than the view's other fixed parts: status lines, collections list, results minimum)
  the view's column itself can still squeeze those; that is outside this finding.

Delegation: Haiku ran every build and ctest step (the green runs, the product-only reverse/restore red proof and the
related-target family) and reported the logs; DeepSeek was not used this round. I wrote the code, the test, and ran the
gates, the GUI driver and the screenshot check myself.
