FIXED

gui-1129-session-load-a-session-tuning-from-the-e-34b5e30a245f: FIXED

## What the finding claimed, and what the code did

Luna's sweep (m0-train-56) loaded `19-edo.scl` and then `broken.scl` through Edit > Session Tuning.
The scale was refused, the previous scale correctly stayed, and the window said nothing at all.

The pre-fix code is `src/gui/SessionTuningMenu.cpp:53-58` (base 34b5e30a24):

```cpp
void run(const QString& command, const QJsonObject& args = QJsonObject{})
{
	const ControlResult result = ControlRegistry::instance()->invoke(command, args);
	if (result.ok) { return; }
	if (isUnattendedRun()) { qWarning("%s refused: %s", ...); }   // <- line 57 in the finding
	else { QMessageBox::warning(...); }
}
```

Verdict: **REAL**, and the missing half is exactly the reported one. In the instance the sweep
drives, `isUnattendedRun()` is always true - `src/core/UnattendedRun.cpp:81-84` returns
`s_agentInstance || platformHasNoDisplay()`, and a `--control-socket` instance is an agent instance
(`docs/CAPABILITIES-0.3.0.md:130`: "No modal may block a `--control-socket` instance"). So the
message-box branch is unreachable there and a refused load left only a `qWarning` in a log. The
finding's expected "a warning dialog" cannot be delivered in that mode - and must not be - but the
GUI still has to leave the reason where a person can read it.

That contract is already written down for the same shape elsewhere in this tree:

- `src/gui/ControlCommandsShell.cpp:504-518` - a menu action's refused command: "closed the menu and
  left nothing - no window and no reason. The status bar says it where it can be read. Never a modal
  box: this code also runs in an unattended instance, where an exec() waits on a click that never
  comes." Held by `tests/src/gui/MenuRefusalNoticeTest.cpp`.
- `src/gui/ControlCommandsShell.cpp:520-534` (Help > Online Help, held by
  `tests/src/gui/OnlineHelpNoticeTest.cpp`) and `src/gui/ArrangerFileDrop.cpp:131-141` (a refused
  drop, held by `tests/src/gui/ArrangerFileDropTest.cpp:245`).

Session Tuning was the sibling that did not do this. Not already fixed: nothing in the file, and no
other caller, posted anything for a refusal at base 34b5e30a24.

## The fix (smallest change at the cause)

`src/gui/SessionTuningMenu.cpp:55-73` - the refusal helper the unattended branch calls:

```cpp
//! A refusal nobody can be told about in a box: an unattended run has no one to click one, and the
//! menu closes over the entry it came from, so the window says why where it can be read - as
//! ControlCommandsShell says the refusals of its own menu actions (gui-1129).
void sayUnattendedRefusal(const QString& command, const QString& reason)
{
	qWarning("%s refused: %s", qPrintable(command), qPrintable(reason));
	if (getGUI() == nullptr || getGUI()->mainWindow() == nullptr) { return; }
	getGUI()->mainWindow()->statusBar()->showMessage(QMenu::tr("Could not run %1: %2").arg(command, reason), 8000);
}
```

`run()` (`:66-73`) keeps the `QMessageBox` for an attended run unchanged and now calls this helper in
the unattended branch. `include/SessionTuningMenu.h:41-45` documents the added half of the contract.
No command, no snapshot, no undo step and no audio-path code is touched.

Callers and siblings checked:

- All four entries of the submenu (`mts.load_scale`, `mts.load_keymap`, `mts.reset`,
  `mts.master_set`) go through `run()` (`src/gui/SessionTuningMenu.cpp:129-141`), so every refusal in
  this menu is now said, not only the two file loads.
- `addSessionTuningMenu` has exactly one caller, `src/gui/MainWindow.cpp:436` (Edit > Session
  Tuning), so nothing else is affected by the new status-bar message.
- The four other menus that reduce a refusal to `qWarning` in an unattended run
  (`ChainPresetMenu.cpp:79`, `ClipEditsMenu.cpp:79`, `EffectHostingMenu.cpp:66`,
  `ClipEffectsDialog.cpp:163`) and the shared `announce()` (`src/gui/CommandRun.cpp:108-118`, which
  returns before showing anything when headless) are out of this finding's scope and were left
  exactly as they are - see Other findings.

