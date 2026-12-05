FIXED

# Collaborate panel opens clipped at the screen edges (gui-1201, B09)

## Verdict: REAL

The panel is a `Qt::Tool` created and shown without a place of its own: before this change
`src/gui/CollabPanel.cpp:100` was `if (panel.isNull()) { panel = new CollabPanel(parent); }` followed by a bare
`panel->show()` (`:101`). The window system then laid the panel's frame out at the main window's origin. The
regression test measured it on this branch, one click on the real `Edit > Collaborate...` action, offscreen screen
`QRect(0,0 800x800)` and main window frame `QRect(-2,-2 851x804)`:

```
panel QRect(2,2 528x307) frame QRect(0,0 532x311)          (logs/test-1-red-base.log, EXIT=8)
```

The frame's top-left is exactly the screen origin: its title bar and left border are outside the usable area, which
is the reported clipping. The finding is REAL, not a single-screenshot artefact.

## Fix, at the cause

* `src/gui/CollabPanel.cpp:63-71` — `panelPlacement(home, area, size)`: the panel's own size centred over the main
  window's frame, bounded to and fitted inside the screen's available geometry with the product's 32 px
  title-bar room. It calls `toolwindows::fitted` (`ToolWindowMemory.cpp:116-123`), the rule every other placed
  window already uses (`MainWindowGeometry.cpp:73-80`), so a window is never placed under the title bar.
* `src/gui/CollabPanel.cpp:100-112` — on first creation: `adjustSize()`, then `setGeometry(panelPlacement(...))`
  before `show()`. Setting the place marks the window moved, so the window manager uses it instead of choosing a
  corner. Later `collab.show_panel` calls keep the place, so a panel the user moved is not snapped back.
* `include/CollabPanel.h:49-50` — the doc line now says "over the main window, fitted inside the screen with room
  above it for its title bar" instead of "beside the main window".

Measured with the fix, same test (`logs/test-6-green-proof.log`, TEST_EXIT=0):

```
panel QRect(159,246 528x307) frame QRect(157,244 532x311)
```

## Regression test

`tests/src/gui/CollabPanelTest.cpp:149-174`, `theMenuOpensThePanelInsideTheScreen`. It deletes any panel an earlier
case made (this is a *first* open), puts the main window over the screen, triggers the real
`Edit > Collaborate...` `QAction` (`collaborate->trigger()`, `:160`) and asserts the panel's frame top-left is
inside the screen with title-bar room and its whole client is inside the available area (`:168-172`). It also logs
the measured rectangles. No skip, no sleep, no timer.

The first green attempt failed because the assertion demanded the whole frame inside the area: the theme's 2 px
right frame border then sat at x=801 on the 800 px screen. The product's own placement rule (`fitted`, shared with
the tool windows and the main window) bounds the *client* and keeps the title bar reachable; the assertion was
narrowed to exactly that contract (`logs/test-2-green.log`, EXIT=8, superseded).

## Test matrix

| Path | What is exercised | Result |
|---|---|---|
| Normal | Fresh session, `Edit > Collaborate...` (real QAction) → panel frame on-screen with title-bar room | PASS with fix; RED without (exit 8) |
| Reconfiguration | Second `collab.show_panel` keeps the place; a moved panel is not re-placed (placement runs at creation) | Existing `theCommandShowsThePanel` (two calls, one window) PASS |
| Headless / agent | Offscreen session still opens the panel; no `requires: display` regression | Existing `theEditMenuOpensThePanelInAHeadlessSession` PASS |
| Failure | No main window: `showCollabPanel` still answers typed `requires` (`CollabPanel.cpp:99`), untouched | `MenuRefusalNoticeTest` PASS |
| Exhaustion | Screen smaller than the panel's layout minimum: `panelPlacement` bounds the requested size, Qt enforces the layout minimum; the top-left stays on-screen. Not assertable here (the offscreen platform offers one 800x800 screen) | Not asserted; stated, not claimed |
| Audio thread | GUI-only change; no audio-path code touched | `git diff` shows no process/render file |
| Platforms | `QWidget::screen()` (Qt 5.14+), `QScreen::availableGeometry()`, `QSize::boundedTo`, `QRect::adjusted` — all Qt 5.15 | Builds here with the repo's Qt 6; no Qt-6-only call |

