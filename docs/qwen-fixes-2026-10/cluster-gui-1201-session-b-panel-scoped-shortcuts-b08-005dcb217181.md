FIXED

# Cluster gui-1201-session-b-panel-scoped-shortcuts-b08-005dcb217181: the Keyboard Shortcuts page has no close control of its own

**Verdict: FIXED (REAL).** The page (`ShortcutsPage`, Help > Keyboard Shortcuts and
`window.shortcuts`) is a window of its own with nothing inside it that closes it: the only ways out
were the window manager's frame and `QDialog`'s Escape, and Escape only reaches a window that already
holds the keyboard. I measured exactly the sweep's observation on this box - with the pointer inside
the page, the Escape key left it open - and the page now carries a Close control in its own controls
row, proved by a test that fails without the product change and by the running binary.

## Round 2 (reviewer send-back): the customizable Keyboard Shortcuts list

The reviewer was right that the sweep's window is not `ShortcutsPage`. The sweep's screenshots show
Scope/ID/Keys/Default/Overridden/Command with "Set Keys...", "Unbind", "Reset All", "Refresh" - the
**`CommandListDialog`** over `CommandLists::shortcuts()`, opened by Project tools > Customise >
Keyboard Shortcuts (`src/gui/shell/ShellCommandMenusCustomise.cpp:44`). Round 1 left it untouched, so
this round fixes it at its own cause.

- Its constructor built the spec's row actions, the extras and Refresh
  (`src/gui/CommandListDialog.cpp:143-166` as found) and nothing else: no Close control, and no
  `keyPressEvent`, `reject`, `done` or `closeEvent` anywhere in the file, so Escape was `QDialog`'s
  own - and Qt's Escape only fires in the dialog that owns the keyboard
  (<https://doc.qt.io/qt-6/qdialog.html>: "Escape Key: If the user presses the Esc key in a dialog,
  QDialog::reject() will be called"), while the automation screen has no window manager (`gui.py`'s
  docblock: "There is no window manager on the private screen (Escape/Alt+F4 close nothing that the
  app does not close itself)").
- `showCommandList` presents it non-modally and deletes it on close
  (`src/gui/CommandListDialog.cpp:430-437`), so the window had no way out inside itself at all: the
  sweep's "no close button, Esc ignored".

The fix is one Close control at the end of that dialog's own button row, beside Refresh
(`src/gui/CommandListDialog.cpp:166-174`): `objectName closeCommandList`, accessible name
`Close <the list's title>` (so the accessibility walk stays honest and two lists never show the same
name), a tooltip, and `connect(closeButton, &QPushButton::clicked, this, &QDialog::close)` - the same
close the frame's x performs, so the `WA_DeleteOnClose` instance is destroyed exactly as before.

Callers and siblings: every list surface opens this one class through `showCommandList`, so all of
them - revisions, clip list, sections, project files, plug-ins in project, plug-in manager, modules,
groups, grooves, mastering release and report, safe start, workflows, MIDI mappings, mapping
templates, markers, track manager - get the same control. No header change (the pointer stays a
local), no new command id, no reversal class, no save format, no audio-path code.

Driven through the real menu on the private screen (`gui-drive-own2.py`, log
`gui-drive-own2.log`): the Project tools button at (1416, 54) > Customise > Keyboard Shortcuts...;
the list opens 786 px wide with Scope/ID/Keys/Default/Overridden/Command/Conflict and the row "Set
Keys... Unbind Reset Import... Export... Reset All Refresh **Close**"; clicking Close at (1144, 652)
leaves the main window only - X no longer reports a "Keyboard Shortcuts" window
(`r2-01-list-open.png`, `r2-02-dialog-with-close.png`, `r2-03-after-close.png`). Before the fix - the
same path with `fix.patch` reversed and `zene` rebuilt (`build-6-before-gui.log`, EXIT=0) - the same
list is 717 px wide and its button row ends at Refresh (`r2-00-before-no-close.png`).

