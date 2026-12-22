FIXED

gui-1202-session-a-session-tuning-menu-t13-6df5d524a1d5: FIXED

(`LOGS` below is `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-a-session-tuning-menu-t13-6df5d524a1d5.r1/logs`;
every command was run from the worktree root unless it starts with `cd build/tests`.
Base of this branch: `4a2f1a27cf`.)

## What the finding claimed, and what the code did

Luna's sweep (050/m0-train-59) loaded the deliberately invalid `broken.scl` through
Edit > Session Tuning > Load Scala Scale... and saw the bottom status bar carry a clipped error
beginning `Could not run mts.load_scale:`, with an internal command id and the file's path, and no
recovery step.

Verdict: **REAL**, on the branch as cut. The refusal helper was
`src/gui/SessionTuningMenu.cpp:81` (base `4a2f1a27cf`):

```cpp
void sayUnattendedRefusal(const QString& command, const QString& reason)
{
	qWarning("%s refused: %s", qPrintable(command), qPrintable(reason));
	MainWindow* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
	if (window == nullptr) { return; }
	showRefusalBox(window, reason);
	window->statusBar()->showMessage(QMenu::tr("Could not run %1: %2").arg(command, reason), 8000);
}
```

Three things are wrong there, and the run reproduced exactly the sweep's line
(`LOGS/test-2-red.log`, before any product change):

```
FAIL!  : SessionTuningMenuTest::aRefusedScaleLoadIsSaidInTheStatusBar()
'message.startsWith(QStringLiteral("Could not load the Scala scale"))' returned FALSE.
(Could not run mts.load_scale: '/home/.../broken.scl' does not look like a .scl file
 (the .scl file declares 5 degrees but carries 2 interval lines))
```

1. `command` is the registry's id (`mts.load_scale`), not anything a person clicked, and it is the
   head of the line.
2. `reason` is the parser's sentence with the whole path in it - ~200 characters against a window
   that shows ~110 - so the end, the only part that explained anything, was cut off.
3. Neither the line nor the box offered a way forward: the box's text was the bare reason
   (`showRefusalBox`, base `:60-70`), and `QMessageBox` was given no informative line.

The one half of the finding that was already handled is the covered box: `gui-1201` had already
added `raise()` + `activateWindow()` (base `:66-68`), and this session's runs show no regression
there (`QWARN ... This plugin does not support raise()` is the offscreen platform, not the code).
That half is untouched by this fix.

## The fix (smallest change at the cause)

`src/gui/SessionTuningMenu.cpp` only - no header, no command, no schema:

- `refusalWords(command)` (`src/gui/SessionTuningMenu.cpp:60-86`, new): the pair a refusal says - the entry's own name
  (`"Could not load the Scala scale"`) and one way forward
  (`"Choose a valid .scl file; the current tuning is unchanged."`). It names **all four** entries
  `addSessionTuningMenu()` dispatches through `run()`: `mts.load_scale`, `mts.load_keymap`,
  `mts.reset`, `mts.master_set` (the fallback), so no entry can reach the screen as an id.
  CCN 5.
- `sayUnattendedRefusal(command, words, reason)` (`:111-118`): the status bar now says
  `"<what>. <forward>"` and nothing else; the id and the reason stay in the log line (`qWarning`)
  and in the box, which wraps them.
- `showRefusalBox(parent, reason, forward)` (`:94-104`): one added line, `:98`
  `box->setInformativeText(forward)` - the reason says what went wrong, the informative line says
  what to do about it.
- `run()` (`:120-131`): the attended branch says the same pair, so the two paths into the same
  function agree: `QMessageBox::warning(..., "%1.\n\n%2\n\n%3")` = name, reason, way forward.

Callers and siblings checked:

- `showRefusalBox` has exactly one caller (`sayUnattendedRefusal`), `sayUnattendedRefusal` exactly
  one (`run`). `run` has exactly four call sites in this file: the two `addLoad` entries, Reset,
  and the master toggle - all four are in `refusalWords`.
- The attended (non-`isUnattendedRun()`) path was the sibling that could have drifted; it now
  carries the same way forward.
