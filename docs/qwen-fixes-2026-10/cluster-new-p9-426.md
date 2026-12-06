FIXED

new-p9-426: FIXED

# Cluster new-p9-426: "A parent can delete the stack-allocated shortcut menu"

## Verdict

REAL, fixed in `src/gui/ShortcutsPage.cpp` (commit `4d90d3ff02`). Round 2 leaves that fix and both
regression cases as they are and replaces the GUI proof: the frames now come from the destruction
case, not from an ordinary open menu.

`ShortcutsPage::openRowMenu` built its menu as an automatic variable *and* gave it the page as a
QObject parent, then ran `menu.exec()`, which enters a nested event loop. A QObject parent deletes
its children, so destroying the page during that loop deletes the stack object, and the frame's own
destructor then deletes it a second time. The page is a child of a window that can be destroyed
while the menu is up, so the scenario is reachable in the product, not only in theory.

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

Reproduced before the fix (RED runs below): destroying the page while its row menu was open aborted
the test process with glibc's `free(): invalid size` - the second, invalid deletion of the stack
object.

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
2. `theRowMenuOutlivesThePageThatOpenedIt` - the finding's own scenario: the page is shown as a
   window, its row menu is opened, and the filter destroys the page while that menu is up
   (`delete m_destroy`), then checks the stack menu was still alive at that instant. On the old code
   the page's destructor deleted the stack menu: `free(): invalid size`, SIGABRT. This case also
   takes the frames the review asked for (next section); with
   `ZENE_SHORTCUTS_ROW_MENU_SHOTS` unset it captures nothing.

The empty list (`row == -1`, filter with no rows) builds the same menu through the same three lines
with the `Run`/reference entries disabled; the existing `thePageEndsItselfFromItsOwnCloseControl`
covers that empty state, and the fix's ownership does not depend on the row.

## Round 2: the GUI proof (the round-1 send-back)

The review said the round-1 image "shows only an ordinary open row menu; it does not show the page
being destroyed while the menu is active or the resulting state", and that the capture case had no
widget to destroy while the destruction case captured nothing. Both are addressed in the test:

- the capture lives only in `theRowMenuOutlivesThePageThatOpenedIt`, the case that deletes the page
  inside `exec()`; `theRowMenuIsNotOwnedByThePage` captures nothing;
- it takes four raw frames, in the order the interaction happens, into
  `ZENE_SHORTCUTS_ROW_MENU_SHOTS`:

| frame | when it is taken | image |
| --- | --- | --- |
| `1-page.png` | the page shown as a window, before the Menu key | 760 x 480, the shortcuts table |
| `2-row-menu.png` | the menu's own Show event, `exec()` running | 243 x 104, `Run` / `Show in the Command Reference` / `Sort By` |
| `3-row-menu-after-page-destroyed.png` | **after `delete page`**, the menu still alive (`survived()`) | 243 x 104, the same menu - the page object no longer exists |
| `4-application-after-page-destroyed.png` | after `exec()` returned, taken by the product's `window.screenshot` | 1600 x 1000, the application still running |

- command and exit code (`24-capture-final.log`, `CAPTURE_EXIT=0`):
  `cd build/tests && ZENE_SHORTCUTS_ROW_MENU_SHOTS=<logs>/gui ./ShortcutsPageTest theRowMenuOutlivesThePageThatOpenedIt`
  -> `Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted`.
- `logs/gui/row-menu-lifetime.gif` (`25-recording-final.log`, `RECORDING_EXIT=0`; sha256
  `a985bb27ebd5dc75417ba8c85b649ab190c693d3401ca016fc8d2ed0e78bf55b`, four frames, 1600 x 1060) is
  those four frames in order, each with a caption band;
  `logs/gui/row-menu-lifetime-contact-sheet.png` (sha256
  `12fba0bc3846a175776e663c558dff11b7cda4fffe4e11b0e302df6c5c0ab34d`) is the same four frames in
  one still. `logs/make-recording.py` built both from the raw files: nothing is retouched, each
  frame is only scaled up by a whole number when it is small (the popup at 2x) and captioned. Both
  were opened and checked this session.
- frame 3's sha256 is `e0ef21c102c05c5017268bd7b3f3eda29860f9ebf5f51f5726179d13a5b9a80b`,
  byte-identical to the round-1 capture and to a second run - the capture is deterministic.
- Why frames 2 and 3 have the same pixels: a `QMenu` popup and the page are separate native
  windows, and both `QWidget::grab()` (which `window.screenshot` ends in) and
  `window.screenshot {window: "active"}` render exactly one window. There is no compositor to
  capture the screen: this box has no X server, Xvfb is not installed (`command -v Xvfb` ->
  `Xvfb: missing`, checked this session), and the offscreen platform has no screen buffer. So the
  destruction of the page cannot appear inside the popup's own pixels; what the frames establish is
  the sequence (page before, menu up, menu still up with the page destroyed, application alive
  afterwards), and the destruction itself is fixed in time by the code that takes frame 3 - it runs
  after `delete page`, and on the unfixed build the process has already aborted at exactly that
  point (`17-red-case-survives.log`: `free(): invalid size`, `RED_CASE_SURVIVES_EXIT=134`).
