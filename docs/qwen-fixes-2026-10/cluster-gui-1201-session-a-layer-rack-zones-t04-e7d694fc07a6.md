FIXED

# Cluster gui-1201-session-a-layer-rack-zones-t04-e7d694fc07a6 - a layer zone's and a send's help spoke the control API

Luna's GUI sweep (050/m0-train-58, heuristic T04, severity ugly, chunk-04): a track's **Layer Zones** list
editor opened its `Edit...` form and a mixer channel's **Sends** section opened **Add Send...**, and both forms
read like a command interface - `Command ID: rack.layer_zone_set` and `Command ID: mixer.send_to` at the foot,
and in the instructions the dotted ids `rack.layer_zone_remove` / `rack.layer_zone_add` (`feedback.enable`,
`pdc.report` for the send) plus wire flags.

## Verdict: REAL

Both causes are still visible in the code at the base this branch forks from (`e7d694fc0`), and both are
reproduced in this session's RED run, whose failure text names every term the sweep saw:

- **The instructions were the registry's own text.** `src/gui/CommandForm.cpp:100-104` fills the
  `commandFormAbout` label from `commandDescriptionInWords(id)`, which returns the registered description
  unless the id has an entry in `descriptionWordings()` (`src/gui/CommandMetadata.cpp:145-175`). Neither
  `rack.layer_zone_set` nor `mixer.send_to` had one, so they were shown verbatim:
  - `src/core/ControlCommandsRackLayers.cpp:459-464`: "... the layer it plays on is unchanged (moving a zone
    onto another layer is rack.layer_zone_remove then rack.layer_zone_add). Saved with the track. Reversible
    through the ProjectJournal.", plus `(zone-<n>)` earlier in the same string;
  - `src/core/ControlCommandsMixerRoutes.cpp:467-478`: "... refused unless the cycle-permitted submode
    (feedback.enable) is on ... `route` is pdc.report's element for it. Reversible: one undo step."
- **The producer left the id footer on.** The layer zones' `Edit...` row action
  (`src/gui/InstrumentCommandMenus.cpp:109`) went through `CommandListDialog::runAction`
  (`src/gui/CommandListDialog.cpp:267`), which built `CommandCall{id, fixed, selectionContext, label, ask,
  showResult}` - six of the seven fields - so `showCommandId` stayed at its default `true`
  (`include/CommandForm.h:60-66`) and `src/gui/CommandForm.cpp:206-212` printed the caption. The Inspector's
  **Add Send...** did the same with the same six-field aggregate
  (`src/gui/shell/InspectorChannelRouting.cpp:225-226`).

RED evidence, this session's first run of the two new cases with no product change (`test-1-red.log`,
EXIT=8):

```
FAIL!  : InstrumentSetupUiTest::theZoneEditFormReadsInWordsWithoutTheIdFooter() '!about.contains(QStringLiteral("rack.layer_zone"))' returned FALSE.
   (Change a key/velocity zone (zone-<n>) of an instrument track's layer rack in place: ... (moving a zone onto
   another layer is rack.layer_zone_remove then rack.layer_zone_add). Saved with the track. Reversible through
   the ProjectJournal.)
FAIL!  : InspectorChannelRoutingTest::theAddSendFormReadsInWordsWithoutTheWireTerms() '!about.contains(QStringLiteral("feedback."))' returned FALSE.
   (Create or adjust an auxiliary send ... (feedback.enable) is on; ... route is pdc.report's element for it.
   Reversible: one undo step.)
```

## Fix (committed in 5de89ffc1a)

