FIXED

# gui-1203-session-a-command-palette-b19-3b4bd1c257a9 - the Command Palette opens without focusing its search field

## Verdict: REAL, fixed at the cause

The finding is right about the mechanism. Nothing in the palette's own code ever gave its
search field the keyboard, and the one open path only shows the dialog:

- `src/gui/MainWindow.cpp:1494-1496` - View > `Command Palette...` (the entry Ctrl+Shift+P
  dispatches) calls `dispatchShellCommand("window.command_palette")`.
- `src/gui/ControlCommandsShell.cpp:209-218` - the handler builds the palette (`:212`), sets
  `WA_DeleteOnClose` (`:213`), `setModal(false)` (`:214`) and calls `show()` (`:215`). No focus.
- `src/gui/CommandPalette.cpp:333-386` - the constructor creates `m_filter`
  (`:345`), installs its event filter, fills the list, and had no `showEvent` and no
  `setFocus()` call anywhere in the file: `git show HEAD:src/gui/CommandPalette.cpp | sed -n
  '/setFocus/p' | wc -l` -> 0, and the same for `showEvent` -> 0.

So the field's focus depended entirely on the platform's window activation, and the Qt contract
(`QWidget::setFocus`, Qt 6.12 docs) is explicit about who has to ask:

> If the window is not active, the widget will be given the focus when the window becomes active.
> ... Be aware that if the widget is hidden, it will not accept focus until it is shown.

I measured the gap on this box (`QT_QPA_PLATFORM=offscreen`, Qt 6.12.0) with a temporary probe
slotted into `CommandPaletteTest` (log `test-4-probe3.log`; the probe was removed again, see
`git diff` - it is not in this commit):

```
PROBE plain after show: focusWidget==filter false hasFocus false appFocus false active false
PROBE plain after events: focusWidget==filter true hasFocus true appFocus true active true
PROBE typed: handle true focusWidget==filter false
PROBE typed before activation: filter text ""
PROBE typed after explicit setFocus: focusWidget==filter true appFocus false
PROBE typed after explicit setFocus: filter text "save" shown 33
```

Two facts from that, both needed for a deterministic test:

1. Directly after `show()` the palette has **no** focus widget at all - the window is not
   activated yet, and Qt's activation event (which is what hands a window's keys to its first
   focusable child) arrives in a later event-loop turn. Keys delivered at the palette's own
   window in that state are routed to `QDialog` itself, which ignores them: the sweep's "typed
   undo, field stayed empty" is exactly this.
2. With one `setFocus()` on the field, `palette.focusWidget()` is the field immediately and a key
   typed at the window lands in it (`"save"`, list narrowed to 33 rows) - no click, no event-loop
   turn, no activation.

## The fix

`src/gui/CommandPalette.cpp:471-479` — the palette takes the keyboard for its field as it opens:

```cpp
void CommandPalette::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	m_filter->setFocus();
}
```

`include/CommandPalette.h:131` declares it (`class QShowEvent;` forward-declared at `:40`);
`showEvent` is the one hook that runs when the children are already shown, which is what
`setFocus()` requires. `setFocus()` records the field as the window's focus widget while the
window is still inactive, so the platform's activation then delivers the keys to the field: the
person types into the field whichever window manager is in charge.

Nothing else changed: no command added or altered (`window.command_palette` keeps its class,
`src/core/ControlReversibilityTableShell.cpp:138`, `RC::NotMutating`, false), no undo step, nothing
on the audio path, no file format or saved value touched.

## Tests, and the matrix

