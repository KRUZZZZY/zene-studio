FALSE-POSITIVE

# cluster gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f — Layer zone range values have no edit action

## Verdict: FALSE-POSITIVE

The finding's *description* is accurate — the Layer Zones list has one row action (Remove) and one extra
(Add Zone...), and its `low_key` / `high_key` / `low_velocity` / `high_velocity` cells are read-only — but
that is not a defect, and the behaviour the sweep expected is reachable from the same dialog. On this
branch (`34b5e30a24`):

1. **A zone is created with its ranges, through this very list.** `Add Zone...` is declared on the Layer
   Zones spec at `src/gui/InstrumentCommandMenus.cpp:110` and runs `rack.layer_zone_add`. The list's extras
   are buttons (`src/gui/CommandListDialog.cpp:146-154`) that dispatch their `CommandCall`
   (`CommandListDialog::runExtra`); `extra()` defaults `ask = true` (`include/CommandListBuild.h:57-60`), so
   a click opens that command's form, and `CommandForm::fieldOrder` carries **every** schema property, the
   required ones first and then the rest (`src/gui/CommandForm.cpp:52-63`). The live capture of
   `rack.layer_zone_add` therefore gives the user the four range fields:
   `tools/mcp-zene-control/zene_control/commands_snapshot.json:24871-24872` (entry), `:24875` (`high_key`,
   integer 0..127), and the same shape for `high_velocity` (0..200), `low_key`, `low_velocity`, with
   `required: [target, layer]`; `captured_at 2026-11-26T14:41:42Z`, read in this session. That is exactly
   the sweep's expected outcome — "set a zone key or velocity range … the range fields show the values
   set" — and the list then shows the wired values because its columns are those very fields
   (`src/gui/InstrumentCommandMenus.cpp:102-103`) and its rows come from `rack.layers`
   (`src/gui/InstrumentCommandMenus.cpp:102`), whose state is
   `layersState()` (`src/core/ControlCommandsRackLayers.cpp`, `zoneJson` per row).

2. **Changing a range is add-the-wanted-zone + remove-the-old one, which the command's own description
   spells out.** `rack.layer_add` documents that the new layer "gets a whole-keyboard zone
   (rack.layer_zone_add / layer_zone_remove narrow it)" —
   `src/core/ControlCommandsRackLayers.cpp:221-225`. Narrowing a zone is precisely that pair, in the order
   the first-match rule needs (the narrow zone is added, then the wide one is removed with the row action
   `src/gui/InstrumentCommandMenus.cpp:106-108`).

