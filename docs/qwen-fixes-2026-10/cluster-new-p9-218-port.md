FIXED

# new-p9-218-port: Layer rack controls can target the wrong layer after an external edit

## Verdict evidence

REAL, and fixed. At the base (`b3003349e6`), `LayerRackPanel::addRow(int layer)` captured the numeric
position in every row control:
- `src/gui/LayerRackPanel.cpp:201-239` (base) built Mute/Solo connecting `setMix(layer, ...)`
  (lines 211-212), the level box captured `layer` (line 223), Open captured `layer`
  (line 228), and Remove sent `layerName(layer)` (lines 231-233).
- Rows were rebuilt only by `refresh()` when the caption signature changed
  (`src/gui/LayerRackPanel.cpp:170-184`, base) and by the 500 ms timer
  (`RefreshMs = 500`, `src/gui/LayerRackPanel.cpp:51`, base, connected at lines 110-112).
- `rack.layer_remove` shifts the later layers down one (`include/InstrumentLayers.h:110-111`;
  handler `src/core/ControlCommandsRackLayers.cpp:240-268`). Before the next refresh, a stale
  row's numeric index names a different layer: in the regression test, removing layer-1 (A)
  makes B shift to layer-1 and C to layer-2; clicking B's old row (captured index 2) muted C
  under the old code (`RED` failure: `'layers.mix(1).muted' returned FALSE. (B's own stale Mute
  row did not mute B)`).

## The fix (at the cause, GUI thread only)

Each row now stores its layer's stable identity - a guarded `QPointer<InstrumentTrack>` to the
hosted layer track (the main track for layer-0):
- `include/LayerRackPanel.h:89-114` adds `Row::layerTrack`, `resolveLayer`,
  `currentLayer`, `rowsStale`, and changes `setMix` to resolve by identity.
- `src/gui/LayerRackPanel.cpp:59-67` `layerIdentity` records the layer track when the row is built.
- `src/gui/LayerRackPanel.cpp:136-148` `resolveLayer` finds the layer's current index against
  the live `rack.layers` model, or -1 when the layer/track is gone.
- `src/gui/LayerRackPanel.cpp:165-173` `currentLayer` resolves before any action; if the layer
  is gone it force-rebuilds and sets the status line to "That layer is no longer in the rack".
- `src/gui/LayerRackPanel.cpp:176-182` `setMix` resolves first, then runs the same
  `rack.layer_set` with the resolved current index.
- `src/gui/LayerRackPanel.cpp:254-300` `addRow` captures `identity` (not `layer`) in Mute, Solo,
  Level, Open and Remove lambdas; Open/Remove resolve via `currentLayer` before calling
  `openLayer` / `rack.layer_remove`.
- `src/gui/LayerRackPanel.cpp:233` `refresh()` also rebuilds when `rowsStale()`
  (`src/gui/LayerRackPanel.cpp:151-162`) finds a row whose hosted layer was destroyed/recreated
  elsewhere under the same captions (save/restore).

All five row controls use the same resolution path; this branch's gui-1201 label plumbing
(`Mute layer`, `Solo layer`, `Set the level`, `Remove layer`) is preserved. No command, schema,
save format or limit changed; undo still records exactly one existing rack command per row action.
No audio-thread code changed (GUI/control thread only). Sibling `DrumRackPanel` stores a stable
track id per row (`include/DrumRackPanel.h:83-93`) and `setPad` reads `rowAt(pad)->track`
(`src/gui/DrumRackPanel.cpp:151-157`), so it does not capture a bare numeric pad index in its control
connection.

## Regression test

`tests/src/gui/InstrumentSetupUiTest.cpp` slot
`layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval` (lines 666-740), using the existing GUI
harness. Three TripleOscillator layers A/B/C with distinct levels (B 50 %, C 25 %):
1. External `rack.layer_remove` of A; before refresh, click B's stale Mute row. Asserts B
   (now layer-1) is muted, C (now layer-2) is not, and both levels are unchanged.
2. Remove B externally; click B's stale Mute row. Asserts C (which took layer-1) is untouched.
3. Add D, externally remove layer-1, then click D's stale Remove row. Asserts D is removed.