| Path | What covers it | Result |
| --- | --- | --- |
| normal path: open from the real menu action, type without clicking | `tests/src/gui/CommandPaletteFocusTest.cpp:132-158`, the assertion at `:145` and the typing at `:146-148` | PASS (log `test-9-green-restored.log`) |
| failure/refusal paths of the palette itself (unchanged behaviour) | `CommandPaletteTest` (Enter on a command closes, a refused run stays open with its line, a declined confirmation stays) | PASS (its own `ctest` target, #641) |
| reconfiguration: palette re-opened, focus moved elsewhere, list refilled | `CommandPaletteTest`'s own palette cases open/close palettes repeatedly; the new test closes its palette and asserts none is left on screen (`:155-157`) | PASS |
| audio-thread constraints | none touched: the change is in a dialog's `showEvent`; no process/render/play handle code is in the diff | n/a |
| supported platforms | `showEvent(QShowEvent*) override` and `setFocus()` are Qt 5.15/6 API (no Qt-6-only call), no `QString::midRef`, no platform headers | builds on this tree; header rebuilt into `zene` and both palette tests |
| exhaustion | no limit or count is involved (no argument, no channel, no size bound) | n/a |

`CommandPaletteFocusTest` is its own executable because `tests/src/gui/CommandPaletteTest.cpp` is
at **498 of the 500 code lines** the file-length ratchet allows (`tests/file-length-gate.sh`
counts code lines; the gate listed it at 548 when my first version of the test was added there,
log `gate-filelength-0-before.log`), the same reason other fork tests have their own target
(`tests/CMakeLists.txt:1883`, `:2244`). Registered in `tests/CMakeLists.txt:1734-1736` and
`:4525`, `tests/fork-sources.txt:3238`, `tests/all-sources.txt:3508`; the inherited
`tests/CMakeLists.txt` entry in `tests/upstream-modifications.txt` names this registration.

## Commands and exit codes (copied from the logs in the run's log folder)

| Step | Command | Exit |
| --- | --- | --- |
| baseline build | `cmake --build build --target CommandPaletteTest -j4 > logs/build-1-baseline-commandpalettetest.log 2>&1` | 0 |
| baseline test | from `build/tests`: `ctest -R CommandPaletteTest --output-on-failure > logs/test-1-baseline.log 2>&1` | 0 (1/1 passed) |
| RED build (test added, no fix) | `cmake --build build --target zene -j4` (regenerates the new target) then `cmake --build build --target CommandPaletteFocusTest -j4 > logs/build-7-red-focustest.log 2>&1` | 0 |
| **RED run** | from `build/tests`: `QWEN_CAPTURE_DIR=<logs>/captures ctest -R CommandPaletteFocusTest --output-on-failure > logs/test-5-red.log 2>&1` | **8** |
| RED detail | `test-5-red.log`: `FAIL!  : ...theSearchFieldHoldsTheKeyboardFocusWhenThePaletteOpens() 'palette->focusWidget() == filter' returned FALSE. (the palette opened without focusing its search field)` at `CommandPaletteFocusTest.cpp(145)` | - |
| GREEN build | `cmake --build build --target zene CommandPaletteFocusTest CommandPaletteTest -j4 > logs/build-8-green.log 2>&1` | 0 |
| GREEN run (family) | from `build/tests`: `QWEN_CAPTURE_DIR=<logs>/captures ctest -R '^(CommandPaletteFocusTest|CommandPaletteTest)$' --output-on-failure > logs/test-6-green.log 2>&1` | 0 (2/2 passed: #641, #642) |
| GUI artifact | from `build/tests`: `QWEN_CAPTURE_DIR=<logs>/captures ./CommandPaletteFocusTest > logs/test-7-green-direct.log 2>&1`; log line `captured with window.screenshot -> .../palette-focused-typed-undo.png` | 0 |

### 4b - the test catches the bug (product hunks only, reversed and restored)

`logs/step4b-exit-codes.txt`, produced by `logs/step4b.sh`:

| Step | Command | Exit |
| --- | --- | --- |
| patch | `git diff -- src/gui/CommandPalette.cpp include/CommandPalette.h > logs/fix.patch` | 0 |
| reverse | `git apply -R logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene CommandPaletteFocusTest -j4 > logs/build-9-red-reverted.log 2>&1` | 0 |
| **run with the fix reverted** | from `build/tests`: `ctest -R '^CommandPaletteFocusTest$' --output-on-failure > logs/test-8-red-reverted.log 2>&1` | **8** |
| restore | `git apply logs/fix.patch` | 0 |
| rebuild | `cmake --build build --target zene CommandPaletteFocusTest -j4 > logs/build-10-green-restored.log 2>&1` | 0 |
| **run with the fix** | from `build/tests`: `ctest -R '^CommandPaletteFocusTest$' --output-on-failure > logs/test-9-green-restored.log 2>&1` | **0** |

The reversed run fails on the same assertion at the same line as the RED run above, so the test
detects the defect and nothing else made it pass.

## GUI artifact

`captures/palette-focused-typed-undo.png` (72 810 bytes), sha256
`cc4b93f6fa9e551ed37b0ca67e7e536c5206727bc216caad3221e906a783ffe1`, written by the product's own
`window.screenshot` command (`{"path": ..., "window": "active"}`) from inside
`CommandPaletteFocusTest`, after View > `Command Palette...` was triggered and `undo` was typed at
the palette's **window** - the field was never clicked. It shows the filter holding `undo` with its
caret and the list filtered to the `undo` rows.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (final run
over all 8 changed files, log `gate-2-feature-check-final.log`, unpiped exit code appended by the
same command; the identical earlier run is `gate-1-feature-check.log`):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
FEATURE_CHECK_EXIT=0
```

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted: `ctest -R '^CommandPaletteFocusTest$'` -> **8**
  (`logs/test-8-red-reverted.log`: `'palette->focusWidget() == filter' returned FALSE`,
  `0% tests passed`). Restored: -> **0** (`logs/test-9-green-restored.log`: `100% tests passed`).
  The first RED run, before the fix existed at all, was also **8** (`logs/test-5-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam).** The test
  turns the event loop exactly once, *before* it opens the palette (`:136`), so the MainWindow is
  shown and the View menu is built; after `entry->trigger()` (`:139`) it makes no event-loop call
  before the assertion at `:145`. The seam is `QWidget::focusWidget()`, the state the palette must
  establish itself, and `QCoreApplication::sendEvent(windowHandle(), QKeyEvent)` - the same routing
  a platform keystroke takes (`QWidgetWindow` hands the key to the window's focus widget). No
  `QTest::qWait`, no `processEvents` between trigger and assertion, no sleeps, no timers.
- **The fix is at the cause and complete: every caller and sibling checked.** The only construction
  site of `CommandPalette` is `ControlCommandsShell.cpp:212`, and every entry into it (View >
  Command Palette... `MainWindow.cpp:1494`, the StartHub hint `StartHub.cpp:95`, the shortcut map
  `ShortcutMap.cpp`, and the socket command `window.command_palette` itself) dispatches that one
  command, so all of them show the palette through the same `show()` and get the same `showEvent`.
  There is no subclass of `CommandPalette` (`multi_grep "public CommandPalette"`: no match) and no
  other `show`/`exec` call in the class. `include/CommandPalette.h` is included by
  `src/gui/CommandPalette.cpp`, `src/gui/ControlCommandsShell.cpp`, `src/gui/ShortcutMap.cpp`,
  `tests/src/gui/CommandPaletteTest.cpp` and the new test - all of them were rebuilt
  (`zene`, `CommandPaletteTest`, `CommandPaletteFocusTest`). The sibling page
  `ShortcutsPage::runRow` only *runs* entries through `paletteActivate` and has no search field, so
  it is untouched and unaffected. No command, schema, reversibility class or undo path changed.
- **No collateral damage.** Nothing persisted changed: no file format, no config key, no command
  schema, no argument default. No limit or check was added, so no other caller can be rejected by
  one. Old projects load exactly as before (the diff touches no Song, Project, undo or transport
  type). A palette opened while a form is open still closes/hides exactly as `runRow` decides;
  `showEvent` only sets focus, it does not change hide/show sequencing.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE:** not applicable - the verdict is FIXED.
  The pre-fix code is cited above (`CommandPalette.cpp:333-386` with no `setFocus`; the handler at
  `ControlCommandsShell.cpp:215` calling only `show()`).

## Other findings (not fixed here)

- `src/gui/CommandForm.cpp:78-89` constructs the command form without giving its first editor the
  keyboard either; it inherits the same platform-dependent behaviour. It is a different control and
  a different finding, so it is left alone.
- `tests/src/gui/CommandPaletteTest.cpp` is at 498 of the 500 code lines the file-length gate
  allows: the next palette regression cannot go in that file without compacting it.
- The offscreen Qt platform activates a newly shown window asynchronously (measured above), so any
  GUI test that asserts on focus must either assert before its first event-loop turn or drive the
  widget directly - a `processEvents()` between the action and the assertion hides this defect.