## Test matrix (step 3)

| Path | Held by |
| --- | --- |
| normal load: valid .scl activates the table, the line names the scale | `SessionTuningMenuTest::aScaleIsLoadedAndResetFromTheMenu` (existing) |
| normal load stays quiet: no failure is claimed over a load that loaded | `aLoadThatWorksSaysNothingInTheStatusBar` (new, `tests/src/gui/SessionTuningMenuTest.cpp:225`) |
| failure: a truncated .scl is refused, the window says the registry's own reason | `aRefusedScaleLoadIsSaidInTheStatusBar` (new, `:169`) |
| failure, sibling entry: a .kbm that describes no keymap, same surfacing | `aRefusedKeymapLoadIsSaidTheSameWay` (new, `:204`) |
| refusal leaves prior state: `mts.get_state` still active and the line still names it | `:169` (final two assertions) |
| reconfiguration: reset to 12-TET, and Publish offered exactly when the library is present | `aScaleIsLoadedAndResetFromTheMenu` |
| exhaustion | none - this path has no bounded resource (one file read; no pool, queue or budget), so there is no exhaustion case to hold |
| audio thread | none - the change is a `QMenu` handler on the GUI thread; `git diff` touches only `src/gui/SessionTuningMenu.cpp`, `include/SessionTuningMenu.h` and the test |
| supported platforms | `QStatusBar::showMessage`, `QString::arg(const QString&, const QString&)` and `QAction::data()` are Qt 5.15 API; no Qt-6-only call, no POSIX path in product code, no `windows.h` name |

The test file now boots the real `GuiApplication` (`guitest::startGui`, `:121-122`) instead of a bare
`Engine::init(true)`, because the surface under test is the product's own status bar; the existing
case is unchanged and still passes. The file comes from the documented picker seam
(`setSessionTuningPicker`, `include/SessionTuningMenu.h:51`) and the expected text is the registry's
own `ControlResult::errorMessage`, so there is no sleep, no wall clock and no race: the message is
read in the same turn as the action trigger.

## RED - the regression test fails without the fix

```
$ cmake --build build --target SessionTuningMenuTest -j4 > logs/build-1.log 2>&1   EXIT=0
$ cd build/tests && ctest -R '^SessionTuningMenuTest$' --output-on-failure > logs/test-1-red.log 2>&1
                                                                                  EXIT=8
```

`logs/test-1-red.log`: "4 passed, 2 failed"; the two failures are the new cases, each on an empty
status bar, and the `QWARN` beside them is the refused load itself:

```
QWARN : ... mts.load_scale refused: '.../broken.scl' does not look like a .scl file
        (the .scl file declares 5 degrees but carries 2 interval lines)
FAIL! : ... aRefusedScaleLoadIsSaidInTheStatusBar() 'message.contains(QStringLiteral("mts.load_scale"))' returned FALSE. ()
   Loc: [../../tests/src/gui/SessionTuningMenuTest.cpp(193)]
FAIL! : ... aRefusedKeymapLoadIsSaidTheSameWay() 'message.contains(QStringLiteral("mts.load_keymap"))' returned FALSE. ()
   Loc: [../../tests/src/gui/SessionTuningMenuTest.cpp(217)]
```

(That log was written before the evidence-capture line was added to the refusal case; the second
`Loc` reads 220 in the 4b run below, which ran against the final file.)

## GREEN - the same test passes with the fix, family included

```
$ cmake --build build --target SessionTuningMenuTest zene -j4 > logs/build-2-green.log 2>&1  EXIT=0
$ cd build/tests && ctest -R '^SessionTuningMenuTest$' ... > logs/test-2-green.log 2>&1    EXIT=0
$ cmake --build build --target SessionTuningTest SessionTuningPublicationTest -j4 \
      > logs/build-4-family.log 2>&1                                                       EXIT=0
$ cd build/tests && ctest -R 'SessionTuning' --output-on-failure > logs/test-5-family.log 2>&1
                                                                                            EXIT=0
```

