FALSE-POSITIVE

new-p21-212: FALSE-POSITIVE

# Cluster new-p21-212: "clearRebuiltMenu leaks submenu actions"

## Verdict

`clearRebuiltMenu()` does not leak the QAction of a submenu. The finding's premise -
that the action's "parent has moved to the parent menu" - is false in Qt 5 and Qt 6. The
action of a menu is created with the menu as its QObject parent
(`QMenuPrivate::init()`: `defaultMenuAction = menuAction = new QAction(q)`), and adding
an action to another widget does not move ownership (`QWidget::addAction(QAction*)`:
"The ownership of action is not transferred to this QWidget"). So `menu->addMenu(title)`
puts the submenu's own action into the parent menu's action list while the submenu stays
its owner, and `sub->deleteLater()` at `src/gui/LayoutMenu.cpp:51` deletes the action
with the submenu. The `else if` at `:52` covers leaf actions, which
`QMenu::addAction(text)` creates as children of the menu. Nothing leaks. No product code
was changed.

## Evidence (file:line, read this session)

- The function, and the two branches the finding names:
  `src/gui/LayoutMenu.cpp:46-54`. Line 51 is the submenu branch
  (`if (QMenu* sub = action->menu()) { sub->deleteLater(); }`), line 52 the leaf branch
  (`else if (action->parent() == menu) { action->deleteLater(); }`). Line 50 removes the
  action from the menu first, so the loop's copy of `actions()` is not disturbed.
- The contract the function states: `include/LayoutMenu.h:40-42` - "Take every action and
  submenu out of @a menu, each deleted later: a menu that rebuilds itself can be rebuilt
  from one of its own actions (a command its action ran refreshes it), so nothing is
  deleted now." Deleting the submenu deletes its action; `deleteLater` (not `delete`) is
  what lets a rebuild run from inside one of its own actions.
- Where the Window Layouts submenus come from: `src/gui/LayoutMenu.cpp:155-157`
  (`addReplace(menu->addMenu(QMenu::tr("Replace")), names)` and the two `addNamed(...)`
  calls) - `QMenu::addMenu(const QString&)`, a submenu the menu owns. Their entries are
  made with `sub->addAction` / `addCommandAction(sub, ...)`
  (`src/gui/LayoutMenu.cpp:89-101` (entries at `:95`), `:107-115` (at `:112`), `src/gui/CommandRun.cpp:152-163`), so they
  are children of the submenu. The other entries are `menu->addAction(...)`
  (`src/gui/LayoutMenu.cpp:76-81`, `:124-140` (at `:128`)) - children of the menu, which line 52
  deletes.
