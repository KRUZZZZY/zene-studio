FIXED

# gui-1201-session-c-browser-category-filter-v03-005dcb217181: Browser Search rows squeezed together in a short pane

## Verdict and cause

REAL. Luna's symptom is right (wrapped rows drawn over each other in a short Browser pane) but the cause it names
is not the one that acts. `BrowserSearchRow::minimumSize()` (src/gui/BrowserSearchRow.cpp:161) does report only the
tallest single row, but nothing reads it for the contents: `SideBarWidget` puts its contents widget in place with
`m_contents->setGeometry(...)` from `resizeEvent` (src/gui/SideBarWidget.cpp:94-102 before the fix), and Qt sets a
non-window widget's minimum size from its layout only for windows (QLayout::activate, `SetDefaultConstraint`).
So the contents were always exactly the view's height; when that is less than the wrapped rows need,
`QVBoxLayout` squeezes the rows' allotment below their `heightForWidth` while `BrowserSearchRow::setGeometry`
still places every button, so the tempo/key row starts at y=63 while the filter row still has a control at y=64.
Fixing `minimumSize()` alone cannot help (I tried it first: the failing geometry was identical).

## Fix

`SideBarWidget::keepContentsWhole(bool)` (include/SideBarWidget.h, src/gui/SideBarWidget.cpp `placeContents`):
opt-in; the contents get at least `layout()->minimumHeightForWidth(width)` (the wrapped height) as their minimum
height, so a pane shorter than that clips the contents' bottom instead of squeezing rows into each other. It
refits when the contents get a LayoutRequest (a row wrapping or unwrapping). Off by default: every other
SideBarWidget places its contents exactly as before (`placeContents` is the old geometry code). Only
`BrowserSearchView` turns it on (src/gui/BrowserSearchView.cpp, first line of the constructor).
The minimum is set to the need (not the resulting height), so shrinking or growing the pane never ratchets it.

## Evidence (commands and EXIT codes, from the logs)

Test: `BrowserSearchRowsTest::aShortNarrowPanelDoesNotOverlapTheRows` (tests/src/gui/BrowserSearchRowsTest.cpp):
the real view, chromeless, 220 px x 200 px; no two visible controls/labels may overlap.
It tests through `BrowserSearchView`/`SideBarWidget` that exist on the base: no new API is called.

- RED (without fix), `cmake --build build --target BrowserSearchRowsTest -j4` EXIT=0 (logs/build-red.log),
  `cd build/tests && ctest -R BrowserSearchRows --output-on-failure` EXIT=8 (logs/test-red.log):
  `FAIL! : BrowserSearchRowsTest::aShortNarrowPanelDoesNotOverlapTheRows() ... browserSearchRoot (0,64 151x27) overlaps browserSearchTempoMin (44,63 114x30)`.
- GREEN: build EXIT=0 (logs/build-green.log), `ctest -R BrowserSearchRows` EXIT=0 (logs/test-green.log).
- 4b, product files only (`git diff -- src/gui/SideBarWidget.cpp include/SideBarWidget.h src/gui/BrowserSearchView.cpp > logs/fix.patch && git apply -R logs/fix.patch`) EXIT=0;
  rebuild EXIT=0 (logs/build-red2.log); `ctest -R BrowserSearchRows` EXIT=8 (logs/test-red2.log), same FAIL line as above;
  `git apply logs/fix.patch` EXIT=0; rebuild `--target BrowserSearchRowsTest zene` EXIT=0 (logs/build-green2.log);
  `ctest` again passes BrowserSearchRowsTest (logs/test-green2.log, ctest EXIT=8 only because BrowserFeaturesWindowTest and AccessibleShellSizingTest were not built in that run - Not Run, not failed; the final run below builds and passes them).
- Other users of the header: `cmake --build build --target BrowserFeaturesWindowTest AccessibleShellSizingTest FileBrowserPreviewTeardownTest BrowserSearchRowsTest zene -j4` EXIT=0 (logs/build-final.log); `cd build/tests && ctest -R "BrowserFeaturesWindow|AccessibleShellSizing|FileBrowserPreviewTeardown|BrowserSearchRows|ControlBrowserSearchRows|ControlAccessibleShell"` EXIT=0, 6/6 passed (logs/test-final.log), including the new ControlBrowserSearchRows registration.
- GUI harness: `QT_QPA_PLATFORM=offscreen python3 tests/control-browser-search-rows.py build/zene logs/shots` EXIT=0 (logs/driver-1.log);
  screenshot logs/shots/browser-search-rows.png, sha256 9c54bcfb98906547d45ec80c90969e35a92a5e4499a7640f9ec8340d45befdfe.
  It shows the real Search view in accessible mode in the shell's Browser column: every row whole, none over another, the
  view's bottom (Results header) clipped at the pane's edge. The socket has no command that types into the view or sizes a
  pane, so the driver records the state it can drive; the short-pane overlap itself is held by the Qt test.
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS (logs/gate-1.log).

## Test matrix

normal (tall pane: existing three cases in the test file still pass, wide panel unchanged); short pane at the 220 px
floor (new case); reconfiguration (resize re-runs `placeContents`, LayoutRequest refit, minimum set to the need so it
does not ratchet); audio thread: GUI-only, nothing realtime touched; platforms: plain Qt widget API (QLayout::minimumHeightForWidth,
QWidget::setMinimumHeight) valid in Qt 5 and 6. Not covered: Windows/macOS rendering (not available here).

## Self-check

(see the answers appended below if the check asks any)

## Other findings

- `BrowserSearchRow::minimumSize()` still reports only the tallest row. That is the Qt convention for a height-for-width
  layout and is not read for the contents, so it was left alone.
- The shell's Browser column cannot be sized or typed into over the control socket, so no harness can drive the exact
  short-pane state of the finding end to end.

Delegation: Haiku built and ran the RED, GREEN and revert-proof sequences and the final related-target build/test run
(and reported the logs); DeepSeek tried to run the GUI driver but its sandbox could not write the log folder, so I ran
it myself.
