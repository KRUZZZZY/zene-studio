FIXED

# cluster new-p8-90 - `plugin.output_bus_route` restores the bus activation state

**Verdict: FIXED (round 3).** Routing a dormant VST3 auxiliary bus changes the activation that
`plugin.output_buses` reports (`active`, `src/core/ControlCommandsPluginBuses.cpp:104`), so an undo that leaves the
bus on leaves observable state changed. Round 1's FALSE-POSITIVE is withdrawn. Round 2's fix recorded only the buses
a route switched on and had two holes this round closes: (a) the VST3 host refused to switch a bus off while a later
bus was on, so a layout with a hole could not be restored, and (b) the transaction advertised
`plugin.output_bus_route` back to the old channel as its inverse, which restores the route but not the activation, so
a client replaying `transaction.inverse` still left the bus on.

## 1. Root cause

`InstrumentOutputBuses::route()` asks the host's enable hook to switch a bus on (for VST3: the bus and every bus
before it, `Vst3Instrument::enableOutputBus`), but nothing took the activation back. The undo step recorded the
previous channel only (`ControlCommandsPluginBuses.cpp` before this work: capture at `:182`, restore at `:195`).

## 2. The fix (snapshot the activation, restore exactly that)

| file:line | change |
|---|---|
| `include/InstrumentOutputBuses.h:77-107` | `DisableHook`/`setDisableHook()`; `Activation` (one bool per bus), `activation()` and `restoreActivation(before)`; `route()` is back to `(bus, channel)`. |
| `src/core/InstrumentOutputBuses.cpp:205-224` | `activation()` snapshots buses 0..n from the layout the host reported; `restoreActivation()` switches off, highest first, every bus 1..n that was inactive in the snapshot and is active now - no route guard, no "later bus is on" refusal, so any bus returns to its original state. |
| `plugins/Vst3Effect/Vst3HostReports.cpp:122-138` | `HostedPlugin::deactivateOutputBuses()` no longer refuses when a later bus is active (comment says why: the restored state may have a hole the plug-in already ran in). Still only on an unprepared component, still false when the component refuses. |
| `plugins/Vst3Instrument/Vst3Instrument.cpp:121,242-262` | `disableOutputBus()` mirrors `enableOutputBus()`: `requestChangeInModel` + process gate, `release()`, deactivate, `prepare()`, layout re-report - one release/prepare cycle per bus. Indentation of the hook line fixed. |
| `src/core/ControlCommandsPluginBuses.cpp:185-190` | route: `before = buses.activation()`; a refused route calls `restoreActivation(before)` so no bus a half-successful enable switched on stays on. |
| `src/core/ControlCommandsPluginBuses.cpp:193-217` | a route is a step when the channel OR the activation changed; the undo is `route(bus, previous)` + `restoreActivation(before)`; the transaction's inverse is now `control.undo` with empty args (as `create_channels` does), with the mechanism text naming the activation restore. |
| `src/core/ControlCommandsPluginBuses.cpp:277-336` | create_channels: `before = buses.activation()` taken once; `undoCreated(buses, created, before)` is shared by the rollback of a refused call and the recorded undo step (un-route highest first, delete channels, `restoreActivation(before)`); the redo re-creates and re-routes (which re-activates). |
| `src/core/ControlReversibilityTableClapInstrument.cpp:75-86` | the two rows state what the undo now does (and, for the route, that the advertised inverse is `control.undo`) - the old "stays active" admission is gone. |

No control command was added; no command description or schema changed (the commands-snapshot canary is untouched).
The `<outputbuses>` save format and `loadSettings()` are untouched.

## 3. Tests (command path, per-bus assertions)

`tests/src/core/ControlPluginBusActivationTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`) drives `ControlRegistry::invoke` and reads the per-bus `active` and
`channel` fields of `plugin.output_buses` (a string such as `+--+-` = Main on, Kick/Snare off, Aux on, Tail off):

- `routeUndoRedoRestoresTheSparseActivationBusByBus`: route bus 2 (`+--+-` -> `++++-`), `control.undo` (`+--+-`, no
  route), `control.redo` (`++++-`, route back), undo again. Aux (bus 3) stays on throughout: the hole case.
