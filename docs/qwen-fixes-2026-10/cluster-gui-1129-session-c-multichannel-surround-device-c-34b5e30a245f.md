FIXED

# cluster gui-1129-session-c-multichannel-surround-device-c-34b5e30a245f — "Inspector Add Insert opens an API form instead of an effect picker"

Verdict: REAL and FIXED at the cause. The Inspector's **Add Insert...** built its button through the generic
`commandButton()` helper with the `plugin.load` `CommandCall`'s `ask` flag set and only `target` fixed, so one
click showed a `CommandForm` — an agent/API surface, not an effect picker. It now opens the searchable
`DevicePicker` the Device panel and the effect rack use and runs the same `plugin.load` the socket takes, with
the chosen `dev-<n>`, on the chain its button stands under (the channel's inserts, or `ch-<n>/post`).

## 1. The defect in the code (before this change)

- `src/gui/shell/InspectorChannelRouting.cpp:146` (historical line; the same line in this tree before the fix):
  `commandButton(QObject::tr("Add Insert..."), CommandCall{"plugin.load", {{"target", id}}, {}, tr("Add an
  insert"), true}, parent, rebuild)` — `ask` is the last-but-one field before `true`. It is built once in
  `addChain()`, so both chain headings (Inserts and Post-Fader Inserts) got it.
- `src/gui/CommandRun.cpp:115-136` decides form-vs-dispatch: it walks the command's schema properties and
  `nothingToAsk` is true only when **every** property is fixed. `plugin.load`'s properties are `target`,
  `device`, `chain`, `position` (`src/core/ControlCommandsPlugin.cpp:285-289`), so with only `target` fixed it
  fell through to `new CommandForm(call, parent)` at `CommandRun.cpp:130-135`: the form whose fields/help Luna's
  sweep read as `plugin.param_get / plugin.param_set`, `fx-<n>` and `Command ID: plugin.load`.
- `src/gui/shell/InspectorChannelRouting.cpp:102-121` (after) — `addInsertButton()`: `DevicePicker::pick(self,
  DevicePicker::Kind::Effect, tr("Add an insert"))`, then
  `runCommand(self->window(), CommandCall{"plugin.load", {{"target", target}, {"device", device}}, {}, title,
  false})`, i.e. `ask` false, and `rebuild()` only when it succeeded. Used at `:168`.

## 2. Every caller and sibling checked

`plugin.load` routes in `src/gui` (21 line hits, full list from the search):

| site | route | verdict |
|---|---|---|
| `src/gui/shell/InspectorChannelRouting.cpp:146` | `commandButton(..., ask=true)` | **the defect** — replaced |
| `src/gui/shell/DevicePanel.cpp:180-190` | `DevicePicker::pick` then `plugin.load` `ask=false` | already correct; the model this fix follows |
| `src/gui/EffectRackView.cpp:252-257` | `DevicePicker::pick` then the command | already correct |
| `src/gui/EffectDeviceMenu.cpp:60-77`, `:247-253` | `DevicePicker::pick` (`insertBeside`, `replaceWith`) | already correct |
| `src/gui/PatcherCanvas.cpp:264-266` | `DevicePicker::pick` then `plugin.load` | already correct |
| `src/gui/shell/DeviceActionMenu.cpp:131-135` | `DevicePicker::pick` (Replace Instrument...) | already correct |
| `src/gui/ClipEffectsDialog.cpp:243-245` | `DevicePicker::pick` | already correct |
| `src/gui/ControlCommandsPluginActions.cpp:139-143` | `DevicePicker::pick` (selected_load) | already correct |
| `src/gui/DrumRackPanel.cpp:258-264` | a menu of the catalogue's devices | not a form; unchanged |

`commandButton()` itself stays: the sends' **Add Send...** (`mixer.send_to`, a route with a channel `to`, not a
device) keeps its form and is untouched. The post-fader path goes through the same `addChain()`, and its target
(`postinserts::targetOf(id)`, line 154) is passed straight to `plugin.load`, which resolves `ch-<n>/post`
(`src/core/ControlCommandsDsp.cpp:110-117`); the test proves that chain receives the device.

