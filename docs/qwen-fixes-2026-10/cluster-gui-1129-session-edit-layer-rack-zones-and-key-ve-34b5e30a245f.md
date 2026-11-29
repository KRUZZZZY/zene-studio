FIXED

# cluster gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f — Layer zone range values have no edit action

## Verdict: REAL — a layer zone's key and velocity ranges are now edited from its row, as one undo step

Round 1 returned FALSE-POSITIVE and was sent back, correctly: that report answered "the ranges are set when a
zone is created (Add Zone...)", not "an existing zone's ranges can be edited". The row's only action was Remove
(`src/gui/InstrumentCommandMenus.cpp:106` at `34b5e30a24`), so the sweep's reported workflow — open Layer Rack,
add a layer, open Zones, change the low-key value — was not available at all. This round implements it.

The command set has no zone setter (`rack.layer_zone_add`, `rack.layer_zone_remove`, `rack.zone_*`,
`plugin.midi_part_set` — no `*zone_set*` in the 939-command capture) and a bug fix must not add a control command
(it moves the ControlCommandsSnapshot canary). So the edit is the pair of verbs that *does* change a range —
"make the zone with the wanted ranges, drop the old one" — run as **one** undo step through the journal's own
merge, with the form starting from the values the row already shows.

## The change

| File:line | What |
| --- | --- |
| `include/CommandListDialog.h:60-67` | `RowAction` gains `prefill` (argument -> row field, filled into the form), `then` (a second command run after this one), `thenFromRow`, `thenFixed`. Unset for every other list, so nothing else changes. |
| `src/gui/CommandListDialog.cpp:118-124` | `secondStep()`: runs the second verb and, when the window holds exactly the two steps (`undoDepth() == depth + 2`), merges them with `ProjectJournal::mergeCheckpointsSince(mark)` — one Ctrl+Z restores both, a redo replays both in push order (`src/core/ProjectJournal.cpp:158-169`, `:400-401`). A step another edit pushed while the form was open is never swallowed: the guard then fails and the pair simply stays two steps. |
| `src/gui/CommandListDialog.cpp:277-283` | `runAction()` fills `CommandCall::defaults` from `prefill` — the row's own values are where the edit starts. |
| `src/gui/CommandListDialog.cpp:288-291` | `runAction()` builds the second `CommandCall` from `then`/`thenFixed`/`thenFromRow` and dispatches the pair. |
| `src/gui/CommandListDialog.cpp:396-418` | `dispatchPair()`: marks the journal (depth + top serial) before the first verb, and runs the second + merge after it succeeds — whether the first ran at once or through its form (the form is non-modal, as `dispatch()` already opens it). A cancelled form reports "cancelled"; a refused first verb leaves the zone untouched. |
| `src/gui/InstrumentCommandMenus.cpp:111-118` | `CommandLists::layerZones` gains **Edit...**, `rack.layer_zone_add` with `layer` from the row and the four ranges prefilled, `then = rack.layer_zone_remove` on the row's own `zone`, `thenFixed = {target}`. It is the list's FIRST action, so Enter and a double-click on a row edit it (`include/CommandListDialog.h:47-48`) instead of dropping the zone — the sweep's exact repro. |
| `include/CommandLists.h:123-125`, `docs/KNOWN-LIMITATIONS.md:2868-2872` | The two contract statements that said this surface is "remove one, add one" now say an edit exists, and name its one consequence: the edited zone is re-created, so it moves to the end of the list (visible only where zones overlap; first match wins). |

No control command was added or changed, and no undo step was added to the journal by hand: the pair is two
ordinary commands merged, so whole-project save/load, the `<zone>` format (`include/RackZones.h:106-108`) and
`control.undo`/`control.redo` are untouched. Nothing on the audio thread changed — the diff is the shared list
dialog and one `ListSpec`.

## The regression test

`tests/src/gui/InstrumentSetupUiTest.cpp` (the existing dialogue-driving test for this area), two functions:

