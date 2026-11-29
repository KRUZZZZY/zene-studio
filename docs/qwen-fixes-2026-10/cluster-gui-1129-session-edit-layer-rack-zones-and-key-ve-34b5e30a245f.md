FIXED

# gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f - a layer zone's key and velocity ranges are edited from its row

## The finding, and why it is REAL

Luna's sweep opened an instrument track's Layer Rack, added a layer, opened Zones, and double-clicked the
existing zone's low-key value: the row was selected and the value did not change. The Zones list offered only
`Remove` for an existing row and `Add Zone...` for a new one, and the range fields it displayed were read-only
text - there was no edit action and no command that writes a zone's ranges back.

Evidence at the base of this branch (`34b5e30a24`), before this change:

- `src/gui/InstrumentCommandMenus.cpp:99-106` - `CommandLists::layerZones` built its row actions from
  `Remove` (`rack.layer_zone_remove`) plus the list-wide `Add Zone...` (`rack.layer_zone_add`); no third action
  existed, so `CommandListDialog::activateRow` (the Enter / double-click path, `src/gui/CommandListDialog.cpp:270`
  at the time) activated `Remove`.
- `src/core/ControlCommandsRackLayers.cpp` (base, 461 code lines) registered `rack.layer_zone_add` and
  `rack.layer_zone_remove` only; no handler accepted a zone id plus a range.
- So the reported workflow - "the layer rack lists the layer with its zone; the range fields show the values
  set" - had no way to set them. That is the defect.

## The fix