## 3. Test matrix (written before the edit)

| path | how it is covered | result |
|---|---|---|
| normal: click → picker, not a form | `addInsertOpensTheDevicePicker`: real `QPushButton::click()` on the real button, the picker answered through its own seam | GREEN, RED without the fix (`forms(): 1`) |
| normal: the chosen device lands on the chain the button stands under | `thePickedDeviceLandsOnTheButtonChainsChain`: inserts button → `m_fxChain`, post-fader button → `m_postInserts` | GREEN, RED without the fix (`beforeTheFader(): 0`) |
| cancel path | the same test case answers the picker with an empty id: neither chain changes, no rebuild | GREEN |
| failure path (a device this build can no longer load) | `aRefusedDeviceIsShownAndAddsNothing`: `dev-999999` refused, no form, no change, no rebuild | GREEN, RED without the fix (`forms(): 1`) |
| exhaustion / reconfiguration | the owner's `rebuild` contract after a successful load (`rebuilds >= 1`) and after a refusal (`== 0`), and two chain targets from one helper | GREEN |
| undo | two clicks are two steps: `control.undo` takes the post device back first, then the inserts' one | GREEN |
| audio-thread constraints | not reachable: the change is a `QPushButton` slot on the GUI thread; no render/`processImpl`/`play` code, no allocation, lock, wait or log on the audio path. Nothing added to the audio thread | n/a by construction |
| supported-platform build | `QPointer`, `QPushButton`, `QStringLiteral`, init-capture lambdas: Qt 5.15 and Qt 6, no Qt-6-only API, no POSIX path in the test | PASS (built here with Qt 6.12) |
| build prerequisite | the load case needs one effect the build can load, so the target depends on the `amplifier` module (`if(TARGET amplifier)`) and gets `LMMS_TEST_PLUGIN_DIR` like `DevicePanelTest` | built here (`build/plugins/libamplifier.so`) |

## 4. The regression test

`tests/src/gui/InspectorChannelRoutingTest.cpp` (new, registered as a target in `tests/CMakeLists.txt`, list
entry + `QT_QPA_PLATFORM=offscreen` + the plugin-directory group, and in `tests/all-sources.txt`). It builds the
Inspector's own routing section (`inspectorrouting::routingSection`, the widget `InspectorPanel.cpp:447` makes)
for a fresh mixer channel, finds its two `Add Insert...` buttons and clicks them. No `QSKIP`, no `QEXPECT_FAIL`;
the picker is answered by `DevicePicker::setChooser` (`include/DevicePicker.h:88-89`), so no modal dialog, timer,
sleep or event-loop wait is involved.

## 5. Commands and EXIT codes

