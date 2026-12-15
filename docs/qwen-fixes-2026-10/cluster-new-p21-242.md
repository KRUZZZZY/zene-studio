FALSE-POSITIVE

# cluster new-p21-242: "Announcements submenu is added to the same View menu on every call"

The finding says `addAnnouncementsMenu` unconditionally calls `view->addMenu(menu)` after the creation
branch, so repeated calls "append duplicate \"Screen Reader Announcements\" entries".

The call is there (`src/gui/MenuBarExtras.cpp:181`), but it cannot duplicate an entry: `QMenu::addMenu(QMenu*)`
is `addAction(menu->menuAction())`, that is the *same* `QAction` object on every call, and Qt keeps a widget's
action list free of repetitions. Nothing is changed here; no product code was touched.

## Evidence

1. Qt's contract for the call the finding objects to (official Qt 6 docs, `QWidget::addAction`:
   https://doc.qt.io/qt-6/qwidget.html#addAction):

   > A QWidget should only have one of each action and adding an action it already has will not cause the same
   > action to be in the widget twice.

   `QMenu::addMenu(QMenu *menu)` appends `menu->menuAction()`; the second call passes the pointer the View menu
   already holds.

2. Measured on this build (Qt 6.12.0) against the real function, with a temporary probe slot in the area's own
   test file (removed afterwards, `git status` clean; output kept in `test-6.log`):

   ```
   PROBE qt=6.12.0 entries=1 actions=1      addAnnouncementsMenu(&view) twice on one QMenu: one entry
   PROBE height=44 again=44                 the popup is not one row taller after two more calls
   PROBE plain actions=1                    one QAction added twice: Qt keeps one
   PROBE plain control actions=2            control: a different QAction does add a second entry, so the
                                            count above is a real refusal, not a stuck counter
   PROBE rebuilt entries=1 actions=1        clear() then rebuild, twice (the application path): one entry
   ```

3. The one caller in the application starts from an empty menu, so even without Qt's guard there is nothing to
   duplicate: `MainWindow::updateViewMenu` calls `m_viewMenu->clear()` first
   (`src/gui/MainWindow.cpp:1488`) and `addAnnouncementsMenu(m_viewMenu)` once at its end
   (`src/gui/MainWindow.cpp:1537`).

4. The unconditional add is load bearing, not redundant, so the finding's suggested fix ("only call
   `view->addMenu(menu)` inside the creation branch") would be a regression. The submenu's parent is the View menu,
   so it survives `clear()` while no longer being in the menu; `findChild` then skips the creation branch and the
   entry would never come back. Probe assertions in the same run (both passed):

   ```cpp
   rebuilt.clear();
   QVERIFY(rebuilt.findChild<QMenu*>(QStringLiteral("announcementsMenu"), Qt::FindDirectChildrenOnly) != nullptr);
   QCOMPARE(rebuilt.actions().size(), 0);
   ```

   The design is also the documented contract of the function: "Made once as a child of @a view and added to it on
   each call, so a View menu rebuilt as it opens keeps one submenu" (`include/MenuBarExtras.h:46-47`).