### Round-2 commands and exit codes (copied from the logs; folder `...-b08-005dcb217181.r2/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target CommandFormTest -j 4 > build-1-red.log 2>&1` | 0 |
| RED run (test only, before the product change) | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > test-1-red.log 2>&1` | 8 (`'close != nullptr' returned FALSE`) |
| Fix build | `cmake --build build --target CommandFormTest zene -j 4 > build-2-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > test-2-green.log 2>&1` | 0 |
| GREEN, the one case | `cd build/tests && ./CommandFormTest theCustomizableShortcutsListEndsFromItsOwnCloseControl > test-3-green-fn.log 2>&1` | 0 |
| Family rebuild | `cmake --build build --target WorkspaceAccessTest -j 4 > build-3-workspace.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R 'CommandFormTest\|PanelShortcutsTest\|PluginShortcutsTest\|ShortcutsCommandsTest\|ShortcutsPageTest\|AccessibilityWalkTest\|WorkspaceAccessTest' --output-on-failure > test-5-family.log 2>&1` | 0 (7/7) |
| 4b: save the product patch | `git diff -- src/gui/CommandListDialog.cpp > fix.patch` | 0 |
| 4b: reverse it | `git apply -R fix.patch` | 0 |
| 4b: rebuild reversed | `cmake --build build --target CommandFormTest -j 4 > build-4-reversed.log 2>&1` | 0 |
| 4b: run reversed (must fail) | `cd build/tests && ./CommandFormTest theCustomizableShortcutsListEndsFromItsOwnCloseControl > test-6-reversed-red.log 2>&1` | 1 |
| 4b: restore | `git apply fix.patch` | 0 (`restore.log`) |
| 4b: rebuild restored | `cmake --build build --target CommandFormTest zene -j 4 > build-5-restored.log 2>&1` | 0 |
| 4b: run restored (must pass) | `cd build/tests && ./CommandFormTest theCustomizableShortcutsListEndsFromItsOwnCloseControl > test-7-restored-green.log 2>&1` | 0 |
| Before-fix window (reversed again) | `git apply -R fix.patch` + `cmake --build build --target zene -j 4 > build-6-before-gui.log 2>&1` | 0 + 0 |
| Restored and rebuilt for good | `git apply fix.patch` + `cmake --build build --target zene CommandFormTest -j 4 > build-7-final.log 2>&1` | 0 + 0 |
| Final family run | `cd build/tests && ctest -R 'CommandFormTest\|PanelShortcutsTest\|...' --output-on-failure > test-8-family-final.log 2>&1` | 0 (7/7) |
| Gate | `python3 .../qwen/feature_check.py <worktree> > gates-1.log 2>&1` | 0 (`RESULT: PASS`, 8 PASS) |

### Round-2 self-check

The five items `submit_check.py` asks (log `submit-1.log`, RESULT: PASS - submit, EXIT=0):

1. **The regression FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted: `git apply -R fix.patch` (EXIT=0), rebuild (EXIT=0), run exit **1** with
   `FAIL! ... 'close != nullptr' returned FALSE` (`test-6-reversed-red.log`); restored:
   `git apply fix.patch` (EXIT=0), rebuild (EXIT=0), run exit **0**, `PASS` (`test-7-restored-green.log`).
   Before any product change at all: `ctest -R '^CommandFormTest$'` exit **8**
   (`test-1-red.log`).
2. **The test is deterministic - no wall-clock timing, sleeps or races.** It uses no clock and no
   seam: `findChild` by object name, `show()`, `isVisible()`, `QTest::mouseClick` on the button and
   `isVisible()` again - all synchronous Qt widget state (`tests/src/gui/CommandFormTest.cpp:1017-1029`).
3. **The fix is at the cause and complete; every caller and sibling checked.**
   The cause is in the shared `CommandListDialog` constructor, not in one spec, so every list surface
   that `showCommandList` opens gets the same control (`src/gui/CommandListDialog.cpp:430-437` lists
   that one entry point; `CommandLists::shortcuts/macros/controllerMappings/mappingTemplates/...` all
   return plain `ListSpec`s into it). `spec.title` keeps accessible names distinct. No header change,
   no new function, no call site left with a different behaviour.
4. **No collateral damage.** No project, save, shortcut-map or command data touched: the diff is one
   button in that row plus its test (`git diff --stat`: 9 + 19 lines). No limit or check was added, so
   no caller can be newly rejected; Refresh, the row actions, extras, Enter/Menu keys, sorting,
   filtering and Escape behave exactly as before. The seven-test family passes on the final binary
   (`test-8-family-final.log`, EXIT=0), which includes the accessibility walk that enumerates buttons.
5. **ALREADY-FIXED or FALSE-POSITIVE evidence.** Not applicable - the verdict is FIXED; the code
   reference for the new control is `src/gui/CommandListDialog.cpp:169-174`.

Round-2 detail:

**ASK: The report names the window the sweep showed.** Yes: `CommandListDialog` over
`CommandLists::shortcuts()` (`src/gui/shell/ShellCommandMenusCustomise.cpp:44`,
`src/gui/CommandLists.cpp:198-215`), not `ShortcutsPage`; the new test constructs that dialog
(`tests/src/gui/CommandFormTest.cpp:1017-1029`) and asserts its window title is "Keyboard Shortcuts".

**ASK: A deterministic regression that fails with the product fix reversed.** Yes:
`theCustomizableShortcutsListEndsFromItsOwnCloseControl` - RED without the product change, exit 8
(`test-1-red.log`); reversed after the fix, exit 1 (`test-6-reversed-red.log`); restored, exit 0
(`test-7-restored-green.log`). No timing, no sleep, no race: it finds the control, shows the dialog,
clicks the control with `QTest::mouseClick` and reads `isVisible()`.

**ASK: The fix is complete and its siblings consistent.** One control in the shared dialog, so every
list surface gets it; `spec.title` in the accessible name and tooltip keeps them distinct; Escape and
the frame's x are unchanged (`close()` is what the button calls).

**ASK: No collateral damage.** The diff is one button in the shared dialog's button row plus its
test (`git diff --stat`: `src/gui/CommandListDialog.cpp | 9 +`,
`tests/src/gui/CommandFormTest.cpp | 19 +`). No save format, shortcut map, binding, command, limit or
check changed; the seven-test family passes on the final binary (`test-8-family-final.log`, EXIT=0).

**ASK: Screenshots of the driven interaction.** `r2-01-list-open.png` (menu-driven open, the row with
Close), `r2-02-dialog-with-close.png` (the dialog), `r2-03-after-close.png` (after clicking Close;
the window is gone), and `r2-00-before-no-close.png` (same path with the product patch reversed - no
Close). Driver: `gui-drive-own2.py`, command in `gui-drive-own2.log` / `gui-drive-own2-before.log`.

## The defect, in the code and in the running app

- `src/gui/ShortcutsPage.cpp:87-155` builds the page: a filter line, a Presets button, the table, the
  connections. Before this change (the same constructor at `:86-142`) nothing in it, and nothing
  anywhere else in the file, closed the window.
- `include/ShortcutsPage.h:55` shows the class is a plain `QDialog`, and neither the header
  (`:58-79`) nor the `.cpp` reimplements `keyPressEvent`, `reject`, `done` or `closeEvent`, so Escape
  is `QDialog`'s own - and Qt's Escape only fires in the dialog that owns the keyboard:
  <https://doc.qt.io/qt-6/qdialog.html> ("Escape Key: If the user presses the Esc key in a dialog,
  QDialog::reject() will be called").
- The shell presents the page **non-modally** and as its own window (`src/gui/ControlCommandsShell.cpp:235-238`:
  `new gui::ShortcutsPage(window->menuBar(), window)`, `WA_DeleteOnClose`, `setModal(false)`, `show()`),
  and the reversibility table describes closing it as "closed like any window"
  (`src/core/ControlReversibilityTableShell.cpp:134-137`) - that frame is the missing piece when a
  session has no window manager, which is the sweep's own screen: `gui.py`'s docblock says "There is
  no window manager on the private screen (Escape/Alt+F4 close nothing that the app does not close
  itself)". `ux-heuristics.md` B08 asks for a dialog that can be closed: "no close button, Esc ignored".
- Measured, before the fix, on Xvnc with no window manager (log `gui-repro-drive.log`, EXIT=0):
  - `page after Escape (pointer inside): still open` - the pointer moved into the page, `Escape` sent;
  - `page after click + Escape: gone` - only after a click inside the page did Escape reach it.
  So the sweep's "remained open after Escape; the window helper was required to close it" reproduces
  on this box, and the keyboard alone is not a reliable way out.

## The fix

`src/gui/ShortcutsPage.cpp:118-130`: the Presets row becomes a controls row - Presets on the left, a
**Close** button on the right - and the button closes the page through `QDialog::close`:

```cpp
auto* close = new QPushButton(tr("Close"), this);
close->setObjectName(QStringLiteral("closeShortcutsPage"));
close->setAccessibleName(tr("Close the Keyboard Shortcuts page"));
close->setToolTip(tr("Close the Keyboard Shortcuts page; Escape does the same"));
connect(close, &QPushButton::clicked, this, &QDialog::close);
```

Why this is the cause and not a symptom: the window cannot rely on a frame it may never have, and the
key it relies on is delivered only to a focused window. A control inside the page is reachable in
every one of those sessions (a click activates the window, so it works where Escape does not), and it
is the same close the frame's x performs (`close()`), so the `WA_DeleteOnClose` instance
`window.shortcuts` creates is destroyed exactly as before.

Callers and siblings checked:

- `src/gui/ControlCommandsShell.cpp:232-240` (`window.shortcuts`) and the Start Hub's Learn entry
  (`include/StartHub.h:41-46`) both open this one class, so both get the control; neither needed a
  change.
- `tests/src/gui/AccessibilityWalkTest.cpp:208` constructs the page too and walks its controls: the
  new button carries an accessible name (asserted by the new test), so that walk stays honest.
- The other shortcuts surface, `CommandListDialog(CommandLists::shortcuts())` (Project tools >
  Customise > Keyboard Shortcuts), is a different window; round 1 left it untouched and round 2 fixed
  it too - see "Round 2" above.
- No header change, so no additional rebuild fan-out beyond the two targets built here; no new
  command id, no reversal class, no save format, no audio-path code.

## The regression test

`tests/src/gui/ShortcutsPageTest.cpp:147-170` - `thePageEndsItselfFromItsOwnCloseControl`:

1. finds `closeShortcutsPage` among the page's buttons (`:154`) - the RED assertion, there is nothing
   by that name without the fix;
2. asserts it has an accessible name (`:156`);
3. shows the page and asserts the control is visible (`:157-159`);
4. filters to a state with no rows (`setFilter("zzqqxx")`, `visibleRowCount() == 0`, `:160-161`) and
   asserts the way out is still there and enabled (`:162`) - the exhaustion/reconfiguration path;
5. clicks the real widget (`QTest::mouseClick(close, ...)`, `:163`) and asserts the page is hidden
   (`:164`);
6. shows it again and presses Escape (`:166-169`), so the fix is shown to add a way out rather than
   replace the keyboard one.

Deterministic: no timers, no sleeps, no threads - a `findChild`, two `show()`/`isVisible()` pairs, one
`mouseClick` and one `keyClick` on the real widgets.

### Test matrix

| path | how it is covered |
| --- | --- |
| normal path | page opened, Close control visible, click closes it (`:157-164`) |
| failure path (the bug) | the control does not exist before the fix: RED log `test-10-red.log`, `'close != nullptr' returned FALSE` |
| exhaustion | the filter leaving zero rows keeps the control present and enabled, and it still closes (`:160-164`) |
| reconfiguration | the filter is the page's own mutable state; step 4 sets it before the click, step 5 re-shows the same dialog and Escape still closes it (`:165-169`) |
| audio thread | no render/process code touched: the change adds a widget in a dialog's constructor, called from the GUI/command thread; no allocation, lock, wait, signal or I/O added to any audio path |
| supported platforms | `QPushButton`, `QHBoxLayout`, `QDialog::close`, `QTest::mouseClick` are Qt 5.15- and Qt 6-safe; no Qt-6-only API, no `windows.h` name, no `std::filesystem` |

## Commands and exit codes (copied from the logs)

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-panel-scoped-shortcuts-b08-005dcb217181.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| Reproduce, before any change | `cd $LOG && /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/venv/bin/python gui-repro.py $LOG $WT > $LOG/gui-repro-drive.log 2>&1` (`page after Escape (pointer inside): still open`, `page after click + Escape: gone`) | 0 |
| RED build | `cmake --build build --target ShortcutsPageTest -j4 > LOG/build-10-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R ShortcutsPageTest --output-on-failure > LOG/test-10-red.log 2>&1` - `FAIL! : ShortcutsPageTest::thePageEndsItselfFromItsOwnCloseControl() 'close != nullptr' returned FALSE. (the Keyboard Shortcuts page has no Close control)`, `Totals: 7 passed, 1 failed` | 8 |
| GREEN build (page + app) | `cmake --build build --target ShortcutsPageTest zene -j4 > LOG/build-11-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R ShortcutsPageTest --output-on-failure > LOG/test-11-green.log 2>&1` | 0 |
| Family build | `cmake --build build --target PluginShortcutsTest -j4 > LOG/build-12-pluginshortcuts.log 2>&1` (that binary was simply not built yet: it was `Not Run` in the first family run) | 0 |
| Family run | `cd build/tests && ctest -R 'Shortcuts\|AccessibilityWalk\|HelpAccess' --output-on-failure > LOG/test-14-family.log 2>&1` - `100% tests passed out of 7` | 0 |
| 4b: the product patch | `git diff -- src/gui/ShortcutsPage.cpp > LOG/fix.patch` (33 lines, one file) | 0 |
| 4b: reverse it | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target ShortcutsPageTest -j4 > LOG/build-13-proof-red.log 2>&1` | 0 |
| 4b: **RED again** | `cd build/tests && ctest -R '^ShortcutsPageTest$' --output-on-failure > LOG/test-15-proof-red.log 2>&1` - the same `'close != nullptr' returned FALSE` failure | 8 |
| 4b: restore it | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target ShortcutsPageTest zene -j4 > LOG/build-14-proof-green.log 2>&1` | 0 |
| 4b: **GREEN again** | `cd build/tests && ctest -R 'Shortcuts\|AccessibilityWalk\|HelpAccess' --output-on-failure > LOG/test-16-proof-green.log 2>&1` - `100% tests passed out of 7` | 0 |
| GUI harness | `cd $LOG && /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/venv/bin/python gui-drive-own.py $LOG $WT drive 1132 278 > LOG/own-drive-close.log 2>&1` - `page window {'id': '0x20002f', 'title': 'Keyboard Shortcuts', 'x': 410, 'y': 220, 'w': 760, 'h': 480}`, then `page closed by its own Close control` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > LOG/gates-1.log 2>&1` (unpiped) - 8/8 PASS, `RESULT: PASS` | 0 |

