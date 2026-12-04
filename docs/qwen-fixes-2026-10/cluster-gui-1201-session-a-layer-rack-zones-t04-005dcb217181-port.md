FIXED

# Cluster gui-1201-session-a-layer-rack-zones-t04-005dcb217181-port - the layer rack status line spoke the control API

Luna's GUI sweep (050/m0-train-57, heuristic T04, severity ugly, chunk-04) on one instrument track's **Layer Rack**:
after **Add Layer...** the rack's status label at the upper left read `rack.layer_add: done`, and the layer zone's
**Edit...** form showed `Command ID: rack.layer_zone_set` with dotted command ids in its instructions.

This port carries two causes. The **zone editor** half was already fixed on this branch before it forked; the
**rack status** half is live in the code this branch forks from and is fixed here.

## Verdict: REAL (the rack status) and ALREADY-FIXED on this branch (the zone editor)

### The zone editor: already fixed, with the code and a passing case as proof

- `git merge-base --is-ancestor 5de89ffc1a HEAD` -> **EXIT=0**: the commit
  `fix(gui-1201-session-a-layer-rack-zones-t04): a layer zone's and a send's help read in words, without the raw
  command id` is an ancestor of this branch.
- It turns the footer off for that form: `src/gui/InstrumentCommandMenus.cpp:109-112` builds the zone row's
  `Edit...` action and sets `edit.showCommandId = false`, so `src/gui/CommandForm.cpp:206` no longer prints
  `Command ID: rack.layer_zone_set`.
- It gives the form a musician's instructions: `src/gui/CommandMetadata.cpp:172-180` is the `descriptionWordings()`
  entry for `rack.layer_zone_set` (no `rack.layer_zone_remove` / `rack.layer_zone_add`, no `zone-<n>`, no
  `ProjectJournal`). The registry text itself is untouched, so `control.commands_list`, MCP and
  `commands_snapshot.json` keep the wire words.
- Its regression case is in this tree and passes here: `tests/src/gui/InstrumentSetupUiTest.cpp`
  `theZoneEditFormReadsInWordsWithoutTheIdFooter`,
  `./InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter` -> **EXIT=0**,
  `Totals: 3 passed, 0 failed, 0 skipped` (`test-4-zone-already-fixed.log`).

### The rack status: real, at the cause

At the base this branch forks from, `src/gui/LayerRackPanel.cpp:117-123` built its success line from the command
it had just invoked:

```cpp
ControlResult LayerRackPanel::run(const QString& command, const QJsonObject& args)
{
	const ControlResult result = ControlRegistry::instance()->invoke(command, args);
	m_status->setText(result.ok ? tr("%1: done").arg(command) : result.errorMessage);
	...
```

Every rack control went through it: the Mute, Solo and Level controls (`setMix`, `:126-130`), **Add Layer...**
(`addLayer`, `:133-136`) and **Remove** (`:225-227`). A command key has a dot; T04 forbids exactly that shape
("raw ids or keys instead of names"). The sweep's control is the panel's own **Add Layer...** button
(`src/gui/LayerRackPanel.cpp:83-87`, picker then `rack.layer_add`), reached from Instrument Setup > Layers >
Layer Rack... (`src/gui/InstrumentCommandMenus.cpp:182`).

Reproduced this session on the unmodified product code (`test-1-red.log`, **EXIT=1**):

```
FAIL!  : InstrumentSetupUiTest::theRackStatusNamesTheActionNotTheCommand() 'text == QObject::tr("%1: done").arg(action)' returned FALSE. (rack.layer_set: done)
FAIL!  : ... (rack.layer_set: done)
FAIL!  : ... (rack.layer_set: done)
FAIL!  : ... (rack.layer_add: done)      <- the sweep's exact text
FAIL!  : ... (rack.layer_set: done)      <- the level box
FAIL!  : ... (rack.layer_remove: done)
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 2734ms
```

## Fix (the cause, in one function plus its call sites)

1. `include/LayerRackPanel.h:92-94` - `run()` and `setMix()` take the control's own words:
   `run(const QString& label, const QString& command, const QJsonObject& args)`.