- `sessionTuningStatusText` (the menu's own line) is not in this path and is unchanged.
- The menu's other `run()` callers are covered by the tests, not only by reading: `mts.reset` and
  `mts.master_set` go through the same `refusalWords` fallback, and
  `aScaleIsLoadedAndResetFromTheMenu` still drives both entries green.
- There is no second copy of this helper: `src/gui/EffectHostingMenu.cpp:62` and
  `src/gui/TrackFolderMenu.cpp:45` have their own `run()` that says nothing in the status bar, and
  `src/gui/ControlCommandsShell.cpp:514-516` is the one other "Could not run <id>" line (Other
  findings).

## Regression test

`tests/src/gui/SessionTuningMenuTest.cpp` - the existing test file for this area:

- `aRefusedScaleLoadIsSaidInTheStatusBar` (existing, rewritten to the contract the finding asks
  for): the line starts `Could not load the Scala scale`, contains no `mts.` id, no path, names
  `.scl`, says `unchanged`, and is at most `kOneStatusLine` (120) characters.
- `aRefusedKeymapLoadIsSaidTheSameWay` (existing, same rewrite for the sibling entry).
- `theRefusalBoxSaysWhatToDoNext` (new): the box's `text()` carries no command id, and its
  `informativeText()` names the file kind and what the refusal left alone.

No skip was added and none is in the file: the branch's diff of
`tests/src/gui/SessionTuningMenuTest.cpp` adds no `QSKIP`/`QEXPECT_FAIL` line, and every slot above
runs (`Totals: 12 passed, 0 failed, 0 skipped, 0 blacklisted` in `test-8-gui-harness.log`).
No wall clock, no sleep: the picker is injected through the
product's own seam `setSessionTuningPicker()`, the fixture files are written to a `QTemporaryDir`,
and the outcome is read from the registry (`mts.get_state`) and from the widget state.

## Test matrix

| path | case | what holds |
| --- | --- | --- |
| normal | `aScaleIsLoadedAndResetFromTheMenu`, `aLoadThatWorksSaysNothingInTheStatusBar`, `aLoadThatWorksRaisesNoWarning` | a valid `.scl` loads, the line names it, Reset turns it off, nothing is said over a load that worked |
| failure | `aRefusedScaleLoadIsSaidInTheStatusBar`, `aRefusedKeymapLoadIsSaidTheSameWay`, `theRefusalBoxSaysWhatToDoNext`, `aRefusedScaleLoadRaisesANonModalWarning`, `aRefusedKeymapLoadRaisesItsOwnWarning` | the refusal is said in words with a way forward, the box is non-modal and carries the full reason, the previous tuning stays |
| exhaustion | `repeatedRefusalsLeaveTheWindowAnswering` | two refusals raise two boxes and the window still answers `mts.get_state` |
| reconfiguration | `aScaleIsLoadedAndResetFromTheMenu` | Reset to 12-TET after a load; the menu line follows `mts.get_state` |
| audio thread | not reachable | the diff is a `QMenu` handler on the GUI thread; `mts.load_scale`'s single `tableMutation` undo step is untouched, nothing allocates or locks on the render path |
| platforms | Qt 5.15 / MSVC / macOS | `QMessageBox::setInformativeText` (Qt 4.2+), `QString::arg(QString, QString)` and `QLatin1String` comparison are Qt 5 API; no Qt-6-only call, no `windows.h` name, no `std::filesystem` |

## Commands (exact, with exit codes)

| command | exit | log |
| --- | --- | --- |
| `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` (baseline, before any edit) | 0 | `test-1-baseline.log` |
| `cmake --build build --target SessionTuningMenuTest -j4` (RED) | 0 | `build-2-red.log` |
| `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` (RED) | **8** | `test-2-red.log` |
| `cmake --build build --target zene SessionTuningMenuTest -j4` (GREEN) | 0 | `build-3-green.log` |
| `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` (GREEN) | 0 | `test-3-green.log` |
| `cmake --build build --target SessionTuningTest SessionTuningPublicationTest MicrotunerScaleFileTest -j4` | 0 | `build-4-family.log` |
| `cd build/tests && ctest -R 'SessionTuning\|Microtuner' --output-on-failure` | 0 | `test-9-family-restored.log` |
| `git diff -- src/gui/SessionTuningMenu.cpp > $LOGS/fix.patch` | 0 | `step4b-1-diff.log` |
| `git apply -R $LOGS/fix.patch` | 0 | `step4b-1-diff.log` |
| `cmake --build build --target SessionTuningMenuTest -j4` (product fix reverted, tests kept) | 0 | `build-5-reverted.log` |
| `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` (reverted) | **8** | `test-6-reverted-red.log` |
| `git apply $LOGS/fix.patch` | 0 | `step4b-2-restore.log` |
| `cmake --build build --target zene SessionTuningMenuTest -j4` (restored) | 0 | `build-6-restored.log` |
| `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` (restored) | 0 | `test-7-restored-green.log` |
| `cd build/tests && QT_QPA_PLATFORM=offscreen SESSION_TUNING_MENU_SHOT=$LOGS/screenshot-status-bar.png SESSION_TUNING_NOTICE_SHOT=$LOGS/screenshot-refusal-box.png ./SessionTuningMenuTest` (GUI harness) | 0 | `test-8-gui-harness.log` (12 passed) |
| `FEATURE_CHECK_LOG_DIR=$LOGS/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log` |

The single RED-run family log `test-4-family.log` (exit 8) is a first attempt whose three
executables had never been built in this tree (`Unable to find executable`); `build-4-family.log`
built them and `test-9-family-restored.log` ran them all green. Nothing was skipped, and no check
was changed to make it pass.

`gate-1.log` (the full PASS/FAIL table):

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
```

### GUI evidence

The changed entry point is the Session Tuning menu's refusal path, and it was driven by the real
`QAction` (`item(menu, "Load Scala Scale...")->trigger()`), not by calling `mts.load_scale`: the
test's fixture picker replaces the file dialog through the product seam, so the menu item itself
runs.

- `LOGS/screenshot-status-bar.png` (sha256
  `c8b7d17f665aae0468ecf5ca3c6b8775794db409d0214fa296da3bba7601f429`): the main window as the
  refusal left it - the bottom bar reads, unwrapped and unclipped,
  `Could not load the Scala scale. Choose a valid .scl file; the current tuning is unchanged.`
- `LOGS/screenshot-refusal-box.png` (sha256
  `3667e35cd4dcde68961afcdff288462f0675e1b5685fe3db52663e54eb0db9b7`): the warning box the same
  click raised - the registry's full reason (path and parser detail) and, under it, the
  informative line `Choose a valid .scl file; the current tuning is unchanged.`

A control-socket `window.screenshot` of this dialog is not reachable: the `.scl` picker is a
`QFileDialog` with no agent-clickable step, and `setSessionTuningPicker()` (the product's own test
seam) is in-process only. The registry command was deliberately NOT used instead - it is the path
the changed menu item drives, so calling it directly would prove nothing about the GUI.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R $LOGS/fix.patch`, EXIT 0): rebuild EXIT 0 (`build-5-reverted.log`), the
  test run `cd build/tests && ctest -R SessionTuningMenuTest --output-on-failure` **EXIT 8**
  (`test-6-reverted-red.log`), three `FAIL!` lines - the two status-bar cases and
  `theRefusalBoxSaysWhatToDoNext`. Restored (`git apply $LOGS/fix.patch`, EXIT 0): rebuild EXIT 0
  (`build-6-restored.log`), the same run **EXIT 0** (`test-7-restored-green.log`). The first RED
  run (`test-2-red.log`, EXIT 8) is the same test against the untouched product code.