5. The behaviour the finding describes is already covered by a test that passes on this branch
   (`tests/src/gui/ItemListButtonsTest.cpp:268`):

   ```cpp
   QCOMPARE(view->findChildren<QMenu*>(QStringLiteral("announcementsMenu")).size(), 1);  // one menu, not one per opening
   ```

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-242.r1/logs`.

| command | EXIT | log |
| --- | --- | --- |
| `cmake --build build --target ItemListButtonsTest -j4` (probe, red-first measurement) | 0 | build-1.log |
| `ctest -R '^ItemListButtonsTest$' --output-on-failure` (from `build/tests`, probe in place) | 0 | test-1.log |
| `./ItemListButtonsTest probeAnnouncementsAddedTwice` (entries=1 actions=1) | 0 | test-2.log |
| `cmake --build build --target ItemListButtonsTest -j4` (probe, Qt-level + rebuild cases) | 0 | build-2.log |
| `./ItemListButtonsTest probeAnnouncementsAddedTwice` (plain, rebuilt cases) | 0 | test-3.log |
| `cmake --build build --target ItemListButtonsTest -j4` (probe, duplicate-add control) | 0 | build-3.log |
| `./ItemListButtonsTest probeAnnouncementsAddedTwice` (control actions=2) | 0 | test-4.log |
| `cmake --build build --target ItemListButtonsTest -j4` (probe, clear-survives-submenu case) | 0 | build-4.log |
| `./ItemListButtonsTest probeAnnouncementsAddedTwice` (rebuilt entries=1) | 0 | test-5.log |
| `cmake --build build --target ItemListButtonsTest -j4` (probe, popup height case) | 0 | build-5.log |
| `./ItemListButtonsTest probeAnnouncementsAddedTwice` (height 44 -> 44) | 0 | test-6.log |
| `git restore tests/src/gui/ItemListButtonsTest.cpp` (probe removed) | 0 | — |
| `cmake --build build --target ItemListButtonsTest -j4` (unmodified tree) | 0 | build-6.log |
| `ctest -R '^ItemListButtonsTest$' --output-on-failure` (from `build/tests`, unmodified tree) | 0 | test-7.log |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-1.log |

The gate table (`gate-1.log`) reports `0 changed files`, every gate `PASS`, `RESULT: PASS`.

`ItemListButtonsTest` on the unmodified tree: "1/1 Test #490: ItemListButtonsTest .............. Passed" and
"100% tests passed out of 1" (test-7.log), so the
existing announcement-menu assertions are green without any change.

## Test matrix (for the verdict, no fix)

- Normal path: one build of the View menu -> one "Screen Reader Announcements" entry (existing test, test-7.log).
- Repeated call without a rebuild (the finding's "when"): one entry, height unchanged (probe, test-6.log).
- Reconfiguration path (the application path, `clear()` then rebuild): one entry (probe `rebuilt`; existing test's
  `findChildren == 1` after two rebuilds).
- Failure / exhaustion: none reachable - the function allocates only its own submenu on the GUI thread and has no
  inputs to exhaust; it does not touch the audio thread, undo or the command registry's command list.
- Platforms: verified with Qt 6.12.0 locally. The Qt 5 build (CI) was not verified on this machine; the Qt 5.15
  `QWidget::addAction` documentation carries the same sentence ("A QWidget should only have one of each action and
  adding an action it already has will not cause the same action to be in the widget twice"), and the application
  path clears the menu before each rebuild either way.

## Self-check

- ASK "the regression test fails with your product change reverted and passes with it": no product change exists,
  so there is no red/green pair to show. The measurement that decides the verdict is the probe run in `test-6.log`
  (EXIT 0) against the unmodified product code: two calls leave one entry and the popup keeps its height. The area's
  existing test (`ItemListButtonsTest.cpp:268`) passes on the unmodified tree (`test-7.log`, EXIT 0).
- ASK "the test is deterministic": no timing, sleeps or races were used anywhere. The probe built a plain `QMenu`
  on the GUI thread, called `addAnnouncementsMenu` a fixed number of times, and counted `QMenu::actions()` plus the
  offscreen `sizeHint().height()`; nothing was injected or awaited.
- ASK "the fix is at the cause and complete, every caller and sibling checked": there is no fix. The callers of
  `addAnnouncementsMenu` are `MainWindow::updateViewMenu` (`MainWindow.cpp:1537`, which clears the menu first at
  `MainWindow.cpp:1488`) and the area tests; no other code adds this submenu. Its siblings in `MenuBarExtras.cpp`
  (`insertBeforeHelp`, `installNavigateMenu`, `addViewZoomMenu`) build their menus on a fresh or empty menu and were
  not touched.
- ASK "no collateral damage": no product, data, limit or check was changed. The full `ItemListButtonsTest` suite
  passes on the untouched tree (`test-7.log`), and `feature_check.py` reports `0 changed files`, every gate PASS
  (`gate-1.log`, EXIT 0).
- ASK "FALSE-POSITIVE: the code (file:line) or the intended contract that shows it": `src/gui/MenuBarExtras.cpp:181`
  adds the same `QAction` on every call, and Qt documents that this cannot repeat the entry
  (https://doc.qt.io/qt-6/qwidget.html#addAction: "A QWidget should only have one of each action and adding an action
  it already has will not cause the same action to be in the widget twice"); the measured result is one entry
  (`test-6.log`). The contract of the function itself is in `include/MenuBarExtras.h:46-47`, the caller clears first
  (`src/gui/MainWindow.cpp:1488`), and `tests/src/gui/ItemListButtonsTest.cpp:268` already asserts one submenu after
  repeated rebuilds.
- ASK "worktree clean": `git status --short` is empty once this report is committed; the probe was removed with
  `git restore tests/src/gui/ItemListButtonsTest.cpp` (EXIT 0).

## Other findings

- The finding's suggested fix would break `View > Screen Reader Announcements` after the first View-menu rebuild
  (see Evidence 4). Anyone changing `addAnnouncementsMenu` must keep the add outside the creation branch.
- The finding text ends "TOTAL: 2 bugs" but the brief carries only BUG 2, so this report gives one verdict. BUG 1 is
  not in this job's scope and was not looked for.
- Unrelated and left alone: nothing else. The temporary probe slot lived only in this session's build of
  `ItemListButtonsTest` and is gone from the tree.