- Qt's ownership rules, from the Qt 6 documentation
  (https://doc.qt.io/qt-6/qmenu.html#addMenu-1, https://doc.qt.io/qt-6/qwidget.html#addAction,
  https://doc.qt.io/qt-6/qobject.html#dtor.QObject):
  - `QMenu::addMenu(const QString &title)`: "The menu takes ownership of the menu."
  - `QWidget::addAction(QAction *action)`: "The ownership of action is not transferred to
    this QWidget."
  - `QObject::~QObject()`: "Destroys the object, deleting all its child objects."
- Where the action's parent actually is, in Qt's own source (`QMenuPrivate::init()`):
  `defaultMenuAction = menuAction = new QAction(q);` - Qt 5.15,
  https://raw.githubusercontent.com/qt/qtbase/5.15/src/widgets/widgets/qmenu.cpp, and
  Qt 6 dev, https://raw.githubusercontent.com/qt/qtbase/dev/src/widgets/widgets/qmenu.cpp.
  `QMenu::menuAction()` returns that action, and `QMenu::addMenu(const QString&)` is
  `new QMenu(title, this)` plus `addAction(menu->menuAction())` - which, per the rule
  above, leaves it owned by the submenu.
- Siblings and callers checked (definition of done, item 3). `clearRebuiltMenu` has four
  callers, and three of them put submenus into the menu they clear, so all three were
  checked against the verdict:
  - `src/gui/LayoutMenu.cpp:144` (in `rebuild`), submenus at `:155-157` - the finding's path.
  - `src/gui/MacroMenu.cpp:77` (in `MacroMenu::refresh`), submenus at `:141`
    (`addMenu(tr("Keep Workflows"))`; its `QActionGroup` is created with that submenu as
    parent, so it goes with it).
  - `src/gui/RecordLaunchMenus.cpp:153` (in `fillWorkflowBinding`), submenus at `:174`
    (`QMenu* one = menu->addMenu(label)`).
  - `src/gui/WorkspaceMenus.cpp:126` (in the `aboutToShow` lambda of `replaceMenu`) adds
    plain actions only (`:131`); its submenu is built at `:123`. So the submenu branch is
    not even reached there, and the leaf branch handles every entry.
  No caller hands `clearRebuiltMenu` a menu into which it inserted an externally owned
  `QMenu` (the Qt case where `addMenu(QMenu*)` does not take ownership). The one
  `addMenu(QMenu*)` in the tree, `src/gui/ChainPresetMenu.cpp:130`, is in a file that does
  not call `clearRebuiltMenu`.

## Measured on this machine (Qt 6.12.0, QT_QPA_PLATFORM=offscreen)

Two throwaway probes, built with g++ against the Qt the product links
(`qmake6 -query QT_VERSION` -> `6.12.0`, `logs/probe-6-qt-version.log`), both driven from
the run's own scratch directory, no product file touched:

1. Ownership, and the fate of the action (`logs/probe-2-run.log`, source
   `logs/probe-3-source-ownership.cpp`):

```
leaf parent is menu: 1
submenu parent is menu: 1
menuAction parent is submenu: 1
menuAction parent is menu: 0
menuAction menu() is submenu: 1
actions left on menu right after clear: 0
leaf destroyed: 1
submenu destroyed: 1
submenu action destroyed: 1
submenu leaf destroyed: 1
second menu emptied: 1 (actions left 0)
RUN_EXIT=0
```

2. The finding's actual claim - "the Window Layouts menu is rebuilt repeatedly, one QAction
   per saved-layout submenu leaks each time" (`logs/probe-5-repeat-run.log`): ten rebuilds
   in the shape of `LayoutMenu::rebuild`, three submenus each, every submenu action held in
   a `QPointer`, deferred deletes drained with
   `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)`:

```
rebuilds: 10, submenu actions tracked: 30, cleared: 10, still alive (leaked): 0
RUN_EXIT=0
```

3. Sensitivity control for that meter (`logs/probe-8-leaky-run.log`, source
   `logs/probe-9-leaky-source.cpp`): the same probe with the submenu `deleteLater` removed.
   It reports the leak and fails, so a leak would not have gone unnoticed:

```
rebuilds: 10, submenu actions tracked: 30, cleared: 10, still alive (leaked): 30
RUN_EXIT=1
```

4. The real product path, in the existing test file for the area. I added a temporary
   private slot to `tests/src/gui/ShellHomesTest.cpp` that saves two layouts in the
   config, calls `LayoutMenu::populate(&menu)`, then rebuilds five times through the
   menu's own `aboutToShow` signal (`QMetaObject::invokeMethod(&menu, "aboutToShow",
   Qt::DirectConnection)` - what `QMenu::popup` emits), holding the "Replace" action of
   each generation in a `QPointer` and comparing the menu's action count against the first
   build. It passed, and it was reverted before the commit (the report-only commit leaves
   `tests/` untouched; see Self-check):

```
PASS   : ShellHomesTest::probeARebuiltLayoutMenuLeavesNoActionBehind()
Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 526ms
EXIT=0
```

## Why I did not apply the finding's fix

Both suggested fixes are wrong here. "deleteLater the submenu action as well" queues a
delete for a child the submenu already owns: at best it is a no-op, at worst it deletes an
action the submenu's destructor also deletes (Qt cancels the pending event, so today it is
harmless but dead code in a hot rebuild path). "Reset its parent before deleting the
submenu" would orphan the action from its owner - the exact leak the finding describes -
because the parent menu does not own it (`QWidget::addAction`: ownership is not
transferred). The code is right as it stands, including the `action->parent() == menu`
guard on line 52, which keeps `clearRebuiltMenu` from deleting an action it does not own.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-212.r1/logs`.

