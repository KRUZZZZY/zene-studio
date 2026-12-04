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

## GUI evidence
`logs/shots/take-lanes-floated.png` (sha256 808a0929e5b7e281af6e406967b682ecb2ed0c8409510a7200a43d063db3df9d):
the floated panel rendered by the test (`ZENE_GUI_SHOT_DIR`), Close button visible at the bottom right.
The control socket's `window.screenshot` renders only the main window and no command opens the Take lanes
window, and no command was added for this fix, so the capture is the widget's own grab from the driven test.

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

Delegation: Haiku built and ran the red/green/4b/zene runs and reported exit codes and failing lines; I read the
logs and screenshot myself and wrote the code.