`logs/test-5-family.log`: `1/3 SessionTuningTest Passed`, `2/3 SessionTuningPublicationTest Passed`,
`3/3 SessionTuningMenuTest Passed`, "100% tests passed out of 3". (A first family run,
`logs/test-4-family.log`, exited 8 because those two core targets were not built in this tree at all
- "Unable to find executable ... Not Run"; they were built with the command above and rerun.)

## Step 4b - the test catches the bug (revert, rebuild, run, restore, rebuild, run)

```
$ git diff -- src/gui/SessionTuningMenu.cpp include/SessionTuningMenu.h > logs/fix.patch
                                                                        DIFF_EXIT=0   (logs/revert-1.log)
$ git apply -R logs/fix.patch                                           REVERSE_APPLY_EXIT=0
$ cmake --build build --target SessionTuningMenuTest -j4 > logs/build-5-reverted.log 2>&1   EXIT=0
$ cd build/tests && ctest -R '^SessionTuningMenuTest$' > logs/test-6-reverted-red.log 2>&1  EXIT=8
      -> "Totals: 4 passed, 2 failed"; FAIL! ...(193) 'message.contains("mts.load_scale")'
         returned FALSE; FAIL! ...(220) 'message.contains("mts.load_keymap")' returned FALSE
$ git apply logs/fix.patch                                              REAPPLY_EXIT=0 (logs/reapply-1.log)
$ cmake --build build --target SessionTuningMenuTest zene -j4 > logs/build-6-restored.log 2>&1  EXIT=0
$ cd build/tests && ctest -R '^SessionTuningMenuTest$' > logs/test-7-restored-green.log 2>&1    EXIT=0
      -> "100% tests passed out of 1"
```

## GUI harness (the changed GUI entry point) and screenshots

The control socket cannot click this entry: Load Scala Scale... opens a native file dialog and the
registry publishes no command that triggers a menu action, so the notice is driven in-process
through the product's own picker seam by the regression test (that is also what the screenshot below
shows). The socket half - that the same refusal is real in the shipped binary and leaves the scale
alone - is driven by `logs/harness-gui-1129.py` over the real `zene`:

```
$ QT_QPA_PLATFORM=offscreen python3 logs/harness-gui-1129.py <worktree>/build/zene <worktree> \
      logs/harness-out > logs/harness-2.log 2>&1                                        EXIT=0
```

`logs/harness-2.log`: `=== PASS ===  session-tuning refusal over the socket  ok`; refusal said
`'.../broken.scl' does not look like a .scl file (the .scl file declares 5 degrees but carries 2
interval lines)`; `mts.get_state` identical before and after; screenshot written.

Screenshots (both read this session, the notice is legible in each):

| What it shows | Path | sha256 |
| --- | --- | --- |
| The window after Edit > Session Tuning's Load Scala Scale... was given `broken.scl`: the status bar reads "Could not run mts.load_scale: '.../broken.scl' does not look like a .scl file (the .scl file declares 5 degrees but carries 2 interval...". Driver: `SESSION_TUNING_MENU_SHOT=<png> ctest -R '^SessionTuningMenuTest$'` (EXIT=0, `logs/test-3-shot.log`) | `.config/kads/zene/state/runs/gui-1129-...r1/logs/gui-1129-session-tuning-notice.png` | `db5f2a6503000d7bd9cb8c7248122760d96384c6f2d6ee9a863aac1c039063c5` |
| The socket's `window.screenshot` of `build/zene` after the same refusal was driven over the control socket | `.../logs/harness-out/gui-1129-refused-scala-load.png` | `9dfffc7b40fc79a1917e30f35a50d890a3e992f090b1f86dceff7e9c95b4aba6` |

## Gates (step 5)

```
$ FEATURE_CHECK_LOG_DIR=... python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
      > logs/gates-1.log 2>&1                                                          EXIT=0
```

| gate | result |
| --- | --- |
| fork-sources | PASS (exit 0) |
| all-sources-reproduce | PASS (exit 0) |
| no-upstream-regression | PASS (exit 0) |
| check-namespace | PASS (exit 0) |
| no-tautology | PASS (exit 0) |
| doc-figures | PASS (exit 0) |
| complexity | PASS - no new item in your files |
| file-length | PASS - no new item in your files |

