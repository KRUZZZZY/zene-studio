FIXED

# Floating take-lane windows lose their close affordance (B08)

## Verdict and cause
REAL. `TrackOperationsWidget.cpp:519-523` opens the panel with `addWindowedWidget(panel)->show()`. In the
single-window shell `SubWindow::setVisible` -> `floatOut()` (`src/gui/SubWindow.cpp:375-399`) hides the MDI
frame (the owner of the Close button, `SubWindow.cpp:107-108`) and makes the panel itself the top-level
window. `TakeLanesPanel` had no Close control and no key handler (`TakeLanesPanel.cpp` before the fix), so on
a display without a window manager's title bar (the sweep's undecorated window) nothing could close it.
The panel's own close path already works for a floated window: `SubWindow::eventFilter` accepts the close
(`SubWindow.cpp:699-703`, "detached" behaviour), so `close()` on the panel hides it.

## Fix (src/gui/TakeLanesPanel.cpp, include/TakeLanesPanel.h)
- A `Close` push button (`takeLanesClose`), shown in `showEvent` only while `isWindow()` (docked in the
  Inspector, `InspectorPanel.cpp:363`, it stays hidden), wired to `QWidget::close`.
- `keyPressEvent`: Escape (no modifiers) closes the panel while it is a window; otherwise default handling.
- `showEvent` activates the layout so the button has room on first paint.
- Not changed: `SubWindow::floatOut`/`detach` (other floated editors have PianoRoll etc. Escape meanings, so
  no generic Escape was added), commands, audio thread (GUI only).
- A QPushButton, not a QToolButton: the existing test walks every QToolButton and requires a `controlCommand`;
  closing a window is not a registry command and none was added.

## Regression test
`TakeLanesPanelTest::aFloatedPanelShowsACloseButtonThatClosesIt`, `::escapeClosesAFloatedPanel`,
`::aDockedPanelHasNoCloseButtonAndIgnoresEscape` (tests/src/gui/TakeLanesPanelTest.cpp). They open the panel
the way the menu does (SubWindow around it, `setFloatOutsideWorkspace(true)` held for the test), click the
Close button / send Escape, and read `isVisible()`. No timing: no sleeps, events are processed explicitly.
They compile on the base (only `findChild` by object name), so the red run fails on behaviour.

Logs (folder `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1204-session-a-take-lane-audition-consolidate-3121c182d6f2.r1/logs`):
- GREEN `cmake --build build --target TakeLanesPanelTest -j4 > build-h1.log 2>&1` EXIT=0;
  `(cd build/tests && ZENE_GUI_SHOT_DIR=<logs>/shots ctest -R '^TakeLanesPanelTest$' --output-on-failure > test-h1.log 2>&1)` EXIT=0 (1/1 passed).
- RED (step 4b): `git diff -- src/gui/TakeLanesPanel.cpp include/TakeLanesPanel.h > fix.patch` EXIT=0 (94 lines);
  `git apply -R fix.patch` EXIT=0; build `build-red4.log` EXIT=0; ctest `test-red4.log` EXIT=8 (FAIL):
  `aFloatedPanelShowsACloseButtonThatClosesIt 'close != nullptr' returned FALSE`,
  `escapeClosesAFloatedPanel '!panel->isVisible()' returned FALSE`,
  `aDockedPanelHasNoCloseButtonAndIgnoresEscape 'close != nullptr' returned FALSE` (9 passed, 3 failed).
- GREEN again: `git apply fix.patch` EXIT=0; build `build-h2.log` EXIT=0; ctest `test-h2.log` EXIT=0 (1/1 passed).
  All 12 functions of that test pass in that run, including the existing `controlCommand` walk over
  QToolButtons (the Close button is a QPushButton).
- `cmake --build build --target zene -j4 > build-zene4.log` EXIT=0 (Inspector and track menu include the header).
- Gates: `python3 .../feature_check.py <worktree> > feature-check.log` EXIT=0, RESULT: PASS (all eight rows PASS).

