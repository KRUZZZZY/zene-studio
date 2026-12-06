FIXED

new-p9-426: FIXED

# Cluster new-p9-426: "A parent can delete the stack-allocated shortcut menu"

## Verdict

REAL, fixed in `src/gui/ShortcutsPage.cpp`.

`ShortcutsPage::openRowMenu` built its menu as an automatic variable *and* gave it the page as a
QObject parent, then ran `menu.exec()`, which enters a nested event loop. A QObject parent deletes
its children, so destroying the page during that loop deletes the stack object, and the frame's own
destructor then deletes it a second time. The page is a child of a window that can be destroyed
while the menu is up, so the scenario is reachable in the product, not only in theory.

The fix leaves the stack menu unparented (the documented way to run a context menu) and stops the
frame from touching the page once the loop returns if the page has gone.

## Evidence (file:line, read this session, at base 8e48d6bd3)

- `src/gui/ShortcutsPage.cpp:192` - `QMenu menu(this);`. `menu` is an automatic variable and the
  page (`this`) is its QObject parent.
- `src/gui/ShortcutsPage.cpp:202` - `const QAction* chosen = menu.exec(at);`. Qt documents
  `QMenu::exec(const QPoint&, QAction*)` as "Executes this menu synchronously" and returning "the
  triggered QAction ... or nullptr" (Qt 6 QMenu class reference, `exec`), i.e. a nested event loop;
  every other object in the process keeps running while this frame sits on the stack.
- Qt's ownership contract: "When you create a QObject with another object as parent, it's added to
  the parent's children() list, and is deleted when the parent is." Qt 6, *Object Trees &
  Ownership*, <https://doc.qt.io/qt-6/objecttrees.html>. Read this session over the Qt docs tools.
- There is no `~ShortcutsPage`, so `~QObject` is what runs and deletes `children()`.
- The page is owned by a destroyable window: `src/gui/ControlCommandsShell.cpp:235-238` -
  `auto* page = new gui::ShortcutsPage(window->menuBar(), window); page->setAttribute(Qt::WA_DeleteOnClose);`
  - that is the command `window.shortcuts`, which Help > Keyboard Shortcuts dispatches
  (`src/gui/MainWindow.cpp:575-576`), so the main window owns the page and destroying that window
  destroys the page.
- `src/gui/ShortcutsPage.cpp:203-208` (before the fix) read `this` (`runRow(row)`,
  `runCommand(this, ...)`) after `exec()` returned, so a page destroyed during the loop was also
  used after its death.

Reproduced before the fix (see the RED runs below): destroying the page while its row menu was open
aborted the test process with glibc's `free(): invalid size` - the second, invalid deletion of the
stack object.

## The fix

`src/gui/ShortcutsPage.cpp` only (no header change, one function):

```cpp
	QMenu menu;                       // was: QMenu menu(this);
	...
	QPointer<ShortcutsPage> guard(this);
	const QAction* chosen = menu.exec(at);
	if (!guard) { return; }           // the page went away with its menu open: nothing to run
```

- Unparented, nothing but this frame can destroy the menu: it lives exactly as long as the call,
  popup included. Qt's own context-menu idiom is a `QMenu` with no parent.
- `guard` makes the frame stop at once when the page was destroyed inside `exec()`, instead of
  reading and calling into freed memory.
- Nothing else changes: the same three entries in the same order, the same default action, the same
  `Sort By` submenu, the same `app.help` call, the same disabled states.

## Regression tests (`tests/src/gui/ShortcutsPageTest.cpp`)

Both cases drive the real widget - `QTest::keyClick(table, Qt::Key_F10, Qt::ShiftModifier)`, the
Menu key path `ListTable::keyPressEvent` -> `rowMenuRequested` -> `openRowMenu` - and use one seam:
`RowMenuWatch` is an application event filter that sees the row menu on its own `QEvent::Show`
(accessible name "Shortcut actions") *while* `exec()` is running, records what owns the menu then,
and ends the loop on the loop's next pass with a zero-timeout queued call. No sleep, no elapsed
time, no race: the hook is the widget's own show event, and the loop is ended by a queued callback,
not by a clock.

1. `theRowMenuIsNotOwnedByThePage` - asserts the open row menu's QObject parent is nothing. Fails on
   the old code ("owned by the page"), passes on the new one.
2. `theRowMenuOutlivesThePageThatOpenedIt` - the finding's own scenario: the filter destroys the page
   while the menu is up (`delete m_destroy`), then checks the stack menu was still alive at that
   instant and that the run finishes. On the old code the page's destructor deleted the stack menu:
   `free(): invalid size`, SIGABRT.