- The round-1 artifact (`logs/row-menu.png` in the r1 folder, an ordinary open menu) is superseded;
  `logs/proof.json` names the round-2 GIF, frame 3 and the contact sheet.

## Step 4b - the tests catch the bug (`.../new-p9-426.r2/logs`)

`bash logs/proof-4b.sh`, one case per run (`23-proof-exitcodes.log`). The product fix is committed,
so the patch is the branch's diff against the base commit `8e48d6bd35` (34 lines):

| Step | Command | EXIT |
| --- | --- | ---: |
| base | `git merge-base HEAD 050/m0-train-62` | 0 (`8e48d6bd35c7c6...`) |
| patch out | `git diff 8e48d6bd35 HEAD -- src/gui/ShortcutsPage.cpp > logs/fix.patch` (`PATCH_LINES=34`) | 0 |
| | `git apply -R logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene ShortcutsPageTest -j4` (`15-build-reverted.log`) | 0 |
| RED 1 | `./ShortcutsPageTest theRowMenuIsNotOwnedByThePage` (`16-red-case-owner.log`) | 1 |
| RED 2 | `./ShortcutsPageTest theRowMenuOutlivesThePageThatOpenedIt` (`17-red-case-survives.log`) | 134 |
| restore | `git apply logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene ShortcutsPageTest -j4` (`18-build-reapplied.log`) | 0 |
| GREEN 1 | `./ShortcutsPageTest theRowMenuIsNotOwnedByThePage` (`19-green-case-owner.log`) | 0 |
| GREEN 2 | `./ShortcutsPageTest theRowMenuOutlivesThePageThatOpenedIt` (`20-green-case-survives.log`) | 0 |
| GREEN all | `./ShortcutsPageTest` (`21-green-all-cases.log`) | 0 |
| GREEN ctest | `ctest -R '^ShortcutsPageTest$' --output-on-failure` (`22-green-ctest.log`) | 0 |

RED 1: `FAIL! : ... 'watch.owner() == QStringLiteral("nothing")' returned FALSE. (the stack row menu
is owned by the page: destroying it under exec() deletes the stack object)`.
RED 2: `free(): invalid size` / `Received signal 6 (SIGABRT)`.
GREEN all: `Totals: 11 passed, 0 failed, 0 skipped, 0 blacklisted`; ctest reports
`100% tests passed out of 1`.

One r2 attempt at this was discarded: with the fix committed, a plain `git diff -- src/gui/...` was
empty, so `git apply -R` printed `error: No valid patches in input` and exited 128, and the "RED"
cases passed because nothing had been reverted (`13-proof-exitcodes.log`). The table above is the
rerun with the branch diff; its RED cases fail as they must. The round-1 run (uncommitted fix, same
exits 1 / 134 / 0) is in `.../new-p9-426.r1/logs`.

## GUI harness

`cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui/shell`
(`27-gui-harness-final.log`): `PASS: shell control-surface driver (every check held)`,
`GUI_HARNESS_EXIT=0`; its three `window.screenshot` images are in `logs/gui/shell/`.

## Gates

`FEATURE_CHECK_LOG_DIR=logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`28-feature-check.log`), `FEATURE_CHECK_EXIT=0`:

```
feature-check kads-new-p9-426 (base 8e48d6bd3, 4 changed files; logs in .../logs/gates)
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
was added, no header changed, and the fork-sources and no-upstream-regression gates above pass.

## Test matrix