| # | Command | Result |
| --- | --- | --- |
| 1 | `g++ -std=c++20 -fPIC probe_menuactions.cpp -o probe_menuactions $(pkg-config --cflags --libs Qt6Widgets) > .../logs/probe-1-build.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` |
| 2 | `QT_QPA_PLATFORM=offscreen ./probe_menuactions > .../logs/probe-2-run.log 2>/dev/null; echo RUN_EXIT=$?` | `RUN_EXIT=0`, output in the table above |
| 3 | `g++ -std=c++20 -fPIC probe_repeat.cpp -o probe_repeat ... > .../logs/probe-4-repeat-build.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0` |
| 4 | `QT_QPA_PLATFORM=offscreen ./probe_repeat > .../logs/probe-5-repeat-run.log 2>/dev/null; echo RUN_EXIT=$?` | `RUN_EXIT=0`, 30 tracked / 0 leaked |
| 5 | `g++ ... probe_repeat_leaky.cpp ... > .../logs/probe-7-leaky-build.log 2>&1; echo BUILD_EXIT=$?` (same probe, submenu delete removed) | `BUILD_EXIT=0` |
| 6 | `QT_QPA_PLATFORM=offscreen ./probe_repeat_leaky > .../logs/probe-8-leaky-run.log 2>/dev/null; echo RUN_EXIT=$?` | `RUN_EXIT=1`, 30 leaked (expected: the meter sees a leak) |
| 7 | `cmake --build build --target ShellHomesTest -j4 > .../logs/build-3-shellhomes.log 2>&1; echo BUILD_EXIT=$?` (with the temporary probe slot) | `BUILD_EXIT=0` |
| 8 | `cd build/tests && ctest -R ShellHomesTest --output-on-failure > .../logs/test-7-shellhomes-probe.log 2>&1; echo EXIT=$?` | `EXIT=0`, `1/1 Test #480: ShellHomesTest ... Passed` |
| 9 | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ShellHomesTest probeARebuiltLayoutMenuLeavesNoActionBehind > .../logs/test-8-shellhomes-probe-single.log 2>&1; echo EXIT=$?` | `EXIT=0`, `PASS : ShellHomesTest::probeARebuiltLayoutMenuLeavesNoActionBehind()` |
| 10 | temporary probe slot reverted (`git diff` empty), then `cmake --build build --target ShellHomesTest -j4 > .../logs/build-10-shellhomes-clean.log 2>&1; echo BUILD_EXIT=$?` | `BUILD_EXIT=0`, `[100%] Built target ShellHomesTest` |
| 11 | `cd build/tests && ctest -R ShellHomesTest --output-on-failure > .../logs/test-11-shellhomes-clean.log 2>&1; echo EXIT=$?` | `EXIT=0`, `1/1 Test #480: ShellHomesTest ... Passed` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-212 > .../logs/gate-12-feature-check.log 2>&1; echo EXIT=$?` | `EXIT=0`, every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length), `RESULT: PASS` (log `gate-12-feature-check.log`) |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-212 new-p21-212 > .../logs/check-13-submit.log 2>&1; echo EXIT=$?` | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-212 > .../logs/check-14-submit-postcommit.log 2>&1; echo EXIT=$?` (run after the report commit below) | `EXIT=0`, `RESULT: PASS - submit`, no FAIL and the five ASK items answered in Self-check. The same command before the commit (`check-13-submit-precommit.log`) gave `EXIT=1` with exactly two FAILs - `commits on the branch - nothing committed since the base` and `working tree clean - ?? docs/qwen-fixes-2026-10/cluster-new-p21-212.md` - both resolved by the commit. |

