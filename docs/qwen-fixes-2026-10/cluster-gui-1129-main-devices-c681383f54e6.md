FALSE-POSITIVE

# cluster gui-1129-main-devices-c681383f54e6 - "Devices footer switch ignores a valid left click"

**Verdict: FALSE-POSITIVE.** The footer's Devices switch works. In the real main window, a left click at the sweep's
coordinate opens Devices in the bottom region and closes the Note Editor, with the engine ready and with it not
ready. The sweep's own screenshots show the app was not in a clean, started state when it clicked. No product code
changed. One guard test was added for the exact interaction.

## Evidence

Sweep run: `~/.local/share/zene-bunny-fix/ux-sweep/buttons/runs/m0-train-56` (`results.jsonl:80`, `verdicts.jsonl:108`,
`shots/0079-pair.png`).

1. **The click path is sound (measured this session).** `PanelShortcutsTest` drives the real `MainWindow` (the GUI
   test application), 1600x1000, Arrange view, Note Editor open. A temporary probe found the Devices `ShellButton` at
   (306, 984) - the sweep's (306, 985) - with `childAt` returning that button. A `QTest::mouseClick` on it gave
   `devices visible=true, detail visible=false, checked=true`. It did the same after
   `ControlRegistry::setReady(false)` (`logs/probe-1.log`). The probe was replaced by the guard test below.
2. **The engine-starting notice cannot come from the panel toggle.** The footer switch runs
   `Shell.cpp:274-277` -> `dispatchWindowToggle` (`ControlCommandsWindow.cpp:198`) -> `window.toggle`, which is built by
   `guiCommand` with `requiresEngine = false` (`src/gui/ControlGuiSupport.cpp:41`), so `ControlRegistry::dispatch`
   (`ControlRegistry.cpp:283`) never refuses it with `engine_starting`. The "Mapping templates" float is titled by
   `controller.template_list` (`src/gui/ControllerTemplateMenu.cpp:84`), and that command runs only from
   `populateControllerTemplateMenu`, wired to `QMenu::aboutToShow` of the Edit > Controller Templates submenu
   (`src/gui/MainWindow.cpp:443`). So that submenu was being shown by the harness, not by the footer switch.
3. **The sweep's own screenshots show the app was not clean.**
   - `shots/0079-before.png` (the Devices trial): the splash screen is still up ("Preparing automation editor"), so
     the app was still starting (`GuiApplication.cpp:250-256`, the last init pump) when the click was sent. The "after"
     frame carries the Mapping-templates float over the footer.
   - `shots/0081-before.png` (the next trial, Pattern Editor, same footer): the Edit menu is open with the
     Controller Templates entry visible. A click outside an open popup menu closes the popup and is consumed by it,
     so the footer switch never receives it. That is the same harness state that produces the template-list float.
   - The neighbouring trials in the same run behave according to this: Mixer, Note Editor and Clip Launcher footer
     switches PASS (`verdicts.jsonl:106,107,111`), as does the Devices tab (`verdicts.jsonl:54,148`).
4. **Hit-testing on the real window** (point 1) rules out a covered switch at the clicked coordinate.

Not established: which harness step left the menu open or clicked during startup. That is the sweep's concern (it
should wait for the splash to finish and close open popups before each trial).

## Guard test (added)

`tests/src/gui/PanelShortcutsTest.cpp`, `aFooterPanelSwitchOpensItsPanelBeforeTheEngineIsReady`: in the real main
window it clicks the footer Devices switch with the Note Editor open, for `setReady(true)` and `setReady(false)`,
and asserts Devices is visible, the Note Editor closed, the bottom region's open panel is `devices` and the switch is
checked. Deterministic: synchronous `QTest::mouseClick`, no timers or sleeps. Small helper `footerSwitch()` added in
the same file.

There is no product fix, so there is no fix to revert for a red/green run. A **mutation check** shows the test
catches the one thing that could really make a footer switch refuse during startup: marking `window.toggle` as
`requiresEngine = true` (`logs/mutation.patch`).

## Commands and exit codes (`L` = `~/.config/kads/zene/state/runs/gui-1129-main-devices-c681383f54e6.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| probe build | `cmake --build build --target PanelShortcutsTest -j4 > $L/build-1.log` | 0 |
| probe run | `cd build/tests && ./PanelShortcutsTest probeFooterDevices > $L/probe-1.log` | 0 (3 passed) |
| mutation build (`$L/mutation.patch`) | `cmake --build build --target PanelShortcutsTest -j4 > $L/build-red.log` | 0 |
| **RED** with mutation | `cd build/tests && ./PanelShortcutsTest aFooterPanelSwitchOpensItsPanelBeforeTheEngineIsReady > $L/test-red.log` | **1**: `'shell->model().isVisible(QStringLiteral("devices"))' returned FALSE. (the Devices switch ignored the click)` (`PanelShortcutsTest.cpp:506`) |
| restore | `git apply -R $L/mutation.patch` (`git diff --stat -- src` empty) | 0 |
| rebuild | `cmake --build build --target PanelShortcutsTest -j4 > $L/build-green.log` | 0 |
| **GREEN** single slot | `./PanelShortcutsTest aFooterPanelSwitchOpensItsPanelBeforeTheEngineIsReady > $L/test-green.log` | **0** (3 passed, 0 failed) |
| family | `cd build/tests && ctest -R PanelShortcutsTest --output-on-failure > $L/ctest-green.log` | 0 (1/1 passed) |
| neighbour | `cmake --build build --target ShellHomesTest -j4 > $L/build-homes.log`; `ctest -R '^ShellHomesTest$' > $L/ctest-homes.log` | 0; 0 (1/1 passed) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates.log` | 0: all 8 rows PASS |

## Self-check

- **Regression test fails with the product change reverted and passes with it.** No product change exists
  (FALSE-POSITIVE). The guard is mutation-checked instead: exit 1 with the mutation (`test-red.log`), exit 0 restored
  (`test-green.log`).
- **Deterministic.** Synchronous `QTest::mouseClick`; no sleeps, timers or wall clock.
- **Callers and siblings.** `dispatchWindowToggle` callers (`Shell.cpp:275`, `ShellRegionTabs.cpp:202`,
  `ShellFloating.cpp:181`, `MainWindow.cpp:156,1394`) all go through the same `window.toggle`. Earlier clusters
  (gui-1105-main-devices, -automation, gui-1114-tab-mixer-mute-master) found the same harness-cause pattern.
- **No collateral damage.** Only a test and this report were added; no product, saved-data or load path changed.
- **Realtime / undo / commands.** Nothing touched; no control command added.
- **FALSE-POSITIVE evidence.** `src/gui/ControlGuiSupport.cpp:41`, `src/gui/ControlCommandsWindow.cpp:198`,
  `src/gui/shell/Shell.cpp:274-277`, `src/gui/ControllerTemplateMenu.cpp:84`, `src/gui/MainWindow.cpp:443`, sweep
  `shots/0079-pair.png`, `shots/0081-pair.png`.
- **Unverified.** I did not reproduce the exact harness state (startup splash or open Edit menu) in a test; the
  explanation of the missed click rests on the sweep screenshots plus the passing real-window click.

Delegation: Haiku built and ran the probe, then ran the mutation RED / restore / GREEN / family runs and reported
exit codes; I checked the logs and the diff myself.

## Other findings

- The sweep's T03 note is fair: the template-list refusal text shows `engine_starting` / `control.ping` jargon to the
  user when the Controller Templates submenu is opened before the engine is ready
  (`ControllerTemplateMenu.cpp:157`). Not changed here.