### The change under src/gui, driven through the real window

The page is opened the way a person opens it (Help menu, then its Keyboard Shortcuts row) on a
private Xvnc screen with no window manager, and closed by clicking the Close control the fix adds -
not through a control command.

- Before the click: `own-40-page-with-close.png` (whole screen), sha256
  `fc18f359986f85c2838415b7def56005d1eb9f62e2d2fec70a9c784f23a82539` - the page, its filter, the
  Presets button and **Close** at the right end of that row, the Task/Shortcut/Action/Menu/Command
  table, the "Mapping templates" status line, and the app's own window with no frame.
- After the click at the control's centre (1132, 278): `own-41-after-close.png`, sha256
  `92216caf071ee6e36c3ed19338ae71eefa89647d4ade8b951ecaa7f86dce33a4` - the page is gone and the
  arranger is back; the driver also reports the window list losing `0x20002f` (`own-drive-close.log`).

`gui.py start` itself could not be used for this run: its `Xvnc` aborts on this box now
(`Xvnc :70 ... > /tmp/xvnc-test.log`, `XVNC_EXIT=134`, backtrace through `libEGL_nvidia`/`swrast_dri`),
and with `-extension GLX` it stays up. The driver therefore owns Xvnc (with that extension) and starts
Zene through the same harness `Instance` `gui.py` uses (`control_socket_harness.start_instance`, Dummy
device, temporary HOME); its first Help click was measured off a screenshot before the row was
clicked, as the sweep's own instructions require.

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Answered with step 4b above: reverted - build EXIT=0, `test-15-proof-red.log` ctest EXIT=8 with
`'close != nullptr' returned FALSE`; restored - build EXIT=0, `test-16-proof-green.log` EXIT=0 with
7/7 tests passing. The same failure was seen before the fix was written at all (`test-10-red.log`,
EXIT=8).

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
It uses no timer and no sleep: `findChild` by object name, `show()`/`isVisible()` on the same event
loop, `QTest::mouseClick` on the visible button, `setFilter` with a fixed token, `QTest::keyClick`
Escape. No injected clock is needed because nothing in the assertion depends on time.