LOGS = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-c-multichannel-surround-device-c-34b5e30a245f.r1/logs`

| step | command | exit / log |
|---|---|---|
| build the test target (first attempt, before CMake had seen the new target) | `cmake --build build --target InspectorChannelRoutingTest -j4` | 2, `01-build-red-test.log` (`No rule to make target`) |
| rebuild after the `tests/CMakeLists.txt` change (regenerates makefiles) | `cmake --build build --target zene -j4` | 0, `02-build-reconfigure.log` |
| build the test, product unchanged | `cmake --build build --target InspectorChannelRoutingTest -j4` | 0, `03-build-red-test.log` |
| RED (first run; the load case then still asked for a `builtin` device this build has none of) | `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | 8, `04-test-red.log` — 3 failed |
| build after the test's device lookup was corrected (this also built `amplifier` through the new dependency) | `cmake --build build --target InspectorChannelRoutingTest -j4` | 0, `07-build-red-test.log` |
| **RED, product unchanged** | `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | **8**, `08-test-red.log`: `Actual (s.forms()): 1`, `Actual (s.beforeTheFader()): 0`, `Actual (s.forms()): 1` |
| build with the fix | `cmake --build build --target zene InspectorChannelRoutingTest -j4` | 0, `09-build-green.log` |
| **GREEN** | `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | **0**, `10-test-green.log` (1/1) |
| build the family | `cmake --build build --target DevicePanelTest EffectRackAddTest RackMenuTest CommandFormTest EffectDeviceMenuTest -j4` | 0, `11-build-family.log` |
| family | `cd build/tests && ctest -R '^(InspectorChannelRoutingTest\|DevicePanelTest\|EffectRackAddTest\|RackMenuTest\|CommandFormTest\|EffectDeviceMenuTest)$' --output-on-failure` | 0, `12-test-family.log` (6/6) |
| 4b: save the product diff | `git diff -- src/gui/shell/InspectorChannelRouting.cpp > LOGS/fix.patch` | 0, 50 lines |
| 4b: revert the product change | `git apply -R LOGS/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene InspectorChannelRoutingTest -j4` | 0, `13-build-red-reverted.log` |
| 4b: **RED again** | `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | **8**, `14-test-red-reverted.log` — `Actual (s.forms()): 1` at `InspectorChannelRoutingTest.cpp(149)`, `Actual (s.beforeTheFader()): 0` at `(169)`, `Actual (s.forms()): 1` at `(195)` |
| 4b: restore the fix | `git apply LOGS/fix.patch` | 0 |
| 4b: rebuild | `cmake --build build --target zene InspectorChannelRoutingTest -j4` | 0, `15-build-green-restored.log` |
| 4b: **GREEN again** | `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | **0**, `16-test-green-restored.log` (1/1) |
| GUI harness (shell driver over the control socket, `window.screenshot`) | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene LOGS/gui` | 0, `18-gui-harness-control-shell.log` — `PASS: shell control-surface driver (every check held)` |
| GUI evidence for the changed entry point (round 1; **superseded** by §6 — it captured the Inspector before the click, which the review sent back) | `cd tests && QT_QPA_PLATFORM=offscreen python3 LOGS/gui-evidence.py ../build/zene LOGS/gui` | 0, `17-gui-evidence.log`; `LOGS/gui/inspector-add-insert.png` |
| gates, first run (the new test file was untracked, so the manifest could not reproduce from `git ls-files`) | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1, `19-feature-check.log` — `FAIL fork-sources`, `FAIL all-sources-reproduce` |
| gates, after `git add` of the new test | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check-2 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, `20-feature-check-2.log` — all eight rows PASS |
| pre-submit check (before the commit) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> <cluster>` | 1, `21-submit-check-before.log` (nothing committed yet) |

`LOGS/gui-evidence.py` is a scratch driver kept in the log folder, not in the repository: the control surface
has no "click this widget" command, so the click itself is driven by the Qt regression above and the driver
records the resulting screen — the Mix view with the Inspector's "MIXER CHANNEL / Mixer channel - ch-9"
section, its INSERTS and POST-FADER INSERTS headings and one "Add Insert..." button under each.

## 6. Round 2 — the GUI capture the review asked for

The review accepted the fix and both red/green runs, and sent back one point: the GUI artifact of round 1 showed
the Inspector *before* the click, so it proved nothing about the picker. That was accurate — `gui-evidence.py`
round 1 selected the channel and called `window.screenshot` at once. The reason it did not click is that the
control surface has no "click this widget" command (`window.*` 49 commands, none of them a pointer injection;
`window.screenshot` can only render the main window or the window the platform reports active), so round 1's
driver could reach the state but not the interaction.

`tests/src/gui/InspectorAddInsertCaptureTest.cpp` (new target, registered) now drives the whole interaction and
renders it in three frames:
1. `inspector-add-insert-before.png` — the shell's own Inspector panel showing `Mixer channel - ch-3` with an
   empty INSERTS list and both `Add Insert...` buttons (`window.screenshot {window: "main"}`).