The empty list (`row == -1`, filter with no rows) builds the same menu through the same three lines
with the `Run`/reference entries disabled; the existing `thePageEndsItselfFromItsOwnCloseControl`
covers that empty state, and the fix's ownership does not depend on the row.

## Step 4b - the tests catch the bug (logs in `.../new-p9-426.r1/logs`)

`bash logs/final-proof.sh` on the frozen tree, one case per run (log 29):

| Step | Command | EXIT |
| --- | --- | ---: |
| patch out | `git diff -- src/gui/ShortcutsPage.cpp > logs/fix.patch` | 0 |
| | `git apply -R logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene ShortcutsPageTest -j4` (`30-build-reverted.log`) | 0 |
| RED 1 | `./ShortcutsPageTest theRowMenuIsNotOwnedByThePage` (`31-red-case-owner.log`) | 1 |
| RED 2 | `./ShortcutsPageTest theRowMenuOutlivesThePageThatOpenedIt` (`32-red-case-survives.log`) | 134 |
| restore | `git apply logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene ShortcutsPageTest -j4` (`33-build-reapplied.log`) | 0 |
| GREEN 1 | `./ShortcutsPageTest theRowMenuIsNotOwnedByThePage` (`34-green-case-owner.log`) | 0 |
| GREEN 2 | `./ShortcutsPageTest theRowMenuOutlivesThePageThatOpenedIt` (`35-green-case-survives.log`) | 0 |
| GREEN all | `./ShortcutsPageTest` (`36-green-all-cases.log`) | 0 |
| GREEN ctest | `ctest -R '^ShortcutsPageTest$' --output-on-failure` (`37-green-ctest.log`) | 0 |

RED 1: `FAIL! : ... 'watch.owner() == QStringLiteral("nothing")' returned FALSE. (the stack row menu
is owned by the page: destroying it under exec() deletes the stack object)`.
RED 2: `free(): invalid size` / `Received signal 6 (SIGABRT)`.
GREEN all: `Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted` - the nine cases that were
already in the file still pass; the ctest run reports `100% tests passed out of 1`.

## GUI harness and the changed entry point

