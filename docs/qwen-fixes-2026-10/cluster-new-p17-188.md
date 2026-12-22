FIXED

# Cluster new-p17-188 - A removed monitor falls back to the primary screen, not the nearest one

Luna's patrol (BUG 8, `src/gui/ToolWindowMemory.cpp:90-97` as found): when the screen a tool window was saved on is
gone and the saved window centre is outside every connected screen, `screenFor()` chose the primary screen, while
the documented fallback is the nearest connected screen.

## Verdict: REAL

- The code, as found at this branch's base (`src/gui/ToolWindowMemory.cpp:91-98`): the name loop, then
  `const QScreen* under = QGuiApplication::screenAt(centre);` (`:98`) and
  `return under != nullptr ? under : QGuiApplication::primaryScreen();` (`:97` in the finding's numbering - the
  fallback is the last line of the function, which still read that way when read this session). Nothing compared
  distances, so "nearest" was nowhere in the product.
- The contract that says nearest: `include/ToolWindowMemory.h:50` - "fitted inside that screen's available area -
  **or the nearest connected screen's when that one is gone** - so its title bar can always be grabbed" - and
  `include/MainWindowGeometry.h:42` - "its screen's available area, **or the nearest connected screen's** when that
  one is gone". The function's own doc comment was the only text that said "the primary one"; it contradicted both
  type comments and is corrected by this fix (`include/ToolWindowMemory.h:74-77`).
- Reproduced before any product edit, over two real screens, through the real View > Project Notes entry: the
  window opened on the primary ("one") when its saved centre was 200 px right of screen "two" (RED logs below,
  `test-1-red.log`, `test-2-red.log`, and `test-7-reverted-red.log` EXIT=1 with
  `Actual (landed): QScreen/0x...` and `Expected (m_twoScreen): QScreen/0x...`).
- Where it bites, every caller of the one function: `src/gui/SubWindow.cpp:392` (`floatOut`, the tool windows -
  the finding), `src/gui/MainWindowGeometry.cpp:77` (`placement`, the main window) and
  `src/gui/shell/ShellFloating.cpp:289` (a panel pop-out fitted at a torn-off drop with no screen named).

## Fix (smallest change at the cause)

`src/gui/ToolWindowMemory.cpp:91-118` - `screenFor()` keeps its two exact answers (the screen called `name`, then
the screen under `centre`) and replaces the primary fallback with the connected screen nearest `centre`, compared
by the distance from the point to each screen's `geometry()` (`std::hypot` of the per-axis gaps, `:103-116`). The
primary answers only when the platform reports no screen at all, which is the old value for an empty list.