- `theAdvertisedInverseOfARouteRestoresTheActivation`: the transaction's `inverse.op` is `control.undo`; replaying it
  from `ControlRegistry::transactions()` restores `+--+-` and no route.
- `reroutingAnActiveBusTouchesNoActivationAndTheFirstUndoSwitchesItOff`: second route of an already-routed bus moves
  only the route; first undo keeps the bus on, second switches it off.
- `createChannelsUndoRedoRestoresTheSparseActivationBusByBus` and
  `theAdvertisedInverseOfCreateChannelsRestoresTheActivation`: the sibling path (routes 1..4, `+++++` -> `+--+-`,
  channels removed, redo, replayed inverse).
- `aRefusedRouteLeavesTheActivationAsItWas`: Locked refuses; activation, routes and the undo stack are unchanged.

The existing `ControlPluginBusesTest` keeps the round-2 cases (route/undo/redo of Aux and the refused
create_channels rollback). `tests/src/plugins/BusesTestInstrument.cpp` gained a SPARSE layout
(`loadSettings(<busestestinstrument layout="sparse"/>)`: Kick, Snare, Tail off, Aux on; the enable hook activates the
bus and every bus before it like a VST3 host; the disable hook switches off any bus). The disable hook is installed
through a template `requires` probe so the stand-in still compiles against a tree without
`setDisableHook` - that is what lets the test fail on behaviour, not on a build error, with the product reversed.

Deterministic: every step is a synchronous registry call; no timer, sleep, thread, clock or wait. The state is read
back through the same command surface a client uses.

## 4. Reproduction record (RED / GREEN), logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-90.r3/logs`

All product files of the WHOLE fix (rounds 2 and 3) were reversed, tests kept:

| step | command | EXIT |
|---|---|---|
| patch | `git diff 27624ff427 HEAD -- src include plugins > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| RED build | `cmake --build build --target ControlPluginBusActivationTest buses_test_instrument -j4 > logs/build-red-1.log` | 0 |
| RED run | `cd build/tests && ctest -R ControlPluginBusActivationTest --output-on-failure > logs/test-red-1.log` | **8** |
| restore | `git apply logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target ControlPluginBusActivationTest ControlPluginBusesTest buses_test_instrument vst3effect vst3instrument -j4 > logs/build-green-4.log` | 0 |
| GREEN run | `ctest -R "ControlPluginBus|InstrumentRoutingTest|InstrumentLatencyPdcTest|Vst3BusMapTest" > logs/test-family-1.log` (after building those targets plus `clapinstrument`, `lv2instrument`: `build-family-1.log`, EXIT=0) | **0** (5/5 passed) |

RED, from `test-red-1.log` (reported by the run, 5 of 8 slots fail; the refusal case passes both ways, as it should):
`routeUndoRedoRestoresTheSparseActivationBusByBus` Actual `++++-` Expected `+--+-` (line 195);
`theAdvertisedInverseOfARouteRestoresTheActivation` Actual `plugin.output_bus_route` Expected `control.undo` (line 216);
`reroutingAnActiveBus...` Actual `++-+-` Expected `+--+-` (line 240);
`createChannelsUndoRedoRestoresTheSparseActivationBusByBus` and
`theAdvertisedInverseOfCreateChannelsRestoresTheActivation` Actual `+++++` Expected `+--+-`.
(A first green run on the same tree: `build-green-3.log` EXIT=0, `test-green-3.log` EXIT=0, 2/2.)

Note on `test-green-4.log` (EXIT=8): the filter `ControlPluginBus|ControlReversib` also matched
`ControlReversibilityTranscript`, which fails with `the LADSPA host plugin 'ladspaeffect' is not in this build` - an
environment gap in this build tree, unrelated to buses (the two bus tests in that log passed). I did not re-run it
on the base.

## 5. Gates

`python3 .../feature_check.py <worktree>` -> `gate-2.log`, EXIT=0, all eight rows PASS (the first run, `gate-1.log`
EXIT=1, was the two source manifests not being in sorted order; fixed in the second commit). `submit_check.py`
-> `submit-1.log` EXIT=0.

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Yes: reverse patch of all product files EXIT=0, rebuild EXIT=0, run EXIT=8 with five behaviour failures (table in
section 4, `test-red-1.log`); re-apply EXIT=0, rebuild EXIT=0, run EXIT=0 (`test-family-1.log`, 5/5). The red run
fails on assertions about `active` and `inverse.op`, not on a missing API (the stand-in builds either way).

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
Every step is a synchronous `ControlRegistry::invoke`; the layout is set through `restoreState()` on the test
instrument; no `qWait`, timer, thread or clock. The seam is the stand-in's `loadSettings` layout switch.

**ASK: The fix is at the cause and complete.**
Callers of `InstrumentOutputBuses::route`: the two command paths (route, create_channels incl. its redo), the load
path (`loadSettings`, no undo, unchanged semantics) and `InstrumentRoutingTest`; the 3-argument overload of round 2
is gone, so nothing else sees an API change. Enable-hook users: `Vst3Instrument.cpp:120`, the stand-in,
`InstrumentRoutingTestParts1.h:156`. CLAP/LV2 set no disable hook: they have no inactive buses, so `restoreActivation`
has nothing to switch off. Targets including the header were rebuilt: `zene`, `buses_test_instrument`, `vst3effect`,
`vst3instrument`, `clapinstrument`, `lv2instrument`, `InstrumentRoutingTest`, `InstrumentLatencyPdcTest`,
`Vst3BusMapTest`, the two bus tests (`build-green-4.log`, `build-family-1.log`, EXIT=0).
Not verified: the real VST3 host path with a multi-aux-bus plug-in - there is no such fixture in the tree; it
compiles, `Vst3ChunkProbeTest` and `Vst3InstrumentTest` pass (`test-vst3-1.log`, EXIT=0), and the behaviour is
measured on the stand-in only. Known pre-existing limit left alone: the VST3 host packs only ACTIVE output buses
into ProcessData (`plugins/Vst3Effect/Vst3BusMap.cpp:35-57`), so a layout with a hole misaligns bus indexes; the
restore only returns to a state the plug-in already ran in and never creates a new hole.

**ASK: No collateral damage.**
`saveSettings`/`loadSettings` untouched (old projects load as before; a load routes and activates as before and
records no undo step). The only behaviour dropped is the VST3 "later bus is on" refusal of the round-2 deactivation,
which no other caller used. A command that changes nothing still records no step. Realtime: nothing on the audio
thread changed - `activation()`/`restoreActivation()` and `disableOutputBus()` run on the control/GUI thread and use
the same `requestChangeInModel` + process-gate bracket as `enableOutputBus()`; no allocation, lock or log was added
to a render path. Local TSan does not run on this box; this is reasoned from the design.

**ASK: ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED.

**ASK: Sibling commands in the changed command files.**
`ControlCommandsPluginBuses.cpp` registers three commands: `plugin.output_buses` (read-only, unchanged),
`plugin.output_bus_route` and `plugin.output_buses_create_channels` (the two routing commands; both restore the
activation, covered by the tests above). The check lists `modulator.*` and `rack.*` because it matched
`src/core/ControlReversibilityTableClapInstrument.cpp`, which holds their rows: I changed only the mechanism text of the
`plugin.output_bus_route` and `plugin.output_buses_create_channels` rows; every `modulator.*` and `rack.*` row and
handler (`ControlCommandsModulation.cpp`, `ControlCommandsRackLayers.cpp`) is unchanged and unaffected.

## Other findings

- `ControlReversibilityTranscript` fails in this build tree because `ladspaeffect` is not built (see section 4); not
  related to this change.
- `InstrumentLayersCommandsTest` segfaulted in an LV2 display-name path (`ControlCommandsRackLayers.cpp:69` ->
  `lilv_plugin_get_name(nullptr)`) in round 2's session, with and without the fix; not touched here.
- Follow-up worth a unit of its own: the VST3 host's ProcessData bus packing (`Vst3BusMap.cpp`) assumes active
  buses are contiguous from index 0; a plug-in that ships with a default-active bus after an inactive one would be
  misaligned regardless of this change.

Delegation: Haiku ran the first builds and test runs (green, VST3 build, red) and listed the VST3 targets; its five
starts were then used up, so the final rebuild, the family run, the gates and the report were done by me.