| Path | How it is covered |
| --- | --- |
| normal | Menu key on a row -> `rowMenuRequested` -> `openRowMenu` -> menu shown and closed (`theRowMenuIsNotOwnedByThePage`); the entries' own behaviour is the existing suite (`thePageAppliesAShippedKeyboardMap`, `theCustomiseListOffersTheShippedKeyboardMaps`) |
| failure (the finding) | the page is shown, its row menu opened, and the page deleted inside `exec()` (`theRowMenuOutlivesThePageThatOpenedIt`) |
| exhaustion | empty list (`row == -1`) builds the same menu with disabled entries; existing `thePageEndsItselfFromItsOwnCloseControl` drives the empty state |
| reconfiguration | page built over a synthetic `QMenuBar` in both new cases, over the live main-window bar in the existing ones |
| audio thread | no audio/engine/render code touched; the change is in a GUI slot that runs on the GUI thread and allocates nothing new |
| platforms | only Qt 5.15+/6 API: `QPointer`, `QObject::parent()`, `QWidget::grab()`, `QApplication::activeWindow()` (read-only); no deprecated call - `QApplication::setActiveWindow` is not used and Qt 6's QApplication reference no longer lists that member (checked this session); no Qt-6-only call, no POSIX path, no `windows.h` name |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round-2 step 4b above: RED 1 EXIT=1 (`16-red-case-owner.log`), RED 2 EXIT=134
  (`17-red-case-survives.log`), GREEN 1 and GREEN 2 EXIT=0 (`19-`, `20-`), all eleven cases EXIT=0
  (`21-`), ctest EXIT=0 (`22-`); the revert and restore both EXIT=0. `logs/proof.json` records
  red_exit 1 / 134 and green_exit 0 for the two tests.
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the row menu's own
  `QEvent::Show`, seen by an application event filter installed only for the call; the loop is ended
  by `QTimer::singleShot(0, menu, ...)`, i.e. the next pass of that loop, not a duration. Frame 3 is
  taken synchronously right after `delete page`, frame 4 right after `exec()` returns. There is no
  `qWait`, `sleep`, `QTRY_*`, timestamp or polling in either new case, and the capture path is
  environment-gated and off in the normal runs (proved by GREEN all above, which captures nothing).
- **The fix is at the cause and complete.** The cause is a stack object given a QObject parent; it
  now has none, and the frame no longer touches `this` after the loop. Callers of `openRowMenu`: the
  single connection at `src/gui/ShortcutsPage.cpp:154` (`ListTable::rowMenuRequested`) plus the two
  new tests - no other caller exists (fff search, `openRowMenu`). `runRow` (the other path into the
  row) is untouched. No header changed, so no other target needed rebuilding; `zene` and the test
  were rebuilt anyway for every proof run. Siblings: the other members of the family were checked -
  `CommandListDialog::openRowMenu` (`src/gui/CommandListDialog.cpp:311-321`) and fourteen more
  `QMenu menu(this);` sites listed under *Other findings* carry the same pattern. They are separate
  defects in separate entry points, so this unit neither changes them nor leaves them inconsistent
  with its own code; each would need its own entry-point test and frames, which is the follow-up
  unit proposed there.
- **No collateral damage.** Nothing in the page's construction, rows, ordering, accessibility text,
  sort submenu or commands changed; only the menu's ownership and the post-loop guard. No project
  data, save format, undo step or command surface is touched (no file under `src/core`), so old
  projects load and render exactly as before - this fix cannot reach that path. No limit or check
  was added that another caller could exceed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED and the code evidence is
  above (`src/gui/ShortcutsPage.cpp:192` at base `8e48d6bd3` had `QMenu menu(this);`).
- **The round-1 send-back, point by point.** The capture now lives in the destruction case, not in
  the case with no widget to destroy (`theRowMenuIsNotOwnedByThePage` captures nothing). It runs
  *after* `delete page`, and the four frames plus the GIF/contact sheet show the page, its row menu,
  the menu with the page destroyed and the application still running - with the pixel identity of
  frames 2 and 3 explained (separate native windows, no compositor, no Xvfb on this box). The proof
  folder is `.../new-p9-426.r2/logs` and was writable this session: every artifact there was written
  and its sha256 recorded in `26-gui-sha256.txt`. The `Testing/` directory the review saw is not in
  the worktree: `git status --short` reports only the files this unit changes, and `build/Testing`
  lives inside the ignored build tree and was not touched.

## Other findings

- The same pattern - a stack `QMenu` parented to the widget, then `exec()` - is the house idiom in
  this tree: `src/gui/CommandListDialog.cpp:313`/`:316`, `src/gui/ArrangerRulerLanes.cpp:512`,
  `BrowserSearchView.cpp:307`, `BrowserSearchViewMedia.cpp:232`, `PatcherCanvas.cpp:394`,
  `SessionGridView.cpp:513`, `VcaStripView.cpp:160`, `VideoLane.cpp:310`,
  `instrument/EnvelopeGraph.cpp:67`, `modals/EffectSelectDialog.cpp:258`,
  `noteeditor/NoteEditorToolbar.cpp:258`, `shell/DeviceCard.cpp:376`, `shell/ShellChrome.cpp:393`,
  `tracks/FolderSummaryLane.cpp:407`. This unit is the one the finding names; fixing the family is a
  separate, wider change with its own test and frames per entry point, so I did not expand this
  unit. Proposed follow-up: one unit that gives each of these the same two-line treatment, reusing
  the `RowMenuWatch` seam from this test; a static gate would flag fifteen files at once and would
  have to tell `exec()`'d menus from menus that are only a button's menu (`m_presetMenu`,
  `QPushButton::menu()`), so it is not a narrow rule.
- `src/gui/CommandListDialog.cpp:316` is the closest sibling: the Command Reference lists' own row
  menu has the identical lifetime hazard, and its capture would need the same frame scheme.

