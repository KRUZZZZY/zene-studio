FIXED

# Shell panel minimums push right-side controls off-screen

## Finding and fix

The defect was real on branch base `8e48d6bd35`. The shell combines non-collapsible horizontal splitters with 200 px and 220 px minimums for the side hosts (`src/gui/shell/Shell.cpp:179-215`). The mounted Clip Launcher (`src/gui/MainWindow.cpp:707-718`) previously put its grid directly in the panel layout. Every track contributes a column of controls with a 72 px minimum (`src/gui/SessionGridView.cpp:54-58,134-146,206-246`). The launcher's grid width propagated through the splitters to the main window.

On a 1600×1000 X11 virtual display, the original binary opened at 1600×1000. With a 12-track, four-scene grid, clicking View → Clip Launcher grew the window to 1827×1000. Hiding and reopening Browser through View and clicking View → Fullscreen each left it at 1827×1000. The Browser pane starts past x=1600 in the captured window. The native driver and screenshots are recorded in `12-gui-native-before-view.log`.

`src/gui/SessionGridView.cpp:97-114` gives the grid a frameless, accessible scroll area. The launcher status, Grid button and transport controls sit above the viewport. When focus moves into a cell or scene button, the viewport scrolls to reveal it. `src/gui/SessionGridView.cpp:246-249` adjusts the content widget after a grid rebuild so Qt recomputes the range when the grid shrinks. [Qt 5.15 QScrollArea documentation](https://doc.qt.io/archives/qt-5.15/qscrollarea.html) · [Qt implementation of child resize and scroll-range updates](https://raw.githubusercontent.com/qt/qtbase/6.8/src/widgets/widgets/qscrollarea.cpp)

## Test matrix

The existing `SessionSubSceneGridTest` target builds the real Qt application with the Dummy audio device (`tests/CMakeLists.txt:1778,4547`, `tests/src/gui/GuiTestApplication.h:37-55`). The test uses a temporary configuration, a 1600×1000 window, direct grid refresh, and clicks on the real View menu.

| Path | Evidence |
| --- | --- |
| Normal | With three tracks, the Clip Launcher opens at 1600×1000 and both right-hand controls fit. |
| Overflow | The grid grows to 24 tracks. Browser is hidden and reopened through View. The test checks the minimum width and actual window size, plus the Browser frame and Project tools button bounds. |
| Exhaustion | The horizontal scroll range is positive. The last column's scene button is fully in the viewport at the far end. Right-arrow navigation into it also scrolls it into view. |
| Reconfiguration | Shrinking to three tracks clears the horizontal range and leaves Browser and Project tools reachable. |
| Realtime and commands | The source edits run during GUI construction, GUI layout, and focus changes. Grid sizing in the test uses the existing command and the production diff only changes widgets. |
| Platforms | The local build used Linux and Qt 6.12. The affected Qt Widgets APIs exist in Qt 5.15. Qt 5.15, Windows, and macOS builds were unverified locally. |

## Native GUI evidence

The native driver uses XTest mouse input on the real View menu and launcher scrollbar. It queries the panel state through the control socket after each Browser click and captures the main window via `window.screenshot`. On the final binary the window measured 1600×1000 after opening the populated launcher, reopening Browser, clicking Fullscreen, and scrolling to the last track.

| Capture from `26-gui-native-final.log` | Verified result | SHA-256 |
| --- | --- | --- |
| `shell-native-final-browser.png` | The reopened Browser pane and the Project tools wrench fit beside the 12-track launcher. | `2fa34d7f2413cda41a03d0ab5104602ddd2366b0b879a329925ef75197ae7f75` |
| `shell-native-final-scrolled.png` | Track 12 and all four scene buttons are visible with the Browser and Project tools still on screen. | `79d30b6283227f05082e1874e2bd2b96d5867282238398450e4f14d285888bca` |

The supplemental X11 desktop captures `native-project-tools-menu-native-final.png` and `native-launcher-menu-native-final.png` show the menus opened by clicking the right-hand wrench and right-clicking blank space inside the scrolled grid, respectively.

## Builds and tests

All 12 launcher, shell, accessibility and socket tests passed in `25-test-green-final-family.log`. The first red regression (`05-test-red.log`) failed on the missing scroll area. The geometry assertion added before the first product edit failed in `10-test-red-geometry.log` with “main window needs 2715 px on a 1600 px desktop.” The initial green runs `14-test-green-family.log` and `20-test-green-focused.log` recorded a null active focus in the offscreen test harness. Explicit window activation resolved that and exposed the stale horizontal range of 1311 on shrink in `23-test-green-family.log`. The focused and family runs of the rebuilt final code passed both checks (`27-test-green-final-focused.log` and `25-test-green-final-family.log`).

`logs` in the command transcript below denotes the run's designated log folder. Build commands start at the worktree root. CTest commands change into `build/tests` before running.

```text
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs before EXIT=1
PYTHONPATH="$PWD/tests" python3 logs/reproduce.py build/zene logs EXIT=0
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-before EXIT=1
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-retry EXIT=1
cmake --build build --target zene SessionSubSceneGridTest -j4 > logs/04-build-red.log 2>&1 EXIT=0
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-before-final EXIT=1
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/05-test-red.log 2>&1 EXIT=8
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs menu-probe EXIT=0
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-before-view EXIT=0
cmake --build build --target zene SessionSubSceneGridTest -j4 > logs/09-build-red-geometry.log 2>&1 EXIT=0
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/10-test-red-geometry.log 2>&1 EXIT=8
lizard -l cpp src/gui/SessionGridView.cpp tests/src/gui/SessionSubSceneGridTest.cpp > logs/16-changed-file-complexity.log 2>&1 EXIT=0
FEATURE_CHECK_LOG_DIR=logs/15-feature-details python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py "$PWD" > logs/15-feature-check.log 2>&1 EXIT=0
cmake --build build --target AccessibilityWalkTest SessionCellPlaybackMenuTest -j4 > logs/17-build-launcher-siblings.log 2>&1 EXIT=0
cd build/tests && ctest -R '^(AccessibilityWalkTest|SessionCellPlaybackMenuTest)$' --output-on-failure -V > logs/18-test-launcher-siblings.log 2>&1 EXIT=0
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-after > logs/19-gui-native-after.log 2>&1 EXIT=0
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/20-test-green-focused.log 2>&1 EXIT=8
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-after-scroll > logs/21-gui-native-scroll.log 2>&1 EXIT=0
cmake --build build --target zene SessionSubSceneGridTest SessionGridViewTest SessionGridRecordTest ShellLayoutTest ShellTest ShellFloatButtonTest ShellSecondScreenTest ShellHomesTest AccessibleShellSizingTest -j4 > logs/13-build-green.log 2>&1 EXIT=0
cd build/tests && ctest -R '^(Session.*Grid.*Test|.*Shell.*Test|ControlShell)$' --output-on-failure -V > logs/14-test-green-family.log 2>&1 EXIT=8
cmake --build build --target zene SessionSubSceneGridTest -j4 > logs/22-build-green-regression.log 2>&1 EXIT=0
cd build/tests && ctest -R '^(Session.*Grid.*Test|.*Shell.*Test|ControlShell|AccessibilityWalkTest|SessionCellPlaybackMenuTest)$' --output-on-failure -V > logs/23-test-green-family.log 2>&1 EXIT=8
PYTHONPATH="$PWD/tests" python3 logs/gui-drive.py build/zene logs native-final > logs/26-gui-native-final.log 2>&1 EXIT=0
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/27-test-green-final-focused.log 2>&1 EXIT=0
cmake --build build --target zene SessionSubSceneGridTest SessionGridViewTest SessionGridRecordTest ShellLayoutTest ShellTest ShellFloatButtonTest ShellSecondScreenTest ShellHomesTest AccessibleShellSizingTest AccessibilityWalkTest SessionCellPlaybackMenuTest -j4 > logs/24-build-green-final.log 2>&1 EXIT=0
cd build/tests && ctest -R '^(Session.*Grid.*Test|.*Shell.*Test|ControlShell|AccessibilityWalkTest|SessionCellPlaybackMenuTest)$' --output-on-failure -V > logs/25-test-green-final-family.log 2>&1 EXIT=0
git diff -- src/gui/SessionGridView.cpp > logs/fix.patch EXIT=0
git apply -R logs/fix.patch EXIT=0
cmake --build build --target zene SessionSubSceneGridTest -j4 > logs/28-build-reverted.log 2>&1 EXIT=0
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/29-test-reverted.log 2>&1 EXIT=8
git apply logs/fix.patch EXIT=0
cmake --build build --target zene SessionSubSceneGridTest -j4 > logs/30-build-restored.log 2>&1 EXIT=0
cd build/tests && ctest -R '^SessionSubSceneGridTest$' --output-on-failure -V > logs/31-test-restored.log 2>&1 EXIT=0
bash logs/prove-regression.sh logs > logs/28-31-proof-driver.log 2>&1 EXIT=0
cmp logs/fix.patch logs/restored-comparison.patch EXIT=0
FEATURE_CHECK_LOG_DIR=logs/32-feature-details python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py "$PWD" > logs/32-feature-check.log 2>&1 EXIT=0
```

## Gates

The product source is listed in `tests/fork-sources.txt:2473`. The regression uses the existing registered test target. The final pre-commit gate returned exit 0 in `32-feature-check.log`.

```text
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

| Completion check item | Evidence |
| --- | --- |
| Regression fails with the product change reverted and passes restored | `fix.patch` contains only `src/gui/SessionGridView.cpp`. Both applications and rebuilds exited 0. `29-test-reverted.log` exited 8 on “main window needs 2715 px on a 1600 px desktop.” `31-test-restored.log` exited 0 with the same test passing. |
| Deterministic regression | `tests/src/gui/SessionSubSceneGridTest.cpp:232-276` injects the window size and grid dimensions, drives the menu and key, calls `SessionGridView::refresh()`, and drains the Qt event queue. The case has no timing assertion, polling loop or sleep. It activates the window explicitly before focusing the last cell. |
| Cause and caller coverage | The size contribution originates in the mounted launcher grid. The docked and floating launcher paths use the same `SessionGridView` (mount at `src/gui/MainWindow.cpp:716` and construction at `src/gui/MainWindow.cpp:1449-1452`). The View menu and footer use the same panel actions (`src/gui/MainWindow.cpp:1490-1494`, `src/gui/shell/Shell.cpp:265-282`). The existing session tests cover cell launch, recording, playback menus and sub-scenes. The native capture also covers the launcher's blank-space context menu. |
| Saved data and collateral behavior | Shell layout uses the existing columns, rows, centre, and floating fields (`src/gui/shell/Shell.cpp:467-501`), with the restart round trip in `ShellTest::theLayoutSurvivesARestart` covered by the green run. The viewport accommodates the existing grid and its controls using the existing grid-size rules. The diff contains the launcher widget and its regression and adds no command, model operation or undo entry. |
| Evidence for an already-fixed or false-positive verdict | The verdict is FIXED. The new test failed on the original product source and passed with the patch. |

The completion check runs after commit. Its command is
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py "$PWD" gui-1204-session-c-browser-tempo-key-filter-v14-3121c182d6f2`.
Its table and exit code go in `35-submit-check.log` and `commands.log`.

## Other findings

The supplemental native popup captures show a startup notification for Mapping templates with `engine_starting`. The driver subsequently reached engine readiness and completed the layout interaction. The earlier native harness diagnostics record Xvnc startup failures in `01-gui-before.log`, `06-gui-native-probe.log` and `07-gui-native-probe.log`. The isolated X11 driver successfully reproduced the issue in `12-gui-native-before-view.log`.