- **The test is deterministic.** No wall clock, no sleep, no thread. The file picker is injected
  through the product's seam `setSessionTuningPicker(lambda)`, fixtures are written to a
  `QTemporaryDir` created by `initTestCase`, the expected reason is read from the registry
  (`ControlRegistry::instance()->invoke("mts.load_scale", ...)`) rather than compared to a string
  literal, and the box is found by its `objectName` + exact `text()`. The one numeric bound is a
  character count (`kOneStatusLine = 120`), not a rendered width.
- **The fix is at the cause and complete.** The cause was the pair of strings handed to
  `showMessage()`/`QMessageBox` in `run()`/`sayUnattendedRefusal()`; both were replaced by one
  source of truth (`refusalWords`) used by the unattended path, the attended path and the box. The
  four entries `run()` serves are all named; the only caller of `showRefusalBox` was updated with
  it; `sessionTuningStatusText` is a different path and untouched. No header changed, so no target
  needed rebuilding beyond `zene`, the test and the tuning family, which were rebuilt.
- **No collateral damage.** Nothing persisted changed: no save format, no setting, no command, no
  schema, no `ControlCommandsSnapshot` (the diff is two files, a GUI handler and its test). No
  limit was added: `kOneStatusLine` is a test-only bound on the new string, not a product check.
  Old projects load as before - `mts.load_scale`/`mts.load_keymap` keep their single
  `tableMutation` snapshot step, and the refusal path still writes nothing.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE:** not claimed. The verdict is FIXED and
  the pre-fix code is quoted above from base `4a2f1a27cf`.
- **Sibling commands in the command files I changed:** none - no file matching
  `ControlCommands*`, `ControlReversibilityTable*` or `ControlRegistry*` is in the diff, so no
  command family was touched.

## Other findings

- `src/gui/ControlCommandsShell.cpp:514-516` uses the same shape (`"Could not run %1: %2"` with the
  command id and the registry's reason) for the refusals of its own menu actions. It is the same
  defect in a different menu, outside this finding's scope; not changed here. The other menus with
  a `run(command, args)` helper - `src/gui/EffectHostingMenu.cpp:62` and
  `src/gui/TrackFolderMenu.cpp:45` - say nothing in the status bar at all, so there is no wording of
  theirs to keep consistent, and there is no shared helper my change should have been made in.
- The attended branch of `run()` still uses a modal `QMessageBox::warning()`, which is correct for
  a person but would block an agent - it is unreachable there because `isUnattendedRun()` guards it.