1. `src/gui/CommandMetadata.cpp:172-190` - two `descriptionWordings()` entries, the mechanism gui-1129 added
   for the launcher's forms and gui-1201 used for the Selected Track load. Both say the edit/send in words
   ("Change a zone of this track's layer rack in place: the key range and the velocity range that decide which
   layer plays a note. ... The layer a zone plays on is not changed here: moving a zone to another layer means
   dropping it and adding it again. Saved with the track, and Undo reverses the edit in one step." /
   "Send this channel's signal to another channel at the level you give it: an auxiliary send ... A send into a
   bus is taken before the fader ... unless Allow feedback sends is on ... Undo reverses this in one step.").
   The registry text is untouched, so `control.commands_list`, MCP and `commands_snapshot.json` keep the wire
   terms.
2. `include/CommandListDialog.h:59-63` - `RowAction` gains `showCommandId` (default `true`), the flag
   `CommandCall` already has; `src/gui/CommandListDialog.cpp:267` passes it in the aggregate, so a list author
   can turn the foot off exactly as a `ListExtra`'s own `CommandCall` already could.
3. `src/gui/InstrumentCommandMenus.cpp:110-112` - the layer zones' `Edit...` sets `edit.showCommandId =
   false`: the list already names the zone, so its form is not the command surface.
4. `src/gui/shell/InspectorChannelRouting.cpp:225-230` - **Add Send...** builds its `CommandCall` and sets
   `showCommandId = false`, as the launcher's Grid Size..., the Navigate entry and the chain's Add Insert...
   do.

No control command, schema, result shape, reversibility row, undo step, save/load path or audio-path code
changed; `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` still passes.

## Callers and siblings checked

| Path into the same form | Where | Effect of this fix |
|---|---|---|
| The layer zones list, Enter / double-click / the row menu | `src/gui/InstrumentCommandMenus.cpp:109` -> `CommandListDialog::runAction` | the reported surface: wording in words, no id foot |
| The same command from the command palette | `src/gui/CommandPalette.cpp:164` | reads the new wording (the prose fix is shared); the palette keeps printing the id on purpose - it **is** the command surface |
| The same command from the socket, MCP, `control.commands_list` | `src/core/ControlCommandsRackLayers.cpp`, `ControlCommandsMixerRoutes.cpp` | untouched: `commandDescription` returns the registry text |
| The Inspector sends' **Add Send...** | `src/gui/shell/InspectorChannelRouting.cpp:225` | the reported surface: wording in words, no id foot |
| The channel menu's **Send To...** / **Pre-Fader Send To...** | `src/gui/shell/ShellCommandMenus.cpp:417-418` | new wording (shared); keeps the documented default id foot |
| The routing matrix's **Send** | `src/gui/MixerRoutingMatrix.cpp:195` | new wording (shared); keeps the documented default id foot |
| Every other `CommandListDialog` row action (MIDI parts, output buses, revisions, contents...) | `src/gui/CommandListDialog.cpp:267` | `RowAction::showCommandId` defaults to `true`, so each form is byte-for-byte what it was |
| Every other `CommandCall` producer | `include/CommandForm.h:60-66` | untouched |

The unmatched surfaces are named under **Other findings**: they were not the ones the sweep reported, and
flipping the shared builders (`ShellCommandMenus::add`, `CommandLists::extra`) would change dozens of forms
outside this bug.

## Regression tests and the ctest entries the negative control can see

- `tests/src/gui/InstrumentSetupUiTest.cpp:585-617`, `theZoneEditFormReadsInWordsWithoutTheIdFooter` - the
  test file that already drives this surface (`layerZoneRangesAreEditedFromTheRow`). It builds the real
  `LayerRackPanel` for a track, clicks its **Zones...** button through `zonesDialog` (`QTest::mouseClick`),
  presses Enter on the zone's row (`CommandListDialog::activateRow(0)` -> Busy: the form is open), and reads
  the form it opened: no `rack.layer_zone` id, no `zone-<n>`, no `ProjectJournal`, no backtick, no snake_case
  word, a `key` and an `Undo` still said, and `commandFormId` absent. The registry's own text is asserted to
  still contain `rack.layer_zone_remove`.
- `tests/src/gui/InspectorChannelRoutingTest.cpp:222-266`, `theAddSendFormReadsInWordsWithoutTheWireTerms` -
  the test file that already builds this section (`inspectorrouting::routingSection`, its **Add Insert...**
  cases). It clicks the section's real **Add Send...** `QPushButton`, reads the form one click opens (titled
  `Add a send`, visible), and asserts: no `mixer.`, `feedback.` or `pdc.` id, no backtick, no `reversible`, no
  snake_case word, a `send`, a `bus` and an `Undo` still said, and `commandFormId` absent. The registry's own
  text is asserted to still contain `feedback.enable` and `pdc.report`.
- `tests/CMakeLists.txt` (end of file) registers `LayerZoneEditFormTest` and `AddSendFormTest`, one ctest each,
  running exactly that case. They register last, where ctest prints `  Test #1123:` with one space, so
  `qwen/negctl.py` can read the names it has to judge; nothing is duplicated (same binaries, same cases).

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the zone's Edit form | `LayerZoneEditFormTest` (above): title/fields unchanged, instructions in words, no id foot |
| Normal path - the sends' Add Send form | `AddSendFormTest` (above): title `Add a send`, instructions in words, no id foot |
| Normal path - every other form keeps its id and its registry text | `CommandFormTest::theSceneFormSaysItsFollowActionsInWords`, `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText`, `theSecondToolFormNamesItselfWithoutTheRawCommandId`, `MasteringReleaseGuiTest::addingASongThroughThePageReachesTheAgentSurface`, `SessionGridViewTest`'s Grid Size case, `CommandPaletteTest`, `DevicePanelTest` - all in the family run below |
| Failure path | untouched: a refused edit keeps the form open with its reason (`CommandForm::accept`), `layerZoneEditRefusesARangeItCannotTake` still passes; the new tests never run their form |
| Exhaustion | not applicable: static text and one bool, no count, bound or resource |
| Reconfiguration | not applicable: the wording is registration-time data and `showCommandId` is a property of the call; no config, project or saved data is read |
| Audio-thread constraints | none: no render, process or play code touched; the changed code runs when a form is shown, on the GUI thread |
| Supported-platform build | Qt 5/6 neutral: `QT_TRANSLATE_NOOP`, `tr`, two `QHash` entries, one struct member with a default and an aggregate; no Qt-6-only API, no platform branch, no `windows.h` name |

## Commands and exit codes (all run this session)

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-a-layer-rack-zones-t04-e7d694fc07a6.r1/logs`.
`<wt>` = the worktree. No command below was piped, and each wrote its own `EXIT=` line into its log.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build <wt>/build --target InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` | 0 | `build-1-red.log` |
| 2 | `cd <wt>/build/tests && ctest -R '^(LayerZoneEditFormTest\|AddSendFormTest)$' --output-on-failure` (RED, no product change) | **8** | `test-1-red.log` |
| 3 | `cmake --build <wt>/build --target zene InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` | 0 | `build-2-green.log` |
| 4 | `cd <wt>/build/tests && ctest -R '^(LayerZoneEditFormTest\|AddSendFormTest)$' --output-on-failure` (GREEN) | 0 | `test-2-green.log` |
| 5 | `cmake --build <wt>/build --target DevicePanelTest MasteringReleaseGuiTest MasteringChoicesGuiTest CommandPaletteTest CommandFormTest RevisionsWorkflowTest SessionGridViewTest -- -j4` | 0 | `build-3-family.log` |
| 6 | `cd <wt>/build/tests && ctest -R '^(InstrumentSetupUiTest\|InspectorChannelRoutingTest\|CommandFormTest\|CommandPaletteTest\|MasteringChoicesGuiTest\|MasteringReleaseGuiTest\|DevicePanelTest\|SessionGridViewTest\|ControlCommandsSnapshot\|RevisionsWorkflowTest)$' --output-on-failure` (family) | 0 (10/10) | `test-4-family.log` |
| 7 | `git diff -- src/gui/CommandMetadata.cpp include/CommandListDialog.h src/gui/CommandListDialog.cpp src/gui/InstrumentCommandMenus.cpp src/gui/shell/InspectorChannelRouting.cpp > <logs>/fix.patch` | 0 (92 lines) | `fix.patch` |
| 8 | `git apply -R <logs>/fix.patch` | 0 | - |
| 9 | `cmake --build <wt>/build --target zene InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` (reverted build) | 0 | `build-4-reverted.log` |
| 10 | `cd <wt>/build/tests && ctest -R '^(LayerZoneEditFormTest\|AddSendFormTest)$' --output-on-failure` (RED again) | **8** | `test-5-red-after-revert.log` |
| 11 | `git apply <logs>/fix.patch` | 0 | - |
| 12 | `cmake --build <wt>/build --target zene InstrumentSetupUiTest InspectorChannelRoutingTest -- -j4` (restored) | 0 | `build-5-restored.log` |
| 13 | `cd <wt>/build/tests && ctest -R '^(LayerZoneEditFormTest\|AddSendFormTest)$' --output-on-failure` (GREEN again) | 0 | `test-6-green-restored.log` |
| 14 | `cmake --build <wt>/build --target InspectorChannelRoutingTest -- -j4` (after the env-gated shot) | 0 | `build-6-shot.log` |
| 15 | `cd <wt>/build/tests && ZENE_UI_SHOT_DIR=<logs>/shots ./InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter` | 0 | `test-7-zone-shot.log` |
| 16 | `cd <wt>/build/tests && ZENE_ADD_SEND_FORM_SHOT=<logs>/shots/add-send-form.png ./InspectorChannelRoutingTest theAddSendFormReadsInWordsWithoutTheWireTerms` | 0 | `test-8-send-shot.log` |
| 17 | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 gui-drive.py <wt>/build/zene <logs>/shots <wt>/tests` (real `zene` over the control socket) | 0 (6/6 checks) | `gui-2.log` |
| 18 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (8 PASS) | `gates-2.log` |
| 19 | `cd <logs> && python3 negctl-run.py` (`qwen/negctl.prove` on this commit, with this report's text) | 0 (`ok: true`) | `negctl-2.log` |
| 20 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1201-session-a-layer-rack-zones-t04-e7d694fc07a6` | 0 (`RESULT: PASS - submit`) | `submit-1.log`, `submit-2.log` |

Step 19, the mechanical negative control, judged the two registered ctests itself on `64268d1f89`:
`"AddSendFormTest, LayerZoneEditFormTest: they fail without it (rc 8) and pass with it"`, with
`reverted_build_rc 0, reverted_rc 8, restored_build_rc 0, restored_rc 0, tree_clean true`, `NEGCTL_EXIT=0`.

Step 2 and step 10 are the same ctest command on the same binaries with and without the product diff, so the
only variable is the fix; steps 9 and 12 are their builds (EXIT=0 each), so the red is a test failure and not a
build failure. Step 6's family includes both changed binaries in full, the three other GUI tests that assert a
form's footer, the palette and the commands snapshot.

## GUI evidence for the changed entry points

Both surfaces are forms that only a person's control opens (a list row action and a section button); no socket
command clicks either, and adding one for a bug fix is forbidden. So the pictures of the forms come from the
tests that drive the real widgets, and the socket's own `window.screenshot` shows the app they live in:

- `shots/gui-1201-layer-zone-edit-form.png` sha256 `f9016632c39f949cdc48ff0412babaddf155d9a9c32088169f987736e415385e`
  - the form Enter on the zone row leaves on screen (step 15, EXIT=0): the instructions in words, no
  `Command ID:` line.
- `shots/add-send-form.png` sha256 `af5c264180c54fe014eb7cb27e1cd9bf2dbb426e110a8e1d2ee0a4c7a5e7338e` - the form one
  click on the real **Add Send...** leaves on screen (step 16, EXIT=0): titled `Add a send`, instructions in
  words, no `Command ID:` line.
- `shots/zene-layer-zone-send-shell.png` sha256 `12dead3625c17b9b98338045902b7f9834fe06ec4446743f3d078d322668ebcc`
  - the control socket's `window.screenshot` of the real `zene` (step 17, 1600x1000): a track named `Zones`
  carrying `zone-0`, a mixer channel for a send, in the shell both controls live in.

## Self-check (answers to submit_check's ASK items)

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Step 8-10:
  `git apply -R <logs>/fix.patch` (EXIT=0), rebuild (EXIT=0), `ctest -R '^(LayerZoneEditFormTest|AddSendFormTest)$'`
  **EXIT=8** - both cases fail, naming `rack.layer_zone_remove then rack.layer_zone_add` and
  `(feedback.enable)` / `pdc.report`. Steps 11-13: `git apply` (EXIT=0), rebuild (EXIT=0), same ctest **EXIT=0**
  (`100% tests passed out of 2`). Step 2 is the same RED before the fix existed. The mechanical control
  (step 19) reproduced it by itself on this commit: `reverted_rc 8`, `restored_rc 0`, `ok: true`.
- **The test is deterministic.** No clock, sleep, timer, thread or event-loop wait: `QTest::mouseClick` on the
  panel's `Zones...` button runs its slot synchronously, `activateRow`/`QPushButton::click` reach `runCommand`,
  which constructs and `show()`s the `CommandForm` inside the call (`src/gui/CommandRun.cpp:133-141`), and the
  form is read straight after. The only inputs are literals; the two pictures are behind env vars
  (`ZENE_UI_SHOT_DIR`, `ZENE_ADD_SEND_FORM_SHOT`) and are not assertions.
- **The fix is at the cause and complete.** The cause is the missing `descriptionWordings()` entry (Luna's own
  root cause) and the producer leaving `showCommandId` at `true`. Every path into either form is in the table
  above: the shared wording reaches the palette and the three other `mixer.send_to` producers, and every other
  list form keeps its id because `RowAction::showCommandId` defaults to `true`. The two unreported producers are
  named under **Other findings** with the reason they are not touched here.
- **No collateral damage.** The product diff is two displayed strings and one bool per entry on the GUI thread:
  no project file, config key, save/load path, schema, result or reversibility row changed, so every project and
  every saved setting is read and written as it was. Nothing added is a limit or a check, so no other caller can
  be rejected by it. `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` passes
  (`test-4-family.log`). The forms that must keep their id still show it in the same run.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED runs above are
  the reproduction on this branch.
- **Realtime, undo, commands.** Nothing new on the audio thread (no render, process or play code touched; the
  changed code runs when a form is shown). No undo step is added or changed; the wording and the flag are
  display-only. No control command was added, removed or renamed, so `ControlCommandsSnapshot` is unaffected.
- **Registration.** All five product files are fork-new and already in `tests/fork-sources.txt` (lines 1121,
  2380, 2383, 2418, 2567); nothing was added to a manifest. `tests/CMakeLists.txt` is the file the sibling
  gui-1201 fix also extended for the same negative-control reason. `feature_check.py` passes all 8 gates
  (`gates-2.log`, GATE_EXIT=0).

## Other findings

- The same layer-zones list's **Add Zone...** (a `ListExtra`, `rack.layer_zone_add`) and its **Remove** row
  action (`rack.layer_zone_remove`) still print their command id at the foot, and their registry text still says
  `layer-<n>`, `zone-<n>` and `ProjectJournal`. They are the same class of defect but not the rows the sweep
  reported (its repro names the zone edit and Add Send), and fixing them would mean flipping the shared
  `CommandLists::extra` builder for every list in the app.
- The channel menu's **Send To...** / **Pre-Fader Send To...** and the routing matrix's **Send** open the same
  `mixer.send_to` form; they now say it in words, and they keep the id foot their shared builder gives every
  entry of those menus.