3. **No in-place zone edit exists anywhere in the product, by design, not as an omission in this one
   surface.** The zone model has no setter: `RackZones` offers `addZone`, `insertZone` (documented "for the
   inverse of a removal"), `removeZone` and `assign`
   (`include/RackZones.h:126-135`). No zone-edit command is registered: the captured command set (939
   commands) holds `rack.zone_add`, `rack.zone_remove`, `rack.zone_resolve`, `rack.layer_zone_add`,
   `rack.layer_zone_remove` and nothing matching `*zone_set*` (checked against
   `tools/mcp-zene-control/zene_control/commands_snapshot.json` in this session). The sibling zone list — a
   channel's Rack Zones — is declared with the identical shape `{Remove, Add Zone...}`
   (`src/gui/CommandLists.cpp:91-103`), so the Layer Zones list is consistent with the product's rule for
   zones, not an outlier.

4. **The intended contract for this surface is stated as "remove one, add one".**
   `include/CommandLists.h:123-125` declares `layerZones` for "MX-112: its layer rack's key/velocity zones
   (which layers a note plays on) - remove one, add one", beside `midiParts` (`include/CommandLists.h:122`),
   which *does* say "edit one in place" because `plugin.midi_part_set` exists for it
   (`src/core/ControlCommandsPluginParts.cpp:278-330`). The difference is a registered setter, not a GUI
   defect.

5. **The interaction the sweep tried is not part of any list's contract.** A list shows a command's answer;
   its rows are columns and its mutations are commands. The first row action is the primary one, so Enter or
   a double-click runs it (`include/CommandListDialog.h:46-48`, `src/gui/CommandListDialog.cpp:270-274`).
   For Layer Zones that first action is Remove — which is why a double-click does not turn a value into an
   editor; it does not do so on any list, for any field. `CommandListDialog` has no cell editing at all.

So the code is doing what the interface says it does. What the sweep expected (an editable cell) is a
different design; the capability it wanted (set a zone's key/velocity range, see it in the list) is present
in the same dialog's `Add Zone...` form. That makes this FALSE-POSITIVE, and the two residual usability
points are recorded under *Other findings* rather than patched here: they need a new control command
(`rack.layer_zone_set`, the layer sibling of `plugin.midi_part_set`), which a bug-fix lane must not add.

## What I ran (this session, worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f`)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f.r1/logs`.

| # | Command | Log | EXIT |
| - | ------- | --- | ---- |
| 1 | `cmake --build build --target CommandFormTest InstrumentSetupUiTest -j4` | `build-1.log` | 0 |
| 2 | `ctest -R "CommandFormTest\|InstrumentSetupUiTest" --output-on-failure` (from `build/tests`) | `test-1.log` | 0 — 2/2 passed |
| 3 | `cmake --build build --target InstrumentLayersCommandsTest -j4` | `build-2.log` | 0 |
| 4 | `ctest -R InstrumentLayersCommandsTest --output-on-failure` (from `build/tests`) | `test-2.log` | 0 — 1/1 passed |
| 5 | `./InstrumentLayersCommandsTest layersAddZoneRemoveUndoReload` | `test-3.log` | 0 — **case SKIPPED** ("this build exposes no loadable instrument") |
| 6 | `./InstrumentSetupUiTest` | `test-4.log` | 0 — 5 passed, 0 failed, **4 skipped** |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 — `RESULT: PASS` (8/8 gates PASS) |

What each run proves, and what it does not:

- **Run 2** is a real run of `CommandFormTest`, which includes
  `fieldsFollowTheSchemaAndLeaveFixedOut` (`tests/src/gui/CommandFormTest.cpp:190-198`): a form built from a
  command's schema exposes the schema's fields, not only its required ones. That is the link that makes
  `Add Zone...` carry `low_key`/`high_key`/`low_velocity`/`high_velocity`.
- **Run 6** passed but its four F2 instrument cases **skip in this build** —
  `layerRackMixesOpensAndRemovesALayer` reports "this build has no tripleoscillator module", as do
  `midiPartsAreAddedEditedRemovedAndUndone` and the bus/modulation cases. So the GUI case that walks the
  Layer Zones list is *not* exercised on this machine. I did not set `LMMS_PLUGIN_DIR` (forbidden: it breaks
  `PluginScanCacheTest`), so this limitation stands and is stated rather than papered over.
- **Run 5** likewise skips its layer case for the same reason ("this build exposes no loadable instrument"),
  so no run in this session stores a zone range end to end. The evidence for points 1-4 above is the product
  code and the live command capture, read here, not a test result. That is the honest limit of this report.

No product file was changed: `git diff 34b5e30a24 --stat` is empty apart from this report, so procedure steps
4 (RED), 4b (patch/revert) and the "regression test" artefact do not apply — there is no fix to prove.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Not applicable: there is no product change, so there is no regression test and no `fix.patch`/
  `git apply -R` cycle. The verdict rests on the code and the live schema, as a FALSE-POSITIVE closure
  allows (`submit_check`'s claim-only path: no `src/`, `include/` or `plugins/` file in `git diff
  34b5e30a24..HEAD`). If a reviewer wants a run instead of a reading, that requires an in-place zone edit to
  exist first — see the first item under *Other findings*.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** No test was added. The three runs
  above are the repository's own tests, unchanged; `ctest` started each binary once from `build/tests` with
  `QT_QPA_PLATFORM=offscreen` already set by the harness.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."**
  Nothing was changed. For the record, the siblings I walked to reach the verdict: the shared list dialog
  (`include/CommandListDialog.h`, `src/gui/CommandListDialog.cpp` — primary action, extras, no cell
  editing), the command form (`src/gui/CommandForm.cpp:52-63`), both zone lists
  (`src/gui/InstrumentCommandMenus.cpp:99-112`, `src/gui/CommandLists.cpp:91-103`), the zone model
  (`include/RackZones.h:126-135`), and the whole `rack` command family in the capture (no `zone_set`).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers."** No code changed, no persistence touched, no new limit. The
  `<zone>`-child format (`include/RackZones.h:106-108`) is untouched.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Given above: `src/gui/InstrumentCommandMenus.cpp:99-112` (the surface and its
  `Add Zone...`), `include/CommandLists.h:123-125` (declared contract "remove one, add one"),
  `src/core/ControlCommandsRackLayers.cpp:221-225` (narrowing a zone is add + remove),
  `include/RackZones.h:126-135` (no in-place setter), `src/gui/CommandLists.cpp:91-103` (the sibling list has
  the same shape), `include/CommandListDialog.h:46-48` + `src/gui/CommandListDialog.cpp:270-274` (rows are
  read-only; the first action is what a double-click runs).
- **ASKS about sibling commands in changed command files:** no command file changed, so there is no sibling
  set to reconcile. The `rack.*` zone verbs keep their schemas, handlers, undo steps and reversibility
  entries.

## Other findings

Not fixed here (out of this finding's scope, and two of them need a new control command, which a bug-fix
lane must not add):

1. **There is no in-place zone edit for any zone list.** A user who wants a layer to play only keys 0..59
   must Add Zone... with the range and then Remove the wide zone the layer was given: two journalled steps,
   two `control.undo` presses. An in-place edit would be `rack.layer_zone_set` — the layer sibling of
   `plugin.midi_part_set`, which already does exactly this for MIDI parts by replacing the zone at its index
   in one `RackZones::assign` edit (`src/core/ControlCommandsPluginParts.cpp:278-330`). That is a feature
   (new command → new entry in `ControlReversibilityTableClapInstrument.cpp` → a regenerated
   `commands_snapshot.json`, which this lane must not move), not a bug fix. The same gap applies to a
   channel's Rack Zones (`src/gui/CommandLists.cpp:91-103`).
2. **The primary (Enter / double-click) action of both zone lists is the destructive Remove.**
   `out.actions = {remove}` puts Remove first (`src/gui/InstrumentCommandMenus.cpp:109`,
   `src/gui/CommandLists.cpp:100`), and the first action is what Enter and a double-click run
   (`include/CommandListDialog.h:46-48`). A double-click on a zone row therefore leads to "are you sure"
   about deleting it, which is what the sweep met when it tried to edit a value. A non-destructive primary
   would need an edit command (item 1) or an ordering convention; I did not reorder actions here because for
   a single-action list that changes nothing, and inventing a second destructive/neutral action would be a
   behaviour change outside this finding.
3. **The Layer Rack panel has no close affordance of its own** (the sweep's second symptom: "no visible
   close control and ignored Escape"). `showLayerRack` makes a bare `QWidget` with `Qt::Window` and no
   dialog buttons (`src/gui/LayerRackPanel.cpp:270-277`), so closing relies on the window manager's
   decoration; Escape is not wired. That is a separate finding about that panel, not about zone ranges.
4. **This build's F2 instrument GUI tests skip** (no `tripleoscillator`/`clapinstrument` module exposed to
   the test run, and `LMMS_PLUGIN_DIR` may not be set). Coverage of the Layer Zones list, MIDI parts, output
   buses and per-voice modulation is therefore not exercised by `ctest` on this machine — worth knowing when
   reading a green `InstrumentSetupUiTest`.

## Completion check

```
cd <worktree> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f
```

`submit-1.log`, EXIT=0: `RESULT: PASS - submit` — commits on the branch PASS, working tree clean PASS,
report PASS, "tests added or changed" PASS (claim-only closure), gates PASS. Every ASK item it printed is
answered in the Self-check section above. The same check was run again on the final commit of this
branch (`7d0065e426` after this line's commit) as `submit-2.log`, EXIT=0, `RESULT: PASS - submit`.