`RESULT: PASS`. Both changed product files are fork-NEW (`src/gui/SessionTuningMenu.cpp` and
`include/SessionTuningMenu.h` are already in `tests/fork-sources.txt`), so no
`tests/upstream-modifications.txt` entry is owed; no new file was added.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `logs/test-6-reverted-red.log` EXIT=8 (4 passed, 2 failed). Restored:
  `logs/test-7-restored-green.log` EXIT=0 (100% passed). The patch reversed and re-applied is
  `logs/fix.patch` with `REVERSE_APPLY_EXIT=0` / `REAPPLY_EXIT=0` (`logs/revert-1.log`,
  `logs/reapply-1.log`).
- **The test is deterministic.** No sleeps and no wall clock. The seam is the product's own
  `setSessionTuningPicker` (`include/SessionTuningMenu.h:51`), which returns a `QTemporaryDir` file
  the test writes; the expected sentence is the registry's
  `mts.load_scale`/`mts.load_keymap` `errorMessage` obtained in the same test, compared with
  `QString::contains`; the status-bar message is read immediately after `QAction::trigger()` on the
  GUI thread. The 8 s `showMessage` timeout is never waited on.
- **Fix at the cause, callers and siblings consistent.** The cause is `run()`'s unattended branch
  (`src/gui/SessionTuningMenu.cpp:70`), which all four submenu entries share; the fix is in that one
  helper, so load-scale, load-keymap, reset and master-set are covered together. The only caller of
  `addSessionTuningMenu` is `src/gui/MainWindow.cpp:436`. The attended branch (the message box) is
  byte-for-byte unchanged, and the other menus with the same shape were deliberately left alone
  (Other findings) because they are separate findings.
- **No collateral damage.** No command, schema, snapshot, undo/journal or saved-file format is
  touched: `git diff --stat` is `include/SessionTuningMenu.h 3 +-`, `src/gui/SessionTuningMenu.cpp
  15 +-`, `tests/src/gui/SessionTuningMenuTest.cpp 142 +-`. Old projects load as before (nothing in
  the project format changed), and the added status-bar call cannot reject any caller: it only runs
  after a refusal and returns early when there is no main window (`sayUnattendedRefusal`).
  `mts.load_scale`, `mts.load_keymap`, `mts.reset` and `mts.master_set` behave exactly as before -
  `SessionTuningTest` and `SessionTuningPublicationTest` still pass (`logs/test-5-family.log`).
- **Verdict evidence (REAL, not ALREADY-FIXED/FALSE-POSITIVE).** `src/gui/SessionTuningMenu.cpp:57`
  at base 34b5e30a24 was the `qWarning`-only branch, `src/core/UnattendedRun.cpp:81-84` makes that
  branch the only reachable one in an agent instance, and the intended contract is stated at
  `src/gui/ControlCommandsShell.cpp:504-518` and `docs/CAPABILITIES-0.3.0.md:130` ("no modal may
  block a `--control-socket` instance"). The RED run above is the observed consequence.

## Other findings

- `src/gui/ChainPresetMenu.cpp:79`, `src/gui/ClipEditsMenu.cpp:79`,
  `src/gui/EffectHostingMenu.cpp:66` and `src/gui/ClipEffectsDialog.cpp:163` reduce a refusal to a
  `qWarning` in an unattended run exactly as Session Tuning did. They are separate findings and were
  not touched here.
- The shared `announce()` (`src/gui/CommandRun.cpp:108-118`) still returns before showing anything
  when the registry is headless, so every menu built on `addCommandAction` keeps the same
  invisible-refusal gap in an unattended instance. That is the still-open REAL-UNTESTED cluster 4052
  recorded in `docs/bunny-fixes-2026-10-05/gui/batch-05.md`.
- `tests/src/gui/SessionTuningMenuTest.cpp` now boots `GuiApplication`, so it emits the usual
  offscreen `PositionLine` minimum-size warnings during teardown; they are pre-existing in other GUI
  tests and are not caused by this change.