2. `inspector-add-insert-picker.png` — **the picker the button opens**: the searchable `DevicePicker` with its
   search field, the Name / Type / Format / Vendor / State columns and rows `Amplifier | Effect | Built-in |
   Zene Studio`, `Mono Amplifier | Effect | LADSPA | …`, `9 device(s)`, `Add Device` / `Cancel`. It is rendered
   with the product's own command, `window.screenshot {window: "active"}`
   (`src/gui/ControlCommandsShell.cpp:391-427`), while the modal is open; the harness asserts the PNG's size
   equals the dialog's, so it is the dialog and not another window. The offscreen platform keeps no active-window
   bookkeeping of its own, so the harness asks the dialog to activate itself first (`QWidget::activateWindow`,
   the non-deprecated call); when that leaves another window active it falls back to the dialog's own `grab()`
   and records which mechanism was used — in this run: `window.screenshot window=active`.
3. `inspector-add-insert-loaded.png` — the resulting state: the same Inspector, INSERTS now listing `Amplifier`
   (the device the picker answered with, `dev-0`), still one real click and one `plugin.load`.

The harness also asserts, in the same run: the modal's class is `lmms::gui::DevicePicker` (not `CommandForm`),
the panel holds no `CommandForm`, the chain holds exactly one effect, and its `displayName()` starts with
`Amplifier`. Picker rows printed to the log (`17-capture-final.log`) are the textual half of frame 2.

Commands (LOGS2 = `…/gui-1129-session-c-multichannel-surround-device-c-34b5e30a245f.r2/logs`):