Determinism: no sleeps, waits or wall-clock timing. The external removals are synchronous
registry calls and the test asserts `panel.rowCount()` still shows the pre-removal rows before
each stale click; no event loop runs between removal and click, so the 500 ms refresh timer
cannot fire. Screenshot proof (`new-p9-218-layer-rack-stale-row.png`,
sha256 `157c9c318971a5a14379bc8820094843fd312ac5bf80d9bbf8236bad03020e70`) shows after the
stale click row `layer-1: TripleOscillator` at `50.00 %` with Mute pressed and row
`layer-2: TripleOscillator` at `25.00 %` with Mute unpressed, status `Mute layer: done`.
The offscreen platform has no active window; `saveRackShotIfAsked` logs the fallback from
the control socket's `window.screenshot` active path to the panel's own grab.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-218-port.r2/logs`

RED (test added, product unchanged):
```
cmake --build build --target InstrumentSetupUiTest -j4 > .../logs/build-1.log 2>&1   # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-red-1.log 2>&1  # EXIT 1 (plugin missing; then built plugin)
cmake --build build --target tripleoscillator -j4 > .../logs/build-2.log 2>&1         # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-red-2.log 2>&1  # EXIT 1
```
`test-red-2.log`: `FAIL! ... 'layers.mix(1).muted' returned FALSE. (B's own stale Mute row did not mute B)`, `Totals: 2 passed, 1 failed`.

GREEN:
```
cmake --build build --target zene InstrumentSetupUiTest -j4 > .../logs/build-3.log 2>&1   # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-green-1.log 2>&1  # EXIT 0
cd build/tests && ctest -R "InstrumentSetupUiTest" --output-on-failure > .../logs/test-family-1.log 2>&1  # EXIT 0 (100% tests passed)
```

Final 4b proof on the committed test file:
```
git diff -- include/LayerRackPanel.h src/gui/LayerRackPanel.cpp > .../logs/fix.patch   # DIFF_EXIT 0
git apply -R .../logs/fix.patch                                                       # REVERT_EXIT 0
cmake --build build --target zene InstrumentSetupUiTest -j4 > .../logs/build-7-reverted-final.log 2>&1  # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-red-4-final.log 2>&1  # EXIT 1
git apply .../logs/fix.patch                                                          # APPLY_EXIT 0
cmake --build build --target zene InstrumentSetupUiTest -j4 > .../logs/build-8-reapplied-final.log 2>&1  # EXIT 0
cd build/tests && ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-green-4-final.log 2>&1  # EXIT 0
cd build/tests && ctest -R "InstrumentSetupUiTest" --output-on-failure > .../logs/test-family-2.log 2>&1  # EXIT 0 (100% tests passed)
```
`test-red-4-final.log` fails at the same B-mute assertion; `test-green-4-final.log` has `Totals: 3 passed, 0 failed`.
Screenshot proof run before the final revert/reapply:
```
cd build/tests && ZENE_UI_SHOT_DIR=.../logs ZENE_LAYERRACK_SHOT=.../logs/new-p9-218-rack-proof.png ./InstrumentSetupUiTest layerRackRowActsOnItsOwnLayerAfterAnExternalRemoval > .../logs/test-green-3-proof.log 2>&1  # EXIT 0
```

Gates:
```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-218-port > .../logs/feature-check-1.log 2>&1  # EXIT 0
```
Table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS,
no-tautology PASS, doc-figures PASS, complexity PASS (no new item in my files), file-length PASS
(no new item in my files), `RESULT: PASS`.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it: yes.
  `test-red-4-final.log` EXIT=1 (`layers.mix(1).muted` false); restored `fix.patch` and
  `test-green-4-final.log` EXIT=0 (`Totals: 3 passed, 0 failed`).
- The test is deterministic: no wall-clock timing, sleeps or waits. Seam: synchronous registry
  invocations and synchronous `QTest::mouseClick` with no event loop between each external removal
  and its stale click, plus the explicit stale-row precondition `panel.rowCount()` checked before
  each click.
- The fix is at the cause and complete: every row control (Mute, Solo, Level, Open, Remove)
  resolves its stored layer identity via `currentLayer`/`resolveLayer`; `refresh` rebuilds on
  `rowsStale()`; the only `setMix` callers are those controls; sibling `DrumRackPanel` was checked
  and already keys controls to a stable track id (`DrumRackPanel.cpp:151-157`).
- No collateral damage: no saved-data, XML, command schema or limit change. Old projects and
  saved racks load as before (the existing save/restore assertions in `InstrumentSetupUiTest`
  pass in `test-family-2.log`). No audio-thread allocation/locking added (GUI thread only);
  undo cards remain one existing rack command per action. No `QSKIP`/skip added.
- Verdict is FIXED (not ALREADY-FIXED or FALSE-POSITIVE); the base code's numeric captures at
  `src/gui/LayerRackPanel.cpp:211-233` and refresh-only rebuild at `:170-184` show the defect.

## Other findings

- Accessible names still read `Mute layer-2` etc. from build time until the next refresh rebuilds
  the row; the command resolves by identity so this display text lag is not a wrong target.