## GUI evidence (round 2: before and after the driven interaction)
The review of round 1 pointed out that the capture was taken before the click. The tests now grab the whole
offscreen screen (`QScreen::grabWindow(0)`, `ZENE_GUI_SHOT_DIR` set) before and after each driven action
(`QTest::mouseClick` on the Close button; `QTest::keyClick` Escape), saved in `<r2 logs>/shots/`:
- `take-lanes-close-1-open.png` sha256 f62830a844627bf59d550eb5ea40eb07341656445035fd0e267e1c02cd43b1f3:
  the floated Take lanes window with its Close button at the lower right.
- `take-lanes-close-2-closed.png` sha256 12b585754b387f6cc0010907061655aeb030f9ca6832088d0667a7c6574e747f:
  the same screen after the click: the window is gone (only the empty workspace area remains).
- `take-lanes-escape-1-open.png` (f62830a8...) and `take-lanes-escape-2-closed.png`
  (sha256 c46c998a4f0906eea83a8422ddb8d0a77a5eb60a8d7f43b32ce2f5edd0bc3b40): the same pair for Escape.
I opened the close pair and saw the window in the first and none in the second.
The control socket's `window.screenshot` renders only the main window and no command opens Take lanes (none
was added), so the capture comes from the driven widget test.
Commands (round 2, logs in `<r2 logs>`): `cmake --build build --target TakeLanesPanelTest -j4 > build-1.log` EXIT=0;
`(cd build/tests && ZENE_GUI_SHOT_DIR=<logs>/shots ctest -R '^TakeLanesPanelTest$' --output-on-failure > test-1.log)` EXIT=0.
Step 4b repeated: `git diff 8e48d6bd35 HEAD -- src/gui/TakeLanesPanel.cpp include/TakeLanesPanel.h > fix.patch` EXIT=0;
`git apply -R fix.patch` EXIT=0; build-red.log EXIT=0; test-red.log EXIT=8 (3 FAIL!: close != nullptr; Escape
`!panel->isVisible()`; docked `close != nullptr`); `git apply fix.patch` EXIT=0; build-green.log EXIT=0;
test-green.log EXIT=0.

## Self-check
- Verdict backed by evidence: yes (code lines above, red/green runs).
- Regression test fails without the fix and passes with it: yes (EXIT=8 without, EXIT=0 with).
- Deterministic: yes. The tests drive real widgets synchronously (`QTest::mouseClick`, `QTest::keyClick`, one explicit `processEvents`), read `isVisible()`, and use no sleeps, timers or wall-clock values.
- Collateral: no saved-data, project-file or command changes; the Close button and Escape act only while `isWindow()` (the docked Inspector copy is unchanged, covered by `aDockedPanelHasNoCloseButtonAndIgnoresEscape`); no limit added.
- ALREADY-FIXED/FALSE-POSITIVE: not applicable, the verdict is FIXED.
- Skips (QSKIP/QEXPECT_FAIL): none added.
- New function CCN: `showEvent` 1, `keyPressEvent` 4 (complexity gate PASS).
- Siblings: the same bare-window shape applies to `SubWindow::detach()` and every other floated editor; those
  keep the platform title bar's close button where one exists and have their own key handling, so only the
  reported panel was changed.
- Not run: the other take-lane test binaries (TakeLaneCompTest, TakeLaneTest, InspectorChannelRoutingTest, ...)
  were not built or run (unverified); the shared header was rebuilt via the `zene` and TakeLanesPanelTest targets only.

## Other findings
- Other floated sub-windows opened through `addWindowedWidget` likely have the same "no in-window close" shape
  on window-manager-less displays; not touched here.

Delegation: round 1 - Haiku ran the red/green/4b/zene builds. Round 2 - Haiku was unavailable; one DeepSeek run built
and ran the test but wrote to a private /tmp (its log folder was read-only), so I discarded its output and ran
everything above myself.