| step | command | exit / log |
|---|---|---|
| build (CMake had to see the new target first) | `cmake --build build --target zene -j4` | 0, `01-build-reconfigure.log` |
| build the capture harness | `cmake --build build --target InspectorAddInsertCaptureTest -j4` | 0, `09-build-capture-5.log` (two earlier builds: 2, `02-build-capture.log` `QPair::value`, `07-build-capture-4.log` a local named `shot` shadowing the helper) |
| **capture (the artifact)** | `cd build/tests && QWEN_CAPTURE_DIR=LOGS2/gui ./InspectorAddInsertCaptureTest` | **0**, `17-capture-final.log`, `Totals: 3 passed, 0 failed` |
| RED, product change reverted | `git diff 02472cf8ce^ 02472cf8ce -- src/gui/shell/InspectorChannelRouting.cpp > LOGS2/fix.patch` (0, 50 lines) then `git apply -R LOGS2/fix.patch` (0) | — |
| RED build and run | `cmake --build build --target zene InspectorChannelRoutingTest -j4` (0, `11-build-red.log`); `cd build/tests && ctest -R '^InspectorChannelRoutingTest$' --output-on-failure` | **8**, `12-test-red.log` — `Actual (s.forms()): 1`, `Actual (s.beforeTheFader()): 0` |
| GREEN, fix restored | `git apply LOGS2/fix.patch` (0); `cmake --build build --target zene InspectorChannelRoutingTest InspectorAddInsertCaptureTest -j4` (0, `13-build-green.log`); the same `ctest` | **0**, `14-test-green.log` (1/1) |
| family (with the capture harness) | `cmake --build build --target DevicePanelTest EffectRackAddTest RackMenuTest CommandFormTest EffectDeviceMenuTest -j4` (0, `15-build-family.log`); `cd build/tests && ctest -R '^(InspectorChannelRoutingTest\|InspectorAddInsertCaptureTest\|DevicePanelTest\|EffectRackAddTest\|RackMenuTest\|CommandFormTest\|EffectDeviceMenuTest)$' --output-on-failure` | **0**, `16-test-family.log` (7/7) |
| gates | `FEATURE_CHECK_LOG_DIR=LOGS2/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, `18-feature-check.log`, all eight rows PASS |

Artifacts (1600x1000 / 840x589 PNGs, `sha256`):
- `LOGS2/gui/inspector-add-insert-picker.png` `f00d97f37b2cb38665b487354edd51dbbf989e088393a7a02cf0c5031dba1c10`
- `LOGS2/gui/inspector-add-insert-loaded.png` `e67ee03e15e8a4b639c3c9e5937f8938d01dc8bde860d9a5089bbf2f314d39c4`
- `LOGS2/gui/inspector-add-insert-before.png` `babb589c306d617bdec0bb43c8fb57f913e78e5880b08234cdd45511133e69e7`

The round-1 artifact (`…gui-1129-…r1/logs/gui/inspector-add-insert.png`) is superseded by these three and is no
longer named in the proof manifest.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `git apply -R LOGS/fix.patch` (exit 0) → `cmake --build build --target zene InspectorChannelRoutingTest -j4`
  (exit 0, `13-build-red-reverted.log`) → `ctest -R '^InspectorChannelRoutingTest$'` **exit 8**
  (`14-test-red-reverted.log`: `Actual (s.forms()): 1` — the plugin.load form was built by the click,
  `Actual (s.beforeTheFader()): 0` — nothing was loaded). Restored: `git apply LOGS/fix.patch` (exit 0) →
  rebuild (exit 0, `15-build-green-restored.log`) → the same `ctest` **exit 0**, "100% tests passed out of 1"
  (`16-test-green-restored.log`). The same RED/GREEN pair was seen before touching the patch: `08-test-red.log`
  (exit 8) and `10-test-green.log` (exit 0). `LOGS/proof.json` records red_exit 8, green_exit 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The picker is answered by its own seam
  `DevicePicker::setChooser` (`include/DevicePicker.h:88-89`, honoured at `src/gui/shell/DevicePicker.cpp:277-282`),
  the click is a synchronous `QPushButton::click()`, the device id comes from `plugin.list` (its own description: "each with a dev-<n> id that is
  deterministic for the binary", `src/core/ControlCommandsPlugin.cpp:92-97`) and the assertions read the chain
  model directly. No `QTest::qWait`, `qSleep`, `QTimer` poll or elapsed-time assertion is used; the section's own
  250 ms device-follow timer (`followDevices`) never fires because the test never spins the event loop.
- **The fix is at the cause and complete: every caller and sibling checked.** §2 lists every `plugin.load` route
  in `src/gui`: this file's line was the only one still asking for a form, and each sibling already uses the same
  picker. Both chains that the changed helper feeds (the channel's inserts and its post-fader inserts, via
  `addInserts` (`:172-176`) into `addChain` (`:168`)) are driven by the test, and the send button that still uses
  `commandButton()` is untouched.
- **No collateral damage.** No save/load, project or command-schema change: the fix only chooses which UI asks
  for the device. Old projects load exactly as before (nothing in the file format changed) and the button still
  runs `plugin.load`, so a script, an undo step or a project reload sees the same effect and the same `fx-<n>`.
  No limit or check was added, and `plugin.load`'s own schema/validation is untouched, so no other caller is
  affected (the family run above includes `DevicePanelTest`, `EffectRackAddTest`, `EffectDeviceMenuTest`,
  `RackMenuTest` and `CommandFormTest`: 6/6, exit 0). One deliberate consequence, recorded in
  `docs/KNOWN-LIMITATIONS.md`: the form's free-text `chain` field is no longer reachable from the Inspector, so
  a parallel chain is filled from the Device panel's own per-chain **Add device...** buttons (the route
  `RackMenuTest::anEmptyParallelChainTakesItsFirstDeviceFromTheInsertForm` still proves the form's `chain` field
  directly, and that test still passes).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: not applicable — the verdict is FIXED, and the code
  that shows it is `InspectorChannelRouting.cpp:146` before the change with `CommandRun.cpp:118-135`.**
  **Verdict evidence (REAL, not already fixed, not a false positive).** Reproduced this session before the edit:
  `08-test-red.log` with product code identical to the branch base — the click built a `CommandForm`
  (`s.forms(): 1`) and loaded nothing. The code that does it is `InspectorChannelRouting.cpp:146` (setting `ask`
  true with one fixed property) plus `CommandRun.cpp:118-135` (the form is shown exactly when a schema property
  is unfixed). It is not one of the AGENTS.md "by design" behaviours: no journal, undo-coalescing, asynchronous
  ack or wire-line rule is involved — it is a widget choosing a form over a picker.
- **Undo / commands.** No command was added, changed or re-classified (no `ControlCommands*` file touched, so
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged by design and does not move the
  canary). One click is one `plugin.load`, proven to be one undo step by the test's two `control.undo` calls.
- **The GUI capture shows the driven interaction (round 2 send-back).** §6: `InspectorAddInsertCaptureTest`
  runs the real GuiApplication, selects the channel in the shell's own Inspector panel and clicks that
  panel's `Add Insert...` button; `window.screenshot {window: "active"}` (the product's command,
  `ControlCommandsShell.cpp:391-427`) renders the open `DevicePicker`
  (`LOGS2/gui/inspector-add-insert-picker.png`, sha256 `f00d97f3…`), and
  `window.screenshot {window: "main"}` renders the Inspector before the click
  (`…-before.png`, `babb589c…`) and after the load (`…-loaded.png`, `e67ee03e…`, INSERTS = `Amplifier`).
  The run exits 0 with `Totals: 3 passed, 0 failed` (`17-capture-final.log`), and it also asserts the modal
  was `lmms::gui::DevicePicker`, the session built no `CommandForm`, and the PNG's size equals the dialog's.
  The harness is registered as a test target and listed in `tests/all-sources.txt`; the amplifier module it
  answers the picker with is a build dependency of it.
- **Realtime.** Nothing added runs on the audio thread: the changed code is a `QPushButton` slot (GUI thread),
  and `DevicePicker` is a modal widget. No allocation, lock, wait, log or signal was added to any render,
  `processImpl`/`play`/period path.
- **The completion check.** `submit_check.py` was run at
  `LOGS/21-submit-check-before.log` (exit 1: no commit yet, report missing, tree dirty — the state before the
  commit) and again after the commit, `LOGS/22-submit-check.log`; the rows and this section's answers are
  listed there. Round 2: `LOGS2/19-submit-check.log` — `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py
  <worktree> gui-1129-session-c-multichannel-surround-device-c-34b5e30a245f` **EXIT=0**, `RESULT: PASS - submit`,
  every row PASS.

## Other findings
- The complexity row of `feature_check.py` reports PASS because its tool is absent on this box
  (`complexity-gate: lizard is not installed — run: pip install lizard`, `LOGS/feature-check-2/complexity.log`),
  so it measured nothing here. The two functions this change adds are straight-line (one `QPointer` null
  check, one nested `if`), and the new test file is 203 lines, under the 500-line limit (`file-length.log`:
  `PASS (check mode: no regressions)`); the CCN ceiling of 10 was not measured by a tool on this machine.

- `tests/src/gui/EffectRackAddTest.cpp:162` and the two `QSKIP`s in `RackMenuTest` skip when the host catalogues
  no effect; a lane that builds only `zene` and one test binary sees those cases disappear silently. This job
  needed its load case to be unconditional, so its target depends on the `amplifier` module instead
  (`tests/CMakeLists.txt`, guarded by `if(TARGET amplifier)`). Not changed here.
- The two "Add Insert..." buttons in the Inspector are still indistinguishable to a screen reader (same text,
  no accessible name or tooltip naming the chain). Out of this finding's scope; a separate accessibility job.