- `layerZoneRangesAreEditedFromTheRow` — an instrument track with no instrument loaded (so it does not skip:
  `rack.layer_zone_add` on layer-0 needs no device), one zone 0..127 / velocity 0..200; the Layer Zones list is
  built with `CommandLists::layerZones`, `Edit...` must be action 0, `runAction` must open a form, the form must
  carry the row's values (0/127), then the form is filled with 36/60/10/100 and run: the model is one zone with
  exactly those ranges, the list's row shows 36/60, **one** `control.undo` restores 0/127/0/200, and one
  `control.redo` brings 36/60/10/100 back.
- `layerZoneEditRefusesARangeItCannotTake` — low 90 / high 10 is refused: the zone keeps 0..127 and
  `undoDepth()` is unchanged, so a refusal leaves no half-edit on the stack.

No skip was added, no `QSKIP`/`QEXPECT_FAIL`, and the test depends on no clock, timer, sleep or thread: it drives
the real widgets and the real registry synchronously (`CommandListDialog::runAction`, then the `CommandForm` the
action opened, via the file's existing `fillAndRun` helper).

## Commands and EXIT codes (logs in `...r2/logs`)

| # | Command | Log | EXIT |
| - | ------- | --- | ---- |
| 1 | `cmake --build build --target InstrumentSetupUiTest -j4` (test written, fix absent) | `build-1.log` | 0 |
| 2 | `./InstrumentSetupUiTest layerZoneRangesAreEditedFromTheRow layerZoneEditRefusesARangeItCannotTake` — **RED** | `test-1-red.log` | **2** — both fail: `'edit >= 0' returned FALSE (the Layer Zones list has no action that edits a row's ranges)` at :471 and :522 |
| 3 | `cmake --build build --target zene InstrumentSetupUiTest -j4` | `build-2.log` | 0 |
| 4 | same two cases — first GREEN attempt | `test-2-green.log` | 1 — `zoneCount()` 2, because the composed `then` call lacked the list's `target`; fixed at `src/gui/InstrumentCommandMenus.cpp:117` (`edit.thenFixed = where`) |
| 5 | `cmake --build build --target zene InstrumentSetupUiTest -j4` | `build-3.log` | 0 |
| 6 | `./InstrumentSetupUiTest` (whole binary) | `test-3-green.log` | 0 — 7 passed, 0 failed, 4 skipped (the pre-existing device-dependent cases; the two new ones PASS) |
| 7 | `ctest -R "CommandFormTest\|InstrumentSetupUiTest" --output-on-failure` from `build/tests` | `test-4-family.log` | 0 — 2/2 passed |
| 8 | `git diff -- include/CommandListDialog.h include/CommandLists.h src/gui/CommandListDialog.cpp src/gui/InstrumentCommandMenus.cpp > fix.patch` then `git apply -R fix.patch` | — | 0, 0 |
| 9 | build + run with the product change **reverted** — **4b RED** | `test-5-red-reverted.log` | build 0, test **2** — same two failures at :471/:522 |
| 10 | `git apply fix.patch` | — | 0 |
| 11 | build + `./InstrumentSetupUiTest` — **4b GREEN** | `test-6-green-restored.log` | build 0, test **0** — both new cases PASS |
| 12 | `python3 .../feature_check.py <worktree>` | `gates-1.log` | 0 — `RESULT: PASS`, 8/8 |
| 13 | `ZENE_UI_SHOT_DIR=<logs> ./InstrumentSetupUiTest layerZoneRangesAreEditedFromTheRow` | `test-7-green-shots.log` | 0 — writes the two screenshots below |
| 14 | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/harness-shots` (the GUI harness) | `harness-1.log` | 0 — `PASS: shell control-surface driver (every check held)` |

Screenshots of the driven interaction (the control socket's `window.screenshot` cannot open this dialog — no
command shows a list window — so the picture is taken where the edit is driven, from the test; run 13):

| Evidence | `sha256` |
| --- | --- |
| `gui-1129-edit-zone-form.png` — the form `Edit...` opened: target fixed, layer `layer-0`, and the four range fields prefilled with the row's values (127 / 200 / 0 / 0) | `f337e719161c0db004e50fc23f59b0348a9bcbad512e056c15a27e2b6ee77f85` |
| `gui-1129-zone-row-after-edit.png` — the row after Run: `zone-0`, `layer-0`, 36 / 60 / 10 / 100, with **Edit...** as the leftmost (primary) action, Remove beside it and the Results log line `Edit...: done` | `f09fe8aa0b3257e73d93480db0ae19bcc0ba6ed7ee86f1bdfe61d265a991044d` |

The harness run's own `window.screenshot` PNGs are in `harness-shots/` (`shell-arrange.png`
`7ccf55faaf56f0b54e5f0f97e3c927bcbaf1a125bfd7f87f1dc92048188c3029`, `shell-mix.png`
`7d305784e769e6d571b595e507f18389778ca8a17eaa7496fa5f15e54827849a`, `shell-edit.png`
`673305dbb766fcdfeb8e783e37341e72ee408900eb50ea7e012d5b1ec8d9efc1`).

## Test matrix

- **Normal path** — edit a zone's four ranges from its row: model 36/60/10/100, list row shows them, one zone
  (not two). Covered by `layerZoneRangesAreEditedFromTheRow` (run 6/11).
- **Primary action / the reported repro** — `Edit...` is action 0, so Enter and a double-click edit the row
  instead of removing it (asserted `QCOMPARE(edit, 0)`); the Remove action keeps its "are you sure".
- **Undo / redo** — the pair is one step: `REV_UNDO_OR_FAIL()` (one `control.undo`) restores 0/127/0/200, one
  `control.redo` replays 36/60/10/100 (`src/core/ProjectJournal.cpp:158-169` runs a merged step's actions in
  reverse on undo and in push order on redo). The merge is guarded by `undoDepth() == depth + 2`.
- **Failure** — a range the zone cannot take (low 90 / high 10) is refused by the command, the zone is unchanged
  and the undo stack keeps its depth: the second verb never runs. Covered by `layerZoneEditRefusesARangeItCannotTake`.
  A cancelled form reports "cancelled" and changes nothing.
- **Exhaustion** — layer zones have no count cap (`rack.layer_zone_add` has no limit refusal, unlike MIDI parts'
  128), and an edit adds one and drops one, so the zone count is unchanged: there is no exhaustion path to test.
- **Reconfiguration** — the merged pair undoes and redoes to exactly the previous list (insert the old zone at its
  index, then drop the appended one), so no renumbering survives an undo.
- **Audio thread** — nothing added or changed on any render path; the diff is GUI dispatch plus one `ListSpec`.
- **Platforms** — `QHash`, `QJsonObject`, `quint64`, `CommandCall`/`CommandForm` only: no Qt-6-only API, no
  `std::filesystem`, no `windows.h` names; Qt 5.15/MSVC build the same code.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  Reverted (`git apply -R fix.patch`, rebuild): `test-5-red-reverted.log`, build EXIT=0, test **EXIT=2** — both
  cases fail with `'edit >= 0' returned FALSE` at `InstrumentSetupUiTest.cpp:471` and `:522`. Restored
  (`git apply fix.patch`, rebuild): `test-6-green-restored.log`, build EXIT=0, test **EXIT=0** — both PASS. The
  pre-fix RED is also `test-1-red.log` (EXIT=2).
- **"The test is deterministic: no wall-clock timing, sleeps or races."** It drives the real `CommandListDialog`
  and the real `CommandForm` synchronously — `runAction` opens the form, `fillAndRun` fills and accepts it, the
  journal merge runs inside the `ran` signal — and asserts model values and `undoDepth()`. No `QTest::qWait`, no
  timer, no thread, no clock, no environment-dependent device (the track carries no instrument on purpose, so the
  case runs instead of skipping).
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** The cause
  is that this list had no way to change a row's values. Its siblings were walked: the other list actions
  (`include/CommandListDialog.h`, `CommandListDialog::runAction`/`dispatch`, unchanged when `prefill`/`then` are
  empty — every other `ListSpec` leaves them unset, checked with the `fork-sources` gate and `CommandFormTest`,
  run 7), the chip's `Remove` (still by label, still confirmed), the sibling zone list (a channel's Rack Zones,
  `src/gui/CommandLists.cpp:91-103`, deliberately unchanged: this finding is the layer rack's, and that surface
  has the same gap recorded under Other findings), and the command family (`rack.layer_zone_add`,
  `rack.layer_zone_remove` untouched — no schema, handler, undo step or reversibility entry changed).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it."** No persistence code touched: the `<zone>` children of the
  track's layer rack are written and read by `RackZones` exactly as before (`include/RackZones.h:106-108`), and the
  edit goes through the same `rack.layer_zone_add`/`_remove` handlers, so a project saved after an edit is an
  ordinary zone list. No limit or validation was added — the range checks stay the handlers' own. `RowAction`'s new
  fields default empty, so all ~50 other lists dispatch exactly as before (the whole `InstrumentSetupUiTest`
  binary and `CommandFormTest` pass, runs 6/7).
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** Not applicable — the verdict is FIXED, and this round supersedes round 1's FALSE-POSITIVE (it was sent
  back because it did not show an edit path; one now exists at `src/gui/InstrumentCommandMenus.cpp:111-118`).
- **Nothing added runs on the audio thread** — the only executable change is `CommandListDialog::dispatchPair`
  and `secondStep`, both UI-thread dialog code; they allocate (a `CommandCall`, a lambda capture) only while a
  user is in a dialog, never per audio period, and they take no lock.

## Other findings

Not fixed here (out of this finding's scope, or needing a feature decision):

1. **A channel's Rack Zones list still has no edit action** (`src/gui/CommandLists.cpp:91-103`: Remove + Add
   Zone...). The same `prefill`/`then` pair would give it one; it is a separate finding about that surface, and
   adding it here would change behaviour outside this bug.
2. **The edited zone moves to the end of the zone list**, because the command set has no in-place zone setter
   (composing add + remove re-creates it). Where zones overlap, first-match order matters, so this is stated in
   `docs/KNOWN-LIMITATIONS.md` next to the interface. An in-place edit would be `rack.layer_zone_set` — the layer
   sibling of `plugin.midi_part_set` (`src/core/ControlCommandsPluginParts.cpp:278-330`) — which is a feature, not
   a bug fix, and would move the ControlCommandsSnapshot canary.
3. **The last transaction record after an edit names the first half of the merged step.** The pair keeps the first
   step's serial (`src/core/ProjectJournal.cpp:411`), so the `__transaction` the second command recorded no longer
   names a separate step. `control.undo` still returns the pre-edit state (asserted in the test), and agents do not
   drive this dialog, so nothing replays that record — but a client that kept it would find it stale.
4. **The Layer Rack panel still has no close affordance of its own and ignores Escape** (the sweep's second
   symptom): `showLayerRack` makes a bare `QWidget` with `Qt::Window` and no dialog buttons
   (`src/gui/LayerRackPanel.cpp:270-277`). Separate finding about that panel.
5. **Four F2 instrument GUI cases still skip in this build** (`outputBusesAreListedRoutedAndUndone`,
   `midiPartsAreAddedEditedRemovedAndUndone`, `layerRackMixesOpensAndRemovesALayer`, `perVoiceModulationIs…`):
   no `tripleoscillator`/`clapinstrument` module is exposed to the test run and `LMMS_PLUGIN_DIR` may not be set.
   The two new cases were written not to depend on that (run 6: 7 passed, 0 failed, 4 skipped).

## Completion check

```
cd <worktree> && python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-edit-layer-rack-zones-and-key-ve-34b5e30a245f
```

Result and every ASK answer are recorded above; the run is `submit-1.log` (and `submit-2.log` on the final commit).