## Commands and exit codes (logs in `.../gui-1201-menu-edit-collaborate-b09-005dcb217181.r1/logs/`)

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure` (baseline, before any change) | `test-0-baseline.log` | 0 |
| 2 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure -V` (test added, product at base) | `test-1-red-base.log` `EXIT=8` | 8 |
| 3 | `cmake --build build --target CollabPanelTest -j4` (with the fix) | `build-7-green-proof.log` `BUILD_EXIT=0` | 0 |
| 4 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure -V` | `test-6-green-proof.log` `TEST_EXIT=0` | 0 |
| 5 | `git diff -- src/gui/CollabPanel.cpp include/CollabPanel.h > logs/fix.patch` | `step-4b-b.log` `DIFF_EXIT=0` (31 insertions, 2 deletions) | 0 |
| 6 | `git apply -R logs/fix.patch` | `step-4b-c.log` `REVERT_EXIT=0` (product diff empty; test still changed) | 0 |
| 7 | `cmake --build build --target CollabPanelTest -j4` | `build-8-red-proof.log` `BUILD_EXIT=0` | 0 |
| 8 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure -V` | `test-7-red-proof.log` `TEST_EXIT=8` | 8 |
| 9 | `git apply logs/fix.patch` | `step-4b-d.log` `RESTORE_EXIT=0` | 0 |
| 10 | `cmake --build build --target CollabPanelTest -j4` | `build-7-green-proof.log` `BUILD_EXIT=0` | 0 |
| 11 | `cd build/tests && ctest -R '^CollabPanelTest$' --output-on-failure -V` | `test-6-green-proof.log` `TEST_EXIT=0` | 0 |
| 12 | `cmake --build build --target zene CollabPanelTest MenuRefusalNoticeTest CollabTransportTest -j4` | `build-9-family.log` `BUILD_EXIT=0` | 0 |
| 13 | `cd build/tests && ctest -R '^(CollabPanelTest\|MenuRefusalNoticeTest\|CollabTransportTest)$' --output-on-failure` (3/3 passed) | `test-8-family.log` `TEST_EXIT=0` | 0 |
| 14 | `TERRA_GUI_STATE=<logs>/gui-state.json venv/bin/python ux-sweep/gui.py start build/zene --size 1600x1000` plus the driven steps (below), one orchestrated run | `gui-harness-run5.log` `GUI_RUN_EXIT=0` | 0 |
| 15 | `window.screenshot {"window":"active"}` through the control socket (`gui-screenshot.py`) | `gui-14-window-screenshot.log` `EXIT=0` | 0 |
| 16 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-logs python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` `FEATURE_CHECK_EXIT=0` | 0 |

## GUI harness and the driven entry point

The driver (`logs/gui-drive.py`) starts Zene on a private Xvnc screen 1600x1000, clicks the real **Edit** menu
bar, presses Down to open it, and clicks the **Collaborate...** row; it never calls `collab.show_panel`. It waits on
production state (the Edit popup painting an accent row, then the `Collaborate` window existing), not on a clock.

* `gui-harness-run5.log`: `probe 0: menu painted=True`; `panel {'title': 'Collaborate', 'x': 535, 'y': 346,
  'w': 528, 'h': 307}` on the 1600x1000 screen; `GUI_RUN_EXIT=0`.
* `logs/gui-8-panel-window.png` — the control socket's `window.screenshot`, 528x307, the panel exactly as the
  clicked menu item leaves it (Host..., Stop hosting, role, Copy invite, Copy LAN invite, invite field,
  Join/Leave/Re-sync). `sha256 9a8dceda9f192b665148621c7b446983c45936d64903aae88c525dca5211071f`.
* `logs/gui-7-panel.png` — the whole screen with the panel at 535,346, clear of every edge.
  `sha256 5f3cfd9a132a87db51be1448d287b6daf7dff316a7e8ecc40e27f30fc2b45a56`.

Earlier driver runs exited 1 while the driver's menu probe was being fixed (`gui-harness-run{2,3,4}.log`): this
screen has no window manager, so the first Alt+E only focuses the menu bar, and the splash swallowed the earliest
keys. Those are driver obstacles, not product failures; run 5 is the recorded one.

## Gates

```
feature-check kads-gui-1201-menu-edit-collaborate-b09-005dcb217181 (base 005dcb217, 5 changed files)
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
RESULT: PASS
FEATURE_CHECK_EXIT=0
```

(`logs/feature-check-1.log` is the same run before the ledger line and this report existed; `feature-check-2.log`
is the final one, `FEATURE_CHECK_EXIT=0`.)

No new file. `src/gui/CollabPanel.cpp` and `include/CollabPanel.h` are fork-NEW (`tests/fork-sources.txt:2368`
and `:1112`), so they need no ledger entry; `tests/src/gui/CollabPanelTest.cpp` is inherited, and its change is
declared in `tests/upstream-modifications.txt:6310` with this cluster's reason.

## Self-check

**? The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes. `git diff -- src/gui/CollabPanel.cpp include/CollabPanel.h > logs/fix.patch` `DIFF_EXIT=0`
(`step-4b-b.log`); `git apply -R logs/fix.patch` `REVERT_EXIT=0`, product diff empty (`step-4b-c.log`); rebuild
`BUILD_EXIT=0` (`build-8-red-proof.log`); `ctest -R '^CollabPanelTest$'` `TEST_EXIT=8` with
*"the panel opens clipped: its frame 0,0 532x311 is not inside the screen 0,0 800x800 with room for its title
bar"* (`test-7-red-proof.log`). `git apply logs/fix.patch` `RESTORE_EXIT=0` (`step-4b-d.log`); rebuild
`BUILD_EXIT=0`; `TEST_EXIT=0` (`test-6-green-proof.log`).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No `QTest::qWait`, timer, thread or retry. The test drives the real `QAction` synchronously on the GUI thread
(`collaborate->trigger()`), then reads `panel->frameGeometry()` and the offscreen platform's fixed screen
geometry; the same inputs produced the same numbers in every run (frame `0,0` at base in `test-1` and
`test-7`; frame `157,244` with the fix in `test-3`, `test-4`, `test-6`). The only injected state is the main
window's own geometry (`window->setGeometry(area)`) and the screen's fixed available area.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
consistent.**
`showCollabPanel` is the only display path: `src/core/ControlCommandsCollab.cpp:115` (the `collab.show_panel`
handler), `src/gui/MainWindow.cpp:424` (the Edit > Collaborate... action) and `src/gui/shell/ShellToolsMenu.cpp:83`
(Tools > Collaboration) all call it, so all three get the placement. No other `new CollabPanel` exists. The
placement reuses `toolwindows::fitted`/`screenFor` semantics (`ToolWindowMemory.cpp:116-136`), so the panel obeys
the same title-room/fitting rule as the tool windows and the main window; nothing else in those files changed.
The no-main-window refusal (`CollabPanel.cpp:99`) and the headless path are untouched, and the existing tests for
both still pass (`test-8-family.log`, 3/3).

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does
not hit other callers that legitimately exceed it.**
The diff is GUI placement only: no project, save, config or session state is read or written, and a panel's
position is not persisted, so old `.mmp`/`.mmpz` files and their saved window state load as before. No limit or
check was added; `panelPlacement` is file-local and called once, from `showCollabPanel` at first creation. The
join/session regression in the same file still passes (`joinKeepsInviteWhenConnectionFails`), as does the menu
refusal test.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
it.**
Not applicable — the verdict is REAL, with the base measurement `frame 0,0 532x311` on a `0,0 800x800` screen
(`test-1-red-base.log`) and the screenshot report it reproduces.

## Other findings

* The main window's minimum width is 851 px, so on the 800 px offscreen screen the test's own main window frame is
  `-2,-2 851x804`, wider than the screen. That is pre-existing and outside this finding (no real display here is
  that narrow); the panel's placement clamps into the screen regardless.
* The bottom status bar in `gui-7-panel.png` shows "the engine is not addressable yet [engine_starting]" — a
  notice caused by the driver's own `control.ping` while the session was still starting, not by this change.