`include/ToolWindowMemory.h:74-77` - the function's doc comment now states the rule the type and
`MainWindowGeometry.h` already documented ("else the connected one nearest @a centre - the primary only when there
is no screen at all").

### Callers and siblings checked

| Caller | Path | Effect of the fix |
| --- | --- | --- |
| `SubWindow.cpp:392` -> `placeRemembered` | tool windows floated by `window.toggle` (controller rack, notes, microtuner, classic piano roll) | the finding: the nearest connected screen now, not the primary. Asserted end to end in the new slot. |
| `MainWindowGeometry.cpp:77` -> `placement` | the main window's remembered place (`ui/main.geometry`) | the same rule by construction (it calls `screenFor`); asserted in the new slot `theMainWindowsPlaceTakesTheSameNearestScreen` (`ShellSecondScreenTest.cpp:357`). |
| `shell/ShellFloating.cpp:289` | a panel pop-out fitted where it was torn off (no screen named: `screenFor(QString(), wanted.center())`) | a drop in the gap between monitors now fits to the nearest screen instead of the primary. Existing `aPanelDroppedInTheGapBetweenScreensStillOpensOnAScreen` still passes (it asserts the pop-out lies wholly on one of the two screens); `aBottomPopOutStillFitsTheShellsScreen` and the two drop-on-"two" slots are untouched (they use `screenAt`, or the shell's own screen). |
| `placeRemembered` when no place is saved, `keyOf` for a window that is no tool | unchanged | `ShellHomesTest::aToolWindowIsFittedIntoItsScreen` still passes. |

No new public function, no new file, no change to `fitted`, `keyOf`, `remember`, `remembered` or any saved format.

## Regression test

`tests/src/gui/ShellSecondScreenTest.cpp` - the existing two-screen test target (its `main()` writes the
offscreen platform's screen config before `QApplication`, so the case runs over TWO real screens: "one" at 0,0 and
"two" at 900,0, 800 x 800 each, a 100 px gap). The lane's build tree cannot gain a new CMake target (the cmake
shim refuses to reconfigure: `build-1-red.log` EXIT=2, "No rule to make target"), so the regression lives where the
two-screen prerequisite already is. New slots and helpers:

| Path | Test | What it proves |
| --- | --- | --- |
| The reported case (failure path) | `aToolWindowOnARemovedMonitorOpensOnTheNearestScreen` (`:310`) | A place saved on "HDMI-3" 200 px right of screen "two", so no screen holds its centre: the REAL View > Project Notes `QAction` (`projectNotesEntry`, `:141`, the menu entry `MainWindow::floatingWindowActions` installs and `updateViewMenu` adds) is triggered, and the window lands on screen "two" at exactly `toolwindows::fitted(was, roomOn(two))`. Before the fix it landed on "one". |
| Normal path - the saved screen is still connected | `aConnectedScreenIsUsedBeforeItsNeighbour` (`:340`) | The named screen wins even when the centre is over the primary; a centre under a screen opens there (`screenAt`). |
| Normal path - the rule itself | `theNearestConnectedScreenWinsOverThePrimary` (`:331`) | A centre outside every screen nearer "two" resolves to "two", with a screen name and with none. |
| The other direction (not "always the non-primary") | `aPlaceNearerThePrimaryStillUsesThePrimary` (`:348`) | A centre beside "one" resolves to "one". |
| Sibling caller | `theMainWindowsPlaceTakesTheSameNearestScreen` (`:357`) | `mainwindowgeometry::placement` fits the same off-every-screen place into "two" and not into "one". |
| Exhaustion | existing `ShellHomesTest::aToolWindowIsFittedIntoItsScreen` + `toolwindows::fitted` cases | nothing new to exhaust: no counter, queue or budget was added, and a window larger than the screen is still bounded by `fitted`. The empty-screen-list branch (`nearest == nullptr` -> `primaryScreen()`) cannot be reached in this process because `QGuiApplication` always reports the two platform screens; it is one line, and its old behaviour is kept. |
| Reconfiguration | the two-screen fixture itself | `screenFor` reads `QGuiApplication::screens()` on every call, so a monitor being removed between two calls is exactly what the new slot drives (one saved place naming a screen that is not there). No state is cached or persisted. |
| Audio thread | not involved | `ToolWindowMemory.cpp` is called from widget show/placement code only (`SubWindow::setVisible`, `MainWindow` start); the diff adds `QRect`/`QScreen::geometry()` reads and `std::hypot` arithmetic, no allocation, lock, wait, I/O or signal, and touches no process/play/render function. |
| Supported platforms | product change | `QScreen::geometry()`, `QRect`, `QList`, `std::max`, `std::hypot` are Qt 5.15 and C++20/MSVC; no Qt-6-only API, no `windows.h` name, no `std::filesystem`. The two-screen *test fixture* has the same prerequisite as the existing `ShellSecondScreenTest`: the offscreen platform's `configfile` (Qt 6 here; measured this session that Qt 5.15.19's offscreen plugin ignores it and makes one 800x600 screen, `probe-qt5-screens.log`), which is why the slots join that target rather than a new one. |

## Commands (EXIT codes copied from this session's logs)

`<wt>` = this worktree, `<L>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-188.r1/logs`.