The fix changes no pixels (a menu's parent is invisible), so the picture documents the entry point
in use: the row menu of the Keyboard Shortcuts page, opened by the Menu key, while it is up.

- Reviewed shell driver, `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py
  ../build/zene logs/gui/shell` (`42-gui-harness.log`): `PASS: shell control-surface driver (every
  check held)`, `GUI_HARNESS_EXIT=0`; its three `window.screenshot` images are in `logs/gui/shell/`
  (sha256 in `logs/45-gui-sha256.txt`).
- The row menu itself, captured inside the regression case:
  `cd build/tests && ZENE_SHORTCUTS_ROW_MENU_SHOT=logs/gui/row-menu.png ./ShortcutsPageTest
  theRowMenuIsNotOwnedByThePage` -> `TEST_EXIT=0` (`44-gui-shot-final.log`), 243 x 104 PNG, sha256
  `e0ef21c102c05c5017268bd7b3f3eda29860f9ebf5f51f5726179d13a5b9a80b`, showing `Run`,
  `Show in the Command Reference` and `Sort By`. The capture first invokes the product's
  `window.screenshot {window: "active"}`; under the offscreen platform `QApplication::activeWindow()`
  stays the main window (the command returned a 1600 x 1000 image of it), so the test falls back to
  the same `QWidget::grab()` the command ends in - the pattern the existing `capture()` helper in
  this file already uses. The image was opened and checked this session.

## Gates

`FEATURE_CHECK_LOG_DIR=logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`43-feature-check.log`), `FEATURE_CHECK_EXIT=0`:

```
feature-check kads-new-p9-426 (base 8e48d6bd3, 2 changed files; logs in .../logs/gates)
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

## Registration

Nothing new to register. `src/gui/ShortcutsPage.cpp` is a fork-new file already listed in
`tests/fork-sources.txt` (and `tests/all-sources.txt`); the test file is already registered
(`tests/CMakeLists.txt`) and already carries its `tests/upstream-modifications.txt` entry. No file
was added, no header changed, and both gates above pass.

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | Menu key on a row -> `rowMenuRequested` -> `openRowMenu` -> menu shown and closed (`theRowMenuIsNotOwnedByThePage`); the entries' own behaviour is the existing suite (`thePageAppliesAShippedKeyboardMap`, `theCustomiseListOffersTheShippedKeyboardMaps`) |
| failure (the finding) | page destroyed while `exec()` runs (`theRowMenuOutlivesThePageThatOpenedIt`) |
| exhaustion | empty list (`row == -1`) builds the same menu with disabled entries; existing `thePageEndsItselfFromItsOwnCloseControl` drives the empty state |
| reconfiguration | page built over a synthetic `QMenuBar` in both new cases, over the live main-window bar in the existing ones |
| audio thread | no audio/engine/render code touched; the change is in a GUI slot that runs on the GUI thread and allocates nothing new |
| platforms | only Qt 5.15+/6 API: `QPointer`, `QObject::parent()`, `QWidget::windowHandle()`/`QWindow::requestActivate()`; no Qt-6-only call, no POSIX path, no `windows.h` name |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Step 4b above: RED 1 EXIT=1 (`31-red-case-owner.log`), RED 2 EXIT=134 (`32-red-case-survives.log`),
  GREEN 1 and GREEN 2 EXIT=0 (`34-`, `35-`), all eleven cases EXIT=0 (`36-`), ctest EXIT=0 (`37-`).
  `logs/proof.json` records red_exit 1 / 134 and green_exit 0 for the two tests.
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the row menu's own
  `QEvent::Show`, seen by an application event filter installed only for the call; the loop is ended
  by `QTimer::singleShot(0, menu, ...)`, i.e. the next pass of that loop, not a duration. There is no
  `qWait`, `sleep`, `QTRY_*`, timestamp or polling in either new case. The capture path is
  environment-gated and off in the normal runs.
- **The fix is at the cause and complete.** The cause is a stack object given a QObject parent; it
  now has none, and the frame no longer touches `this` after the loop. Callers of `openRowMenu`: the
  single connection at `src/gui/ShortcutsPage.cpp:154` (`ListTable::rowMenuRequested`) plus the two
  new tests - no other caller exists (fff search, `openRowMenu`). `runRow` (the other path into the
  row) is untouched. No header changed, so no other target needed rebuilding; `zene` and the test
  were rebuilt anyway for every proof run. Siblings: the other `openRowMenu` family members were
  checked - `CommandListDialog::openRowMenu` (`src/gui/CommandListDialog.cpp:311-321`) and fourteen
  more `QMenu menu(this);` sites listed under *Other findings* carry the same pattern. They are
  separate defects in separate entry points, so this unit neither changes them nor leaves them
  inconsistent with its own code; each would need its own entry-point test and screenshot, which is
  the follow-up unit proposed there.
- **No collateral damage.** Nothing in the page's construction, rows, ordering, accessibility text,
  sort submenu or commands changed; only the menu's ownership and the post-loop guard. No project
  data, save format, undo step or command surface is touched (no file under `src/core`), so old
  projects load and render exactly as before - this fix cannot reach that path. No limit or check
  was added that another caller could exceed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED and the code evidence is
  above (`src/gui/ShortcutsPage.cpp:192` at base `8e48d6bd3` had `QMenu menu(this);`).

## Other findings

- The same pattern - a stack `QMenu` parented to the widget, then `exec()` - is the house idiom in
  this tree: `src/gui/CommandListDialog.cpp:313`/`:316`, `src/gui/ArrangerRulerLanes.cpp:512`,
  `BrowserSearchView.cpp:307`, `BrowserSearchViewMedia.cpp:232`, `PatcherCanvas.cpp:394`,
  `SessionGridView.cpp:513`, `VcaStripView.cpp:160`, `VideoLane.cpp:310`,
  `instrument/EnvelopeGraph.cpp:67`, `modals/EffectSelectDialog.cpp:258`,
  `noteeditor/NoteEditorToolbar.cpp:258`, `shell/DeviceCard.cpp:376`, `shell/ShellChrome.cpp:393`,
  `tracks/FolderSummaryLane.cpp:407`. This unit is the one the finding names; fixing the family is a
  separate, wider change with its own tests per entry point (and a screenshot per changed GUI entry
  point), so I did not expand this unit. Proposed follow-up: one unit that gives each of these the
  same two-line treatment, with a shared `RowMenuWatch`-style seam reused from this test; a static
  gate would flag 15 files at once and would have to tell `exec()`'d menus from menus that are only
  used as a button's menu (`m_presetMenu`, `QPushButton::menu()`), so it is not a narrow rule.
- `src/gui/CommandListDialog.cpp:316` is the closest sibling: `gui-1202`'s Command Reference lists
  own row menu has the identical lifetime hazard. Worth its own cluster for that reason.