**ASK: The fix is at the cause and complete: every caller and sibling was checked.**
Cause: a window with no control inside it that closes it, relying on a frame and on a key that needs
focus. Completeness: the control is on the page itself, so all three ways into it get it -
`window.shortcuts` (`src/gui/ControlCommandsShell.cpp:235`), the Start Hub's Learn row
(`include/StartHub.h:44-46`, which runs that command) and the accessibility walk's direct
construction (`tests/src/gui/AccessibilityWalkTest.cpp:208`). Escape still works (`pageEnds...`
`:165-169`), and the window's own close request still works (`close()` is what both use). Round 2
gives the other shortcuts window (`CommandListDialog`) the same control, at its own cause.

**ASK: No collateral damage.**
No project file, save format, shortcut map, binding or command changed: the diff is one widget in a
dialog constructor plus its test (`git diff --stat`: `src/gui/ShortcutsPage.cpp | 15 +`,
`tests/src/gui/ShortcutsPageTest.cpp | 25 +`). No limit or check was added, so no other caller can be
rejected; the page's rows, filter, presets, Enter/Menu keys and Escape are unchanged, and the seven
family tests (`ShortcutsPageTest`, `ShortcutsCommandsTest`, `PanelShortcutsTest`,
`PluginShortcutsTest`, `AccessibilityWalkTest`, `HelpAccessTest`, `ControlPluginShortcuts`) all pass
(`test-16-proof-green.log`, EXIT=0).

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the contract.**
Not applicable - the verdict is FIXED, with the failing-then-passing test above.

## Other findings

- Round 1 read the sweep's screenshots (`.../m0-train-57/chunk-07/shot-44.png`, `shot-45.png`,
  columns Scope/ID/Keys/Default/Overridden/Command with "Set Keys...", "Unbind", "Reset All",
  "Refresh") as a different window and left it out of scope, which the reviewer rightly sent back:
  that window is `CommandListDialog(CommandLists::shortcuts())` - Project tools > Customise >
  Keyboard Shortcuts - and round 2 fixes it (see "Round 2" above).
- `gui.py start` cannot bring up Xvnc on this box at the moment (GLX/DRI3 init aborts, `XVNC_EXIT=134`
  in `/tmp/xvnc-test.log`); the sweep itself would fail to run here. Not a product issue, but it
  blocks the sweep harness until `-extension GLX` (or an Xvfb) is used.
- The control socket's listener disappears a few seconds after startup in these runs (the app reports
  `engine_missing`/`engine_starting` and keeps its window); `window.screenshot` was therefore not
  usable and the screenshots above are whole-screen captures. Worth a separate look, unrelated to
  this page.