| Step | Command | EXIT |
| --- | --- | --- |
| A new CMake target at base (the lane's build tree refuses reconfiguration) | `cmake --build build --target ToolWindowMemoryTest -j4 > <L>/build-1-red.log` | **2** ("No rule to make target"; the shim also refused `cmake -S . -B build`: `configure-1.log` EXIT=97) |
| Build the real app at base | `cmake --build build --target zene -j4 > <L>/build-2-red.log` | 0 |
| First test build (two compile errors in the new code, not the product) | `cmake --build build --target ShellSecondScreenTest -j4 > <L>/build-3-red-test.log` | 2 (`floatingWindowActions()` is private; `grabWindow` needs a non-const `QScreen`) |
| Test build at base, after correcting those | `cmake --build build --target ShellSecondScreenTest -j4 > <L>/build-4-red-test.log` | 0 |
| RED - the case alone, no product change | `cd build/tests && ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-1-red.log` | **1** (`Compared QObject pointers are not the same`, `Loc: ShellSecondScreenTest.cpp(318)`) |
| Rebuild with the evidence capture | `... -target ShellSecondScreenTest -j4 > <L>/build-5-red-test.log` | 0 |
| RED again, with the picture | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/removed-monitor-without-fix ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-2-red.log` | **1** (same failure; screen "one" holds the window, screen "two" is empty) |
| GREEN build (fix + `zene` + the shared-header targets) | `cmake --build build --target zene ShellSecondScreenTest ShellHomesTest MainWindowGeometryTest -j4 > <L>/build-6-green.log` | 0 |
| GREEN - the whole two-screen test | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/removed-monitor-with-fix ./ShellSecondScreenTest > <L>/test-3-green.log` | **0** (`Totals: 11 passed, 0 failed`) |
| Rebuild after the capture became one desktop image | `... -target ShellSecondScreenTest -j4 > <L>/build-7-green-shot.log` | 0 |
| GREEN - the case alone, with the evidence picture | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/tool-window-nearest-screen-after.png ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-6-shot-after.log` | **0** (3 passed) |
| Build the final product change (the per-axis gap computed in `qint64`) | `cmake --build build --target zene ShellSecondScreenTest ShellHomesTest MainWindowGeometryTest ShellTest ShellFloatButtonTest ShellLayoutTest -j4 > <L>/build-11-final.log` | 0 |
| GREEN on the final fix | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/tool-window-nearest-screen-after.png ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-11-final-green.log` | **0** (3 passed) |
| Test comment corrected; test rebuilt and re-run | `cmake --build build --target ShellSecondScreenTest -j4 > <L>/build-14-comment.log`; `... ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-15-comment-green.log`; family `> <L>/test-16-family.log` | 0; **0** (3 passed); **0** (6/6) |
| 4b diff (final) | `git diff 8e48d6bd35..HEAD -- src/gui/ToolWindowMemory.cpp include/ToolWindowMemory.h > <L>/fix.patch` | DIFF_EXIT=**0** (65 lines; product files only) |
| 4b revert | `git apply -R <L>/fix.patch` | REVERT_EXIT=**0** |
| 4b build without the fix | `cmake --build build --target zene ShellSecondScreenTest -j4 > <L>/build-17-reverted.log` | 0 |
| 4b run without the fix | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/tool-window-nearest-screen-before.png ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-17-reverted-red.log` | **1** (`landed` != `m_twoScreen`, `Loc: ShellSecondScreenTest.cpp(326)`) |
| 4b reapply | `git apply <L>/fix.patch` | APPLY_EXIT=**0** |
| 4b build with the fix | `cmake --build build --target zene ShellSecondScreenTest ShellHomesTest MainWindowGeometryTest -j4 > <L>/build-18-reapplied.log` | 0 |
| 4b run with the fix | `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/tool-window-nearest-screen-after.png ./ShellSecondScreenTest aToolWindowOnARemovedMonitorOpensOnTheNearestScreen > <L>/test-18-green.log` | **0** (3 passed) |
| Family targets | `cmake --build build --target ShellTest ShellFloatButtonTest ShellLayoutTest -j4 > <L>/build-10-family-targets.log` | 0 |
| Family run (final tree) | `cd build/tests && ctest -R '^(ShellSecondScreenTest\|ShellHomesTest\|ShellLayoutTest\|ShellTest\|ShellFloatButtonTest\|MainWindowGeometryTest)$' --output-on-failure > <L>/test-19-family.log` | **0** (`100% tests passed out of 6`) |
| GUI harness (the real app, socket) | `cd <L> && ZENE_TESTS_DIR=<wt>/tests python3 gui-drive-toolwindow.py <wt>/build/zene <L>/shots > <L>/gui-1.log` | **0** (5/5 checks) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <L>/gates-1.log` | **0**, `RESULT: PASS` (8 PASS, 0 FAIL) |

## GUI evidence

The entry point is View > Project Notes (the `QAction` with `floatingWindow = project_notes`, dispatching
`window.toggle`), and what the fix changes is which screen the window takes - so the picture is the two screens as
one desktop, captured inside the test by `shoot()` (`ShellSecondScreenTest.cpp:371`) after the real `QAction` was
triggered, behind `ZENE_TOOL_WINDOW_SHOT`.

- `shots/tool-window-nearest-screen-after.png` (1700 x 800, sha256
  `0c4982eff2217c1c5f1d9d6c04e264abac3732b925523e5390626312993d2fcf`) - WITH the fix: the Project Notes window
  ("Enter project notes here", the notes toolbar) sits at x = 1280, in the right half, screen "two". Driver:
  `cd build/tests && ZENE_TOOL_WINDOW_SHOT=<L>/shots/tool-window-nearest-screen-after.png ./ShellSecondScreenTest
  aToolWindowOnARemovedMonitorOpensOnTheNearestScreen`, EXIT 0 (`test-18-green.log`).
- `shots/tool-window-nearest-screen-before.png` (1700 x 800, sha256
  `87caaae9b1d29d959c25c6b4055dfa3db26c6e7d2c17fa3d468c6e4d7209a711`) - the SAME test and picture with only the
  product hunks reversed (`fix.patch`): the window sits at x = 380, in the left half, the primary screen - the
  finding. Driver as above with `...-before.png`, EXIT 1 (`test-17-reverted-red.log`).
- `shots/tool-window-project-notes-app.png` (420 x 320, sha256
  `e5d8faaaa91af2c8a4b8c9c71097f2cf2ed3ef821fba0256f1beed29a772a421`) - the real `zene` over the control socket,
  rendered by the product's own `window.screenshot` (`window: "active"`): after `settings.set
  {"key":"ui/tools.geometry", "value": <the place on the unplugged HDMI-3>}` and
  `window.toggle {"editor":"project_notes"}` the Project Notes window is open, and `window.get_state` reports it -
  5/5 checks, `gui-1.log` EXIT 0.

The picture that carries the claim is the pair: the same driven action leaves the window in the right half with the
fix and in the left half without it. The socket run shows the same window opened by the product's own command
surface; the screen it takes there is the rule the test asserts (no socket command reports a floating window's
geometry, and adding one for a bug fix is forbidden).

## Self-check

Answered against `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> new-p17-188`, run on this branch
after every commit of this job; each run printed every mechanical item PASS and `RESULT: PASS - submit` (the run
folder's `submit-*.log`).

- **ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED without any product edit: `test-1-red.log` EXIT=1; with the picture: `test-2-red.log` EXIT=1
  (`Actual (landed): QScreen/0x563880550ec0`, `Expected (m_twoScreen): QScreen/0x563880551340`,
  `Loc: [../../tests/src/gui/ShellSecondScreenTest.cpp(318)]`). 4b with only the product hunks reversed
  (`git apply -R fix.patch`, REVERT_EXIT=0, rebuilt `build-17-reverted.log` EXIT=0): `test-17-reverted-red.log`
  EXIT=1 at line 326. Restored (`git apply fix.patch`, APPLY_EXIT=0, rebuilt `build-18-reapplied.log` EXIT=0):
  `test-18-green.log` EXIT=0, and the whole family `test-19-family.log` EXIT=0, 6/6. The fix itself was rebuilt and
  re-proven after a `qint64` hardening of the same expression and after a test comment correction
  (`build-11-final.log`/`test-11-final-green.log`, `build-14-comment.log`/`test-15-comment-green.log`, all EXIT 0);
  the RED/GREEN pair above is the final committed product code and test file.
- **ASK: the test is deterministic - no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** No clock, sleep, timer or thread: `QAction::trigger()` runs the View menu entry's lambda synchronously
  (`MainWindow.cpp:1479` -> `dispatchWindowToggle` -> `ControlRegistry::invoke` -> `toggleWindow` ->
  `SubWindow::setVisible` -> `floatOut`), so the window is placed and visible when `trigger()` returns; the only
  wait is `QTest::qWaitForWindowExposed` (event-driven) before the render. The seam is the product's own
  `QGuiApplication::screens()` over the offscreen platform's configfile fixture (the same seam
  `ShellSecondScreenTest` and its tear-off slots already use), the injected values are the two written screen
  rectangles and the saved `ui/tools.geometry` JSON. The picture is behind an env var and decides nothing.
- **ASK: the fix is at the cause and complete - every caller and sibling checked and consistent.** The cause is
  `screenFor`'s last line; it is the single place any of the three callers asks which screen a remembered place
  belongs to (`SubWindow.cpp:392`, `MainWindowGeometry.cpp:77`, `ShellFloating.cpp:289`), so fixing it fixes all
  three. Two are asserted by name (the tool-window slot, `theMainWindowsPlaceTakesTheSameNearestScreen`); the
  pop-out path is covered by its existing slots, which all pass. The tie rule is "the first of equally near
  screens", which is stable for a fixed `screens()` order, and a screen containing the centre still wins before
  any distance is computed.
- **ASK: no collateral damage - old projects and saved data load as before, and any limit or check added does not
  hit other callers.** Nothing in the project format is read or written differently: the place lives in the
  personal config (`ui/tools.geometry`, `ui/main.geometry`) and its JSON shape is unchanged, so an old config is
  read exactly as before. No limit, cap or check was added. On a single-screen machine the nearest screen IS the
  primary, so the answer is unchanged; a named screen that is still connected is returned before the rule; a
  centre under a connected screen is returned by `screenAt` before the rule. The only behaviour that changes is
  the intended one for a centre on no screen. `ShellHomesTest` (`fitted`, `keyOf`, no-place cases),
  `MainWindowGeometryTest` and the four tear-off slots of `ShellSecondScreenTest` all pass unchanged.
- **ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code or contract.** Not applicable - the verdict
  is FIXED; the evidence for the defect is the RED runs above, and the contract is `include/ToolWindowMemory.h:50`
  and `include/MainWindowGeometry.h:42`.
- **Realtime, undo and commands:** no process/play/render path is touched (the diff is a GUI placement helper and
  a test); no undo step exists or was added for placement (interface state, not project state); no control command
  was added or changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
- **Registration and gates:** `src/gui/ToolWindowMemory.cpp` and `include/ToolWindowMemory.h` are fork-NEW files
  already listed in `tests/fork-sources.txt` (lines 2486 and 1496); no new file was added, the changed test file
  `tests/src/gui/ShellSecondScreenTest.cpp` is fork-NEW (line 4325) and `tests/CMakeLists.txt` is a build file, so
  no ledger entry is due and both manifests are untouched. `feature_check.py` passed all 8 gates (`gates-1.log`
  EXIT=0).

## Other findings

Not fixed here - different clusters:

- `src/gui/ToolWindowMemory.h:74-77` was the only place that documented the old primary fallback; corrected here
  because it stated the wrong rule. No other site repeats it (`MainWindowGeometry.h` and both type comments always
  said "nearest").
- `src/gui/ShellFloating.cpp:289` passes an empty screen name, so a panel torn off and dropped in the gap between
  two monitors resolves by `screenAt` and now by the nearest screen; that is the documented rule, but the pop-out
  has no test that would notice the difference between "nearest" and "primary" (its gap slot accepts either
  screen). A tighter assertion there is a different cluster's test, not this fix.
- The lane's build tree cannot add a CMake target (cmake shim: "configuring is the parent's job"), so a
  regression that needs its own `main()` cannot be a new file in this lane; recorded here because it shaped where
  this test lives.
