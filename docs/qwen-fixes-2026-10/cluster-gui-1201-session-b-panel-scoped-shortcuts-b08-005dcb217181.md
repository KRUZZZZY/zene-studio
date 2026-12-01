FIXED

# Cluster gui-1201-session-b-panel-scoped-shortcuts-b08-005dcb217181: the Keyboard Shortcuts page has no close control of its own

**Verdict: FIXED (REAL).** The page (`ShortcutsPage`, Help > Keyboard Shortcuts and
`window.shortcuts`) is a window of its own with nothing inside it that closes it: the only ways out
were the window manager's frame and `QDialog`'s Escape, and Escape only reaches a window that already
holds the keyboard. I measured exactly the sweep's observation on this box - with the pointer inside
the page, the Escape key left it open - and the page now carries a Close control in its own controls
row, proved by a test that fails without the product change and by the running binary.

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
  Customise > Keyboard Shortcuts), is a different window and is untouched - see Other findings.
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
`:165-169`), and the window's own close request still works (`close()` is what both use). The other
shortcuts window (`CommandListDialog`) is untouched.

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

- The sweep's screenshots for this failure (`.../m0-train-57/chunk-07/shot-44.png`, `shot-45.png`)
  show a *different* window: columns Scope/ID/Keys/Default/Overridden/Command with "Set Keys...",
  "Unbind", "Reset All", "Refresh" - that is `CommandListDialog(CommandLists::shortcuts())`, the
  Project tools > Customise > Keyboard Shortcuts editor, not this page (Task/Shortcut/Action/Menu/
  Command with "Presets..."). The same no-frame problem applies there; it is out of this unit's scope
  and wants its own finding.
- `gui.py start` cannot bring up Xvnc on this box at the moment (GLX/DRI3 init aborts, `XVNC_EXIT=134`
  in `/tmp/xvnc-test.log`); the sweep itself would fail to run here. Not a product issue, but it
  blocks the sweep harness until `-extension GLX` (or an Xvfb) is used.
- The control socket's listener disappears a few seconds after startup in these runs (the app reports
  `engine_missing`/`engine_starting` and keeps its window); `window.screenshot` was therefore not
  usable and the screenshots above are whole-screen captures. Worth a separate look, unrelated to
  this page.