Step 4b of the procedure (reverse the product patch, rebuild, RED/GREEN) does not apply:
there is no product patch to reverse, because the verdict is FALSE-POSITIVE. The
equivalent proof here is the sensitivity control in rows 5-6: the same detector run
against a leaky `clearRebuiltMenu` reports 30 leaked actions and exits 1, and against the
shipped one reports 0 and exits 0.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it
  (exit codes):** not applicable - there is no product change. For the same reason no test
  was committed: a test that passes without a fix is not a regression test. What I ran
  instead: the probe in row 9 passed against the shipped code (`EXIT=0`), and the
  sensitivity control in rows 5-6 shows the same `QPointer` meter fails (`EXIT=1`, 30
  leaked) when the submenu's `deleteLater` is removed. So the meter is sound; the code is
  not leaking.
- **The test is deterministic:** yes. No sleeps, no wall-clock timing, no threads: the
  deferred deletes are drained explicitly with
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` (the same seam
  Qt's own `QTest` uses), the layout data is a fixed config string, and the probes inject
  nothing time-dependent. The product-path probe drove the menu's real `aboutToShow`
  signal by name, not by waiting for a show.
- **The fix is at the cause and complete - every caller and sibling checked:** there is no
  fix. All four callers were read and are listed under Evidence; three of them build their
  submenus with `menu->addMenu(title)` (LayoutMenu.cpp:155-157, MacroMenu.cpp:141,
  RecordLaunchMenus.cpp:174) and one adds plain actions only (WorkspaceMenus.cpp:126-131).
  None inserts an externally owned `QMenu` into a menu it later clears, which is the only
  case where the submenu branch could delete something it does not own.
- **No collateral damage:** no product, test, data or registration file changed. The commit
  for this report touches `docs/qwen-fixes-2026-10/cluster-new-p21-212.md` only, so saved
  layouts, old projects and every caller behave exactly as before.
- **FALSE-POSITIVE evidence (file:line or the intended contract):**
  `src/gui/LayoutMenu.cpp:51` with `src/gui/LayoutMenu.cpp:52`;
  `include/LayoutMenu.h:40-42`; Qt's `QMenu::addMenu(const QString&)` ownership,
  `QWidget::addAction` non-transfer and `QObject::~QObject` child deletion (documentation
  links above); Qt's `QMenuPrivate::init()` source in 5.15 and 6; and the measured result
  on this box's Qt 6.12.0 (`logs/probe-2-run.log`, `logs/probe-5-repeat-run.log`).
- **Sibling commands in the command files you changed:** no command file changed, so there
  is no sibling set to check. `window.layout_*` and the `workflow.*` menus are untouched.

## Other findings

- `clearRebuiltMenu` removes an action from the menu but deliberately leaves it alive when
  the action is owned by something other than the menu
  (`src/gui/LayoutMenu.cpp:52` tests `action->parent() == menu`). Today no caller does
  that, so it is not a defect; if a future caller inserts a shared action (the
  `QMenu::addMenu(QMenu*)` case, which does not take ownership), the action would be
  hidden from the menu and left to its real owner. Worth a comment in that branch rather
  than a behaviour change, and I did not change it here.
- The finding's "fix" line suggests the author assumed `QMenu::addMenu` reparents the
  action. `QMenu::addMenu(QMenu *menu)` does say "This menu does not take ownership of
  menu", which reads as if ownership moved somewhere; the ownership of the *menu action*
  is a separate matter and stays with the submenu in both Qt 5 and Qt 6.