2. `src/gui/LayerRackPanel.cpp:117-123` - the success line is `tr("%1: done").arg(label)`; the failure line stays
   `result.errorMessage` verbatim, as before. This is the arrangement `DrumRackPanel::run`
   (`src/gui/DrumRackPanel.cpp:111-117`) and `TakeLanesPanel::run` (`src/gui/TakeLanesPanel.cpp:238-243`) already
   use.
3. Every call site gives the words a person reads on the control they used:
   - `:135` `Add layer` - **Add Layer...**
   - `:205` `Mute layer` - the row's **Mute**
   - `:206` `Solo layer` - the row's **Solo**
   - `:218` `Set the level` - the row's Level box
   - `:226` `Remove layer` - the row's **Remove**

Nothing else moves: the same commands, arguments, replies, rows, `controlCommand` properties, disabled state,
timer, undo steps and save data. No control command was added, removed or renamed, so `ControlCommandsSnapshot` is
untouched and `commands_snapshot.json` is byte-identical. No audio-path code changed. No new allocation, lock or
signal on the audio thread (the changed code runs in a GUI click slot).

## Callers and siblings checked

| Path into the same status line | Where | Effect of this fix |
|---|---|---|
| Add Layer... (the sweep's control) | `src/gui/LayerRackPanel.cpp:83-87` -> `addLayer()` `:135` | `Add layer: done` |
| Mute / Solo on any row | `:205-206` -> `setMix()` `:126-130` | `Mute layer: done` / `Solo layer: done` |
| The Level box on layer 1+ | `:217-219` -> `setMix()` | `Set the level: done` |
| Remove on layer 1+ | `:225-227` | `Remove layer: done` |
| Open | `:220-222` -> `openLayer()` | untouched: no command key was ever shown (it only sets a message when the layer has no instrument) |
| A refused rack action | `run()`'s failure branch `:120` | untouched: the engine's own words, never `done` (asserted in the new case with `dev-999999`) |
| `refresh()`'s read of `rack.layers` | `:164-171` | untouched: it only writes the label on a failure |
| `DrumRackPanel`, `TakeLanesPanel` (the same status-line pattern) | `src/gui/DrumRackPanel.cpp:111-117`, `src/gui/TakeLanesPanel.cpp:238-243` | already take a label; not touched |
| `LivecodePanel` (`"%1: done"` with a command) | `src/gui/LivecodePanel.cpp:234` | not this finding, not the layer rack; left alone (see Other findings) |

## Test matrix (written before the edit)

| Path | Case |
|---|---|
| Normal path - the reported control and every sibling | `theRackStatusNamesTheActionNotTheCommand`: clicks the panel's real **Add Layer...** (the modal picker answered through its own test seam `DevicePicker::setChooser`), the row's real Mute / Solo, the real Level box's `editingFinished`, the real **Remove**; after each, the status must be exactly `"<the control's words>: done"` and must not contain a dot (a command key always has one), and the model must show the edit landed (`mix(0).muted`, `mix(0).solo`, row count 1 -> 2 -> 1, `mix(1).level == 0.4f`) |
| Failure path | the same case: `panel.addLayer("dev-999999")` is refused, the panel keeps the engine's own words, does not end in `": done"` and does not claim success |
| Exhaustion | not exercised: a full rack's refusal text is the engine's (`rack.layer_add`, "the layer rack is full") and this fix does not touch the failure branch; the failure case above pins that a refusal is never rendered as `done` |
| Reconfiguration | not applicable: the change is a display string built in a click slot; no config, project or saved data is read or written |
| Audio-thread constraints | not applicable: no render, process, play-handle or mixer code touched; the changed code runs on the GUI thread |
| Supported-platform build | `tr("%1: done").arg(QString)` and a `QString` parameter; no Qt-6-only API, no platform branch, no new type |

## Commands and exit codes (all run this session)

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-a-layer-rack-zones-t04-005dcb217181-port.r2/logs`, `<wt>` = the worktree, `<build>` = `<wt>/build`. No command was piped; each wrote its own `EXIT=` line.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build <build> --target InstrumentSetupUiTest -- -j4` | 0 | `build-1-red.log`, `build-2-red.log` |
| 2 | `cd <build>/tests && ./InstrumentSetupUiTest theRackStatusNamesTheActionNotTheCommand` (RED, no product change) | **1** | `test-1-red.log` |
| 3 | `cmake --build <build> --target tripleoscillator -- -j4` (this lane's tree had only `zene` built, so `LMMS_TEST_PLUGIN_DIR` held no module - see Other findings; the first try with target `TripleOscillator` has no rule: exit 2) | 0 | `build-4-plugins.log`, `build-3-plugins.log` |
| 4 | `cmake --build <build> --target zene InstrumentSetupUiTest -- -j4` (GREEN build) | 0 | `build-5-green.log` |
| 5 | `cd <build>/tests && ./InstrumentSetupUiTest theRackStatusNamesTheActionNotTheCommand` (GREEN) | **0** | `test-2-green.log` |
| 6 | `cd <build>/tests && ctest -R '^InstrumentSetupUiTest$' --output-on-failure` (family) | 0 | `test-3-family.log` |
| 7 | `cd <build>/tests && ./InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter` (already-fixed evidence) | 0 | `test-4-zone-already-fixed.log` |
| 8 | `ZENE_LAYERRACK_SHOT=<logs>/shots/gui-1201-layer-rack-status.png ./InstrumentSetupUiTest theRackStatusNamesTheActionNotTheCommand` (GUI evidence) | 0 | `test-5-shot.log` |
| 9 | `git diff -- src/gui/LayerRackPanel.cpp include/LayerRackPanel.h > <logs>/fix.patch` | 0 | `fix.patch` (80 lines) |
| 10 | `git apply -R <logs>/fix.patch` | 0 | - |
| 11 | `cmake --build <build> --target zene InstrumentSetupUiTest -- -j4` (reverted build) | 0 | `build-6-reverted.log` |
| 12 | `cd <build>/tests && ./InstrumentSetupUiTest theRackStatusNamesTheActionNotTheCommand` (RED again) | **1** | `test-6-red-after-revert.log` |
| 13 | `git apply <logs>/fix.patch` | 0 | - |
| 14 | `cmake --build <build> --target zene InstrumentSetupUiTest -- -j4` (restored build) | 0 | `build-7-restored.log` |
| 15 | `cd <build>/tests && ./InstrumentSetupUiTest theRackStatusNamesTheActionNotTheCommand` (GREEN again) | **0** | `test-7-green-restored.log` |
| 16 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 | `gates-1.log` |
| 17 | `git merge-base --is-ancestor 5de89ffc1a HEAD` | 0 | - |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1201-session-a-layer-rack-zones-t04-005dcb217181-port` | 0 | `submit-1.log` (`RESULT: PASS - submit`) |

Step 2 and step 12 are the same binary in the same test, with and without the product diff; steps 11 and 14 are
their builds (EXIT=0 each), so the red is a test failure, not a build failure. Step 16 prints 8/8 PASS,
`RESULT: PASS`.

## GUI evidence for the changed entry point

The status line belongs to a panel only a person's menu opens (Instrument Setup > Layers > Layer Rack...); no
control command opens that panel, so the picture comes from the test that drives the real widget through its own
**Add Layer...** button, and the capture goes through the product's own `window.screenshot`
(`window: "active"`, served by `src/gui/ControlCommandsShell.cpp:393`) with the panel's own `grab()` as the
fallback the offscreen platform needs (it keeps no active-window bookkeeping; step 8 logged
`captured the layer rack with its own grab() (no active window on this platform)`).

- `shots/gui-1201-layer-rack-status.png`, sha256
  `3b53722d4aa205215fbf16cd630e89f67e8e1a4809a47943e446ccac4ca04b0f`, 459x131 - the rack right after the real
  **Add Layer...** click: `layer-0 (the track's own)` and `layer-1: TripleOscillator`, its Mute, Solo, Level,
  Open and Remove, and the status line reading **`Add layer: done`** (it read `rack.layer_add: done` before this
  fix). I opened the image and read that label before naming it here.

## Self-check (answers to submit_check's ASK items)

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Steps 9-12:
  `git apply -R` **EXIT=0**, rebuild **EXIT=0**, the case **EXIT=1** - it names `rack.layer_set: done`,
  `rack.layer_add: done`, `rack.layer_remove: done` (`test-6-red-after-revert.log`). Steps 13-15: `git apply`
  **EXIT=0**, rebuild **EXIT=0**, the case **EXIT=0**, `3 passed, 0 failed, 0 skipped`
  (`test-7-green-restored.log`). Step 2 is the same RED before the fix existed.
- **The test is deterministic.** No clock, sleep, thread or event-loop wait: `QTest::mouseClick` on the panel's
  own `QToolButton`s runs their slot synchronously; the Add Layer... modal is answered through the picker's
  documented test seam (`DevicePicker::setChooser`, `src/gui/shell/DevicePicker.cpp:272-282`) instead of a
  dialog; the Level box's `editingFinished()` is emitted directly; the status label is read straight after the
  call. The panel's 500 ms refresh timer never fires inside the case (no event-loop wait; the only
  `processEvents()` is inside the env-gated capture, and `refresh()` does not write the status on success).
  Inputs are literals plus the build's first loadable instrument (`revtest::firstLoadableInstrument()`).
- **The fix is at the cause and complete.** The cause is `run()` building `done` from the command id; the header
  and definition changed together and the caller table above lists every path into it, including the failure
  branch and `refresh()`, which are deliberately unchanged. The four sibling controls (Mute, Solo, Level, Remove)
  and Add Layer... all pass their own words now, so no rack action can print a key.
- **No collateral damage.** No project, config, save or load code touched; no command, argument, reply, schema,
  reversibility row, undo step or `controlCommand` property changed; `commands_snapshot.json` untouched. The
  failure line is byte-for-byte what it was. Nothing added is a limit or a check. `ctest -R
  '^InstrumentSetupUiTest$'` (the whole binary, the zone editor case included) passes: `100% tests passed out of
  1` (`test-3-family.log`).
- **ALREADY-FIXED evidence** for the zone-editor half: `src/gui/InstrumentCommandMenus.cpp:109-112` and
  `src/gui/CommandMetadata.cpp:172-180`, both introduced by `5de89ffc1a`, an ancestor of this branch
  (step 17, EXIT=0), with `theZoneEditFormReadsInWordsWithoutTheIdFooter` passing (step 7, EXIT=0).
- **Realtime, undo, commands.** Nothing runs on the audio thread - no render, process, play-handle or mixer code
  is in the diff, and the changed lines execute in a GUI click slot. Undo is unchanged (the same `rack.*`
  commands record the same single steps; only the label shown afterwards changed). No control command was added,
  removed or renamed, so the `ControlCommandsSnapshot` canary does not move.
- **Registration.** Both product files are fork-new and already listed in `tests/fork-sources.txt`
  (`include/LayerRackPanel.h` line 1250, `src/gui/LayerRackPanel.cpp` line 2425); the test file is a pre-existing
  fork test listed in `tests/all-sources.txt:3551`, and the registration gate passes (step 16). No list file
  needed an entry, and none was changed.

## Other findings

- **The zones list's `Add Zone...` form is the same family, unreported by the sweep, and left alone.** Its
  `ListExtra` carries a `CommandCall` (`include/CommandListBuild.h:57-60`) with `showCommandId` at its default
  `true` and no wording for `rack.layer_zone_add`, whose registry text names `dev-<n>`, `plugin.param_get /
  param_set`, `layer-<n>` and `ProjectJournal` (`src/core/ControlCommandsRackLayers.cpp:221-225`). Luna observed
  the Edit... form, not this one; the source cluster (e7d694fc07a6) left it too. Fixing it needs a
  `showCommandId` on `ListExtra` plus a wording entry - a separate, unreported surface.
- **`LivecodePanel` still builds its success line from the command key** (`src/gui/LivecodePanel.cpp:234`:
  `tr("%1: done").arg(QString::fromLatin1(command))`). Same T04 shape, different panel, not the layer rack; out
  of this cluster's scope.
- **This lane's build tree had only `zene` built, so no plugin module existed** under `build/plugins` and
  `plugin.list` listed no instrument. Every existing case that needs one QSKIPs for that reason (for example
  `layerRackMixesOpensAndRemovesALayer`: "this build has no tripleoscillator module"). Step 3 builds the
  `tripleoscillator` target, after which the new case runs (the accepted drum-rack case asserts its effect module
  exists the same way rather than skipping).