1. `src/core/ControlCommandsRackLayers.cpp:420` (`setLayerZone`), registered at
   `src/core/ControlCommandsRackLayers.cpp:450` (`registerLayerZoneSet`, called from
   `src/core/ControlCommandsRackLayers.cpp:578`): a new `rack.layer_zone_set` command, modelled on
   `plugin.midi_part_set` in `src/core/ControlCommandsPluginParts.cpp`. Arguments: `target`, `zone`, and the
   optional `low_key`, `high_key`, `low_velocity`, `high_velocity` (schema-bounded to the zone's own limits).
   - A field left out keeps the zone's value (`editedZone`, `editedZone` keeps the previous `RackZone`).
   - The zone is written back at the same index (`replaceZone`, one `RackZones::assign` of the whole list), so
     its `zone-<n>` id and its place in the first-match rule do not change; moving a zone onto another layer is
     still `rack.layer_zone_remove` then `rack.layer_zone_add` (documented in the command description).
   - An impossible range is refused (`isValidRackZone` plus the existing `zoneArgsRefusal`) before anything is
     written, and a missing zone returns `NotFound`.
   - Exactly one `addUndoStep` captures the previous zone; the `__transaction` payload advertises that
     checkpoint with the note that first-match order is unchanged.
2. `src/core/ControlReversibilityTableClapInstrument.cpp:123` - `R("rack.layer_zone_set", RC::TrueInverse, true,
   ...)` next to the zone add/remove rows.
3. `src/gui/InstrumentCommandMenus.cpp:109` - `Edit...` is now the row's FIRST action,
   `act("Edit...", "rack.layer_zone_set", {{"zone", "zone"}}, where, true)`, exactly as `midiParts` does it, so
   Enter and a double-click ask for the ranges and write them back. `Remove` stays the second action and
   `Add Zone...` the list-wide extra. `include/CommandLists.h` and `docs/KNOWN-LIMITATIONS.md` say the same.
4. `tools/mcp-zene-control/zene_control/commands_snapshot.json` regenerated from a live instance of this build
   (940 ids across 78 groups), and `README.md:62`'s canary moved `939 ids` -> `940 ids` in the same commit.
5. `docs/RELEASE-NOTES-v0.3.0-alpha.md:1149-1158` - the A16-HISTOGRAM block is a DERIVED artefact that
   `ReversibilityContractTest::theTableHistogramIsTheDocumentedOne` reads on every run; the new `true_inverse`
   row moves it to `rows=949 true_inverse=469 snapshot=42 irreversible=25 not_mutating=413`, with the
   narrative line above it naming this change. Without that re-take the test fails (see RED/GREEN below).

Round 2's `CommandListDialog` machinery is gone: `include/CommandListDialog.h` and `src/gui/CommandListDialog.cpp`
are byte-identical to `509f3d9e18` (`git diff --stat 509f3d9e18 -- include/CommandListDialog.h
src/gui/CommandListDialog.cpp` is empty), so `CommandListDialog::runAction` is back at its old complexity and no
complexity baseline was re-anchored.

Sibling paths checked: `rack.layer_zone_add` / `rack.layer_zone_remove` still take the same arguments and keep
their rows; the channel Rack Zones list (`RackZonePanel`) is untouched; `ControlRegistry` schema validation
(`ControlRegistry.cpp:251`) rejects out-of-range keys/velocities before the handler, and the handler's
`isValidRackZone` covers the low > high case the schema cannot see.

## Regression tests

`tests/src/gui/InstrumentSetupUiTest.cpp` (existing file for this area):

- `zonesDialog` (line 200) - clicks `LayerRackPanel`'s `Zones...` button and returns the list it opens.
- `layerZoneRangesAreEditedFromTheRow` (line 485) - two zones; opens the list through the panel button; asserts
  `Edit...` is action 0; `activateRow` (what Enter and a double-click do) opens the form; the form offers the
  four range fields and NOT `zone`; writes 36/60/10/100; asserts the count is still 2, zone 0 holds the new
  values, zone 1 is untouched, `zone-0` is still in the list, and one undo / one redo restore and reapply.
- `layerZoneEditRefusesARangeItCannotTake` (line 554) - `low_key` 90 above `high_key` 10 is refused, the zone is
  unchanged and the undo stack depth is unchanged (no half-edit).

No test skip was added or copied; both cases run on this machine.

## RED / GREEN, with the exact commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f.r3/logs`

RED - the product files at the branch base (`509f3d9e18`, whose product code equals the train base's for this
area), test file unchanged:

```
git checkout 509f3d9e18 -- include/CommandListDialog.h src/gui/CommandListDialog.cpp include/CommandLists.h \
  src/core/ControlCommandsRackLayers.cpp src/core/ControlReversibilityTableClapInstrument.cpp \
  src/gui/InstrumentCommandMenus.cpp                                            # EXIT 0
cmake --build build --target InstrumentSetupUiTest -j4                          # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerZoneRangesAreEditedFromTheRow \
  layerZoneEditRefusesARangeItCannotTake                                         # EXIT 2
```

`red-4b-base.log`: `BUILD_EXIT=0`, `TEST_EXIT=2` - `FAIL! layerZoneRangesAreEditedFromTheRow`, `FAIL!
layerZoneEditRefusesARangeItCannotTake` (`actionIndex(spec, "Edit...")` is -1: the list has no Edit action).

GREEN - the fix restored by forward-applying the patch captured from the working tree:

```
git checkout HEAD -- <the same six paths> && git apply <logs>/fix.patch        # EXIT 0
cmake --build build --target zene InstrumentSetupUiTest -j4                    # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerZoneRangesAreEditedFromTheRow \
  layerZoneEditRefusesARangeItCannotTake                                         # EXIT 0
```

`green-4b.log`: `APPLY_EXIT=0`, `BUILD_EXIT=0`, `TEST_EXIT=0` - 4 passed, 0 failed.

An intermediate run, recorded because it explains the RED baseline: reverse-applying only this round's patch
(`git apply -R <logs>/fix.patch`, `REVERSE_EXIT=0`, build `EXIT 0`, test `EXIT 1`, `test-6-red-4b-rerun.log`)
still had round 2's `Edit...` action on HEAD, so the refusal case passed there. A test that passes without the
product change is not a regression test, which is why RED is measured against the base product files, where both
cases fail.

After the fix, the whole family passes (`test-17-family.log`):

```
cd build/tests && ctest -R "CommandFormTest|InstrumentSetupUiTest|InstrumentLayersCommandsTest|ReversibilityContractTest" --output-on-failure   # EXIT 0
```

`100% tests passed out of 4`. `ReversibilityContractTest` full binary: 9 passed, 0 failed (`test-13-rev-full.log`);
`ControlRegistryTest` full binary: 28 passed, 0 failed (`test-14-registry-full.log`).

The histogram test was red after the new row and before the doc re-take (`test-4-family.log`):
`FAIL! theTableHistogramIsTheDocumentedOne ... measures 940 rows = 468 true_inverse ... which for this build is
939 rows = 467 true_inverse`. With the block re-taken: `test-10-histogram.log` `HIST_EXIT=0`.

## Gates and the GUI harness

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>    # EXIT 0
```

`gates-2.log`: every gate PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new
item in your files"), `RESULT: PASS`. The first run (`gates-1.log`, `GATES_EXIT=1`) failed only `file-length:
NEW: new file over 500 lines: src/core/ControlCommandsRackLayers.cpp (504)`; the new command's code was
compressed to fit (`bash tests/file-length-gate.sh --check` -> `EXIT 0`), no baseline file was edited
(`git diff --stat -- tests/file-length-baseline.tsv tests/complexity-baseline.tsv` is empty).

```
cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <worktree>/build/zene <logs>/harness-shots   # EXIT 0
```

`harness-1.log`: `PASS: shell control-surface driver (every check held)`. Screenshots it captured through
`window.screenshot`: `harness-shots/shell-arrange.png`
`sha256 7ccf55faaf56f0b54e5f0f97e3c927bcbaf1a125bfd7f87f1dc92048188c3029`, `shell-mix.png`
`7d305784e769e6d571b595e507f18389778ca8a17eaa7496fa5f15e54827849a`, `shell-edit.png`
`ae806604f8de05abc1035b4e4d4efe3514d96b983e488ab36bdfab2e56cd35db`.

The zone form and the edited row are captured by the regression test itself, which drives the real widgets:
`gui-1129-edit-zone-form.png` `sha256 d07c48d5286b2d33d92f321716c0c0c8021d35b6be0716433fa51f41074f676f` (form
titled `rack.layer_zone_set`, target and zone fixed, four blank range fields) and
`gui-1129-zone-row-after-edit.png` `sha256 cbff5c1e4a3e4bd0159ccdf798ab8ca1eab64eed3af11e18b41380ed79afaaf1`
(row `zone-0` 36/60/10/100, `zone-1` 60/60/0/200 untouched, `Edit...` leftmost).

## Self-check

- **Why is a control command added when bug fixes may not move the canary?** The round-3 DIAGNOSTIC CHECKPOINT
  on this cluster prescribes exactly this: add `rack.layer_zone_set`, register its reversibility row, regenerate
  `commands_snapshot.json`, bump README's canary by one id, and make `Edit...` the row action - "CommandListDialog
  is not touched". The canary did move and was re-taken in the same commit (README `939` -> `940`,
  `commands_snapshot.json` regenerated from the built binary: `snapshot-1.log`, `SNAPSHOT_EXIT=0`, "940 commands
  ... 940 id(s) across 78 group(s)"). No other command id was added, renamed or retired.
- **Is the fix at the cause?** The cause was "no action and no command writes an existing zone's ranges back".
  The list now has that action as the row's primary one (Enter and double-click reach it), the command writes the
  zone at its own index with one checkpoint, and the add/remove paths are unchanged.
- **No collateral damage?** Old projects are untouched: the command reads and writes the in-memory zone list and
  the saved XML schema is unchanged; the new command is additive. Blank fields keep values, and a range the zone
  cannot take is refused before any write, so no other caller is rejected. `RackZones::assign` is the existing
  setter used by `rack.layer_zone_add`/`remove`'s siblings.
- **Realtime / undo?** Nothing here runs on the audio thread: the handler runs on the control thread like every
  sibling `rack.*` command. Undo is one `addUndoStep` capturing the previous zone; the test asserts one undo
  restores the previous ranges and one redo reapplies them, and that a refusal adds no step.
- **The histogram figure** moved because this change adds a `true_inverse` row; the test itself names the
  procedure ("re-take the published block in the same change") and that is what the diff does. It is the same
  maintenance the release notes already record for each earlier lane (`Q050-211`, `Q050-317.1`).
- **Unverified:** TSan does not run on this box; the change touches no code the audio thread reads. The GUI
  harness (`control-shell.py`) exercises the shell, not the modal Zones list - that list is modal and not reachable
  over the control socket, so the interaction is driven and captured by the Qt test instead.

## Other findings

- The channel Rack Zones list (`RackZonePanel`) has the same read-only range fields and no edit action for its
  zones. Out of scope here; left as it is.
- The Layer Rack panel still has no visible close affordance, and Escape / Alt+F4 on it did nothing in Luna's
  session. That is the second half of the observation, unrelated to the range values; not changed here.
- Four `InstrumentSetupUiTest` cases skip in this build for device-dependent reasons that predate this change.
- `tests/file-length-gate.sh --check` reports `WasmSandbox.cpp` as "improved" (at or below 500 lines) - a
  pre-existing drift in the baseline, not written by this change.
