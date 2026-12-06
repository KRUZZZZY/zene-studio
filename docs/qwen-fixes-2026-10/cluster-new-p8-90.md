FIXED

# cluster new-p8-90 - `plugin.output_bus_route` restores the bus activation state

**Verdict: FIXED.** Round 1's FALSE-POSITIVE is withdrawn: routing a dormant VST3 auxiliary bus changes the
activation state that `plugin.output_buses` reports, so an undo that left the bus on left observable state
changed. The route now records the buses it switched on and switches them off again inside the same
recorded step; `plugin.output_buses_create_channels` does the same through the one helper its undo and its
rollback share. No control command, result schema or description changed (the commands snapshot canary is
untouched).

## 1. The defect, reproduced before the fix

The command captured only the previous channel (`src/core/ControlCommandsPluginBuses.cpp:182` before the
change) and restored only that route (`:195`), while `InstrumentOutputBuses::route()` asked the host's
enable hook and reported nothing back (`src/core/InstrumentOutputBuses.cpp:181-192`): there was no way for
the undo to switch the bus off. RED run - the two new cases against the untouched product, log `005`, EXIT=2:

```
FAIL!  : ControlPluginBusesTest::undoOfARouteRestoresTheInactiveBusAndRedoSwitchesItOnAgain()
         '!busIsActive(3)' returned FALSE. (the undo restored the route but left the bus it switched on active)
   Loc: [../../tests/src/core/ControlPluginBusesTest.cpp(192)]
```

## 2. The fix, file by file

| file:line (after the fix) | change and why |
|---|---|
| `include/InstrumentOutputBuses.h:78`, `:92` | `DisableHook` + `setDisableHook()`, the inverse of the existing one-way `EnableHook`; the class comment states the round trip (inactive -> route -> inactive). |
| `include/InstrumentOutputBuses.h:94-105`, `:157-163` | `route()` takes an optional out-vector, new `restoreActivation()`, and three small private helpers (`activeInLayout`, `activate`, `deactivate`) so each function stays under the CCN limit. |
| `src/core/InstrumentOutputBuses.cpp:181-215` | `activeInLayout()`, and `activate()`: the capture around the hook, reporting what the host actually switched on - also after a refusal, so the caller can put it back - plus `route()`, which asks for the activation only when the bus is off. |
| `src/core/InstrumentOutputBuses.cpp:203-230` | `deactivate()` and `restoreActivation()`: highest bus first (VST3 lets the host drop buffers only for the *last* buses), skips a bus that is routed now or already off, and reports false when the host refuses - the undo is best-effort exactly like the route itself. |
| `plugins/Vst3Effect/Vst3Host.h:178-182`, `plugins/Vst3Effect/Vst3HostReports.cpp:122-141` | `HostedPlugin::deactivateOutputBuses()`: only on an unprepared component (the same precondition as `activateOutputBuses`, `:97-100`), refuses while a later bus is still active, sends `IComponent::activateBus(kAudio,kOutput,bus,false)`, marks the descriptor inactive and re-reads the layout - so the next `prepare()` does not switch it on again (`Vst3Host.cpp:467-470`). |
| `plugins/Vst3Instrument/Vst3Instrument.h:173`, `.cpp:121`, `.cpp:242-263` | `disableOutputBus()` mirrors `enableOutputBus()`: `requestChangeInModel` + process gate, `release()`, deactivate, `prepare()`, `applyChannelCounts()`, re-report the layout, latency, `doneChangeInModel()`. The hook is wired next to the enable hook. |
| `src/core/ControlCommandsPluginBuses.cpp:183-191` | the route command captures `switchedOn` and, on a refusal, switches them back off before refusing. |
| `src/core/ControlCommandsPluginBuses.cpp:199-207` | the recorded undo step routes the bus back **and** calls `restoreActivation(switchedOn)` - still ONE step; the redo re-routes, which switches the bus on again through the enable hook. |
| `src/core/ControlCommandsPluginBuses.cpp:276-287`, `:307` | `undoCreated()` is the inverse of a created setup, shared by the rollback of a refused call and the recorded undo step: un-route each bus (highest first), delete its channel, then `restoreActivation(switchedOn)`. |
| `src/core/ControlReversibilityTableClapInstrument.cpp:75-80`, `:81-85` | the two rows now state what the inverse does (it switches the buses off again / on again) instead of the old "a VST3 aux bus the route activated stays active" disclosure. Class and `reversible` are unchanged, and they are now honest. |
| `tests/src/plugins/BusesTestInstrument.cpp:95`, `:118-127` | the stand-in plug-in gets the host's deactivate side (only Aux can go off; a bus already off reports the state asked for), so the activation round trip is measurable without an SDK. |

## 3. Callers and siblings checked

- Every caller of `InstrumentOutputBuses::route()`: the route command's undo/redo
  (`ControlCommandsPluginBuses.cpp:203-207`), `createChannelFor` (`:256`, now passes the out-vector),
  `undoCreated` (`:286`), `loadSettings` (`src/core/InstrumentOutputBuses.cpp:242` - a project load
  activates buses as before and records no undo step, so nothing changed for saved data), and the tests'
  `cleanup()`. The new parameter defaults to `nullptr`, so all of them compile and behave unchanged.
- The sibling `plugin.output_buses_create_channels`: it accumulated activations and now restores them in
  its undo *and* in its rollback (the same `undoCreated`), covered by the second new case.
- CLAP and LV2 instruments set no enable hook and have no inactive bus (`ClapInstrument.cpp:152`,
  `Lv2Instrument.cpp:252` build layouts with real channel offsets), so they have nothing to restore and
  `restoreActivation()` answers false without touching them.

## 4. Realtime, undo and commands

- Nothing added runs on the audio thread. The capture is a control-thread `std::vector`; the disable hook
  runs in the same control/GUI-thread bracket as the existing enable hook (`requestChangeInModel` plus the
  process gate plus `release()`/`prepare()`), and the audio side (`deliver`/`routedBuffer`/`send`) is
  untouched. Races are argued, not measured (local TSan does not run on this box): the layout is only
  written on the control thread under the model-change guard, and the audio thread reads the published
  slots under the same guard contract as before.
- The undo stays ONE recorded step: the route restore and the deactivation are the same `addUndoStep`
  pair; the create-channels undo is still the one step it was.
- No control command was added and no description, schema or snapshot entry changed.

## 5. Test matrix

| path | case | evidence |
|---|---|---|
| normal | route a dormant bus -> active; one `control.undo` -> route gone **and** bus off; `control.redo` -> route back **and** bus on; a second undo leaves it off | `undoOfARouteRestoresTheInactiveBusAndRedoSwitchesItOnAgain`, log `009` PASS, `018` PASS |
| failure | a create-channels setup that a later bus refuses leaves no channel, no route, no transaction **and** no bus it switched on | `aRefusedCreateChannelsSetupSwitchesTheBusesItSwitchedOnOffAgain`, log `009`/`018` PASS |
| exhaustion | not applicable: no count, cap or buffer size changed | - |
| reconfiguration / host lifecycle | deactivation only on an unprepared component, only for the last active bus, and the layout re-reported so the next `prepare()` keeps it off; a bus already off reports success; a routed bus is never switched off by `restoreActivation` | code cited in section 2; the VST3 path compiles into `vst3instrument` (log `007`, EXIT=0) |
| audio thread | no new code on it (section 4) | - |
| platform | no Qt-6-only API, no POSIX path handling, no new file, the header change rebuilt `zene`, the three plugin modules and every test that includes it | logs `007`, `014`, `017` EXIT=0 |

The success path of `create_channels` (undo after a *completed* setup that activated a bus) cannot be driven
with this stand-in: its only bus the hook can switch on (`Aux`) is followed by `Locked`, which refuses every
activation, so the command always refuses with the fixture's own layout (that is the case above, and the
existing `oneStepMakesAChannelForEveryUnroutedBusAndOneUndoRemovesThem` documents the same limit). Its undo
and the rollback share `undoCreated`, which the case above drives, so the restore it performs is the same
code.

## 6. Commands and exit codes (this session)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-90.r2/logs/`.

| # | command | exit |
|---|---|---|
| 001 | `cmake --build build --target ControlPluginBusesTest -j4` (the header was being edited in parallel) | 2 - my own mid-build edit; superseded by 004 |
| 002 | `./ControlPluginBusesTest undoOfARoute... aRefusedCreateChannels...` (old binary) | 1 - "Function not found"; superseded by 005 |
| 003 | the 001 build, still with the half-applied header | 2 - `no declaration matches ... route(int,int)`; superseded by 004 |
| 004 | `cmake --build build --target ControlPluginBusesTest -j4` (baseline product + the new tests) | 0 |
| 005 | `./ControlPluginBusesTest undoOfARoute... aRefusedCreateChannels...` (baseline product) | 2 - RED: `'!busIsActive(3)' returned FALSE` |
| 006 | `cmake --build build -j4` | 97 - the build guard refuses full builds ("name a target") |
| 007 | `cmake --build build --target zene ControlPluginBusesTest buses_test_instrument vst3instrument clapinstrument lv2instrument -j4` | 0 - every target that includes the changed headers |
| 008 | `./ControlPluginBusesTest undoOfARoute... aRefusedCreateChannelsSetupSwitchesTheBusesItSwitchedOnOff` | 1 - a mistyped case name ("Function not found"); rerun as 009 |
| 009 | `./ControlPluginBusesTest undoOfARoute... aRefused...OffAgain` | 0 - both new cases PASS |
| 010 | `ctest -R '^(ControlPluginBusesTest\|InstrumentLayersCommandsTest\|Vst3BusMapTest)$'` | 8 - `InstrumentLayersCommandsTest` SEGFAULTs (section 8); the other two PASS |
| 011 | `./InstrumentLayersCommandsTest` | 139 - SEGV in `lilv_plugin_get_name` via `layerJson` -> `Plugin::displayName` |
| 012 | `cmake --build build --target InstrumentLayersCommandsTest InstrumentLatencyPdcTest -j4` | 0 |
| 013 | `ctest -R '^(ControlPluginBusesTest\|InstrumentLayersCommandsTest\|Vst3BusMapTest\|InstrumentLatencyPdcTest)$'` | 8 - the same layers crash; the other three PASS |
| 014 | first reversal: `git diff -- <product files + the stand-in's hook> > logs/fix.patch && git apply -R logs/fix.patch`, then the 007 build | 0 |
| 015 | the two cases against that reversed tree | 2 - RED (pre-split product) |
| 016 | `./InstrumentLayersCommandsTest` against that reversed tree | 139 - the same LV2 crash, so it is not this fix |
| 017 | `git apply logs/fix.patch`, then the 007 build | 0 |
| 018 | the two cases, restored | 0 - GREEN (pre-split product) |
| 019 | `ctest -R '^(ControlPluginBusesTest\|InstrumentRoutingTest\|Vst3BusMapTest\|InstrumentLatencyPdcTest)$'` | 8 - `InstrumentRoutingTest` not built yet |
| 020 | `cmake --build build --target InstrumentRoutingTest -j4` | 0 |
| 021 | the 019 ctest | 0 - 4/4 passed |
| 022 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 1 - `complexity` FAIL: `route` CCN 15; fixed by the split |
| 023 | the 007 build after splitting `route()` into `activeInLayout`/`activate`/`deactivate` | 0 |
| 024 | the 019 ctest after the split | 0 - 4/4 passed |
| 025 | **final reversal**: `git diff -- <product files + the stand-in's hook> > logs/fix.patch && git apply -R logs/fix.patch` (445 lines), then the 007 build | 0 / 0 |
| 026 | `./ControlPluginBusesTest undoOfARoute... aRefused...OffAgain` (final patch reversed) | **2** - RED |
| 027 | `git apply logs/fix.patch`, then the 007 build | 0 / 0 |
| 028 | the 019 ctest, restored | 0 - 4/4 passed |
| 029 | `./ControlPluginBusesTest undoOfARoute... aRefused...OffAgain` (final patch in place) | **0** - GREEN |
| 030 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - every row PASS, `RESULT: PASS` |

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Reverse proof against the FINAL product code, exactly as logged (log `025`): `git diff -- <product files +
the stand-in's host hook> > .../logs/fix.patch && git apply -R .../logs/fix.patch` (EXIT=0), rebuild (EXIT=0),
run -> log `026`, **EXIT=2** with
`'!busIsActive(3)' returned FALSE (the undo restored the route but left the bus it switched on active)`.
Then `git apply .../logs/fix.patch` (EXIT=0), rebuild (log `027`, EXIT=0), run -> log `029`, **EXIT=0**, both
cases PASS (and the family, log `028`, 4/4). An earlier identical pair on the pre-split product is logs
`014`-`018`. The patch deliberately excludes `tests/src/core/ControlPluginBusesTest.cpp` so the same assertions run
in both states; it includes `tests/src/plugins/BusesTestInstrument.cpp` because that stand-in wires the host
hook the baseline model does not declare - without it the reversed tree would not compile, and the case
would prove nothing.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
Both cases drive `ControlRegistry::invoke` synchronously (`route` / `create_channels` / `control.undo` /
`control.redo`) and read `plugin.output_buses` and `InstrumentOutputBuses::routeOf`; no `QTest::qWait`, no
timers, no threads, no injected clock. They passed on every run of the restored tree (`009`, `018`, `021`, `024`, `028`, `029`)
and failed on every run of the reversed one (`005`, `015`, `026`).

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was checked.**
Section 3 lists every caller of `route()` and the `create_channels` sibling; the new parameter defaults to
`nullptr`, the load path is untouched, and CLAP/LV2 (no enable hook) have nothing to restore. The header
change was rebuilt into every target that includes it (log `007`: `zene`, `buses_test_instrument`,
`vst3instrument`, `clapinstrument`, `lv2instrument`, `ControlPluginBusesTest`).

**ASK: No collateral damage: old projects and saved data still load as before, and any limit or check you
added does not hit other callers.**
`saveSettings`/`loadSettings` were not touched: the `<outputbuses>` format is unchanged and a load still
routes (and activates) exactly as before, with no undo step. The new refusals are only VST3 deactivation
preconditions (unprepared component, no later active bus) that no other caller uses, and the route itself
keeps its old refusals. The bus-area suites pass: `ControlPluginBusesTest`, `InstrumentRoutingTest`,
`InstrumentLatencyPdcTest`, `Vst3BusMapTest` (logs `021`, `024`, `028`, each EXIT=0).

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.**
Not applicable: the verdict is FIXED and the RED/GREEN pair above proves it. (Round 1's FALSE-POSITIVE is
withdrawn; its reasoning about the *saved* XML was right but the activation is reported by
`plugin.output_buses`, so it is observable state the command changes.)

**ASK: sibling commands in the changed command files - confirm each is consistent with the fix.**
`src/core/ControlCommandsPluginBuses.cpp` registers three commands. `plugin.output_buses` is read-only and
unchanged. `plugin.output_bus_route` and `plugin.output_buses_create_channels` are the two that route buses;
both now restore the activation, and no other command in the file touches `InstrumentOutputBuses`. The check
also lists `modulator.*` and `rack.*` because the OTHER file it matched,
`src/core/ControlReversibilityTableClapInstrument.cpp`, holds their A16 rows: in that file I changed only the
`plugin.output_bus_route` and `plugin.output_buses_create_channels` mechanism texts, so every `modulator.*`
and `rack.*` row, and every handler behind it (`ControlCommandsModulation.cpp`,
`ControlCommandsRackLayers.cpp`), is byte-for-byte unchanged and unaffected. `rack.layer_add` is exercised by
`InstrumentLayersCommandsTest`, whose pre-existing LV2 crash is recorded in section 8.

## Other findings

- **`InstrumentLayersCommandsTest` crashes in an LV2 display-name path, before and after this fix.** It
  SEGFAULTs in `overlappingClipNotesKeepTheirOwnBaseNoteOffRouting` ->
  `rack.layer_add` -> `layersState` -> `layerJson` -> `Plugin::displayName()` ->
  `Lv2SubPluginFeatures::displayName()` -> `lilv_plugin_get_name(nullptr)`
  (`src/core/ControlCommandsRackLayers.cpp:69`). It reproduces identically with the product patch reversed
  (log `016`, EXIT=139, the same frame), so it is not caused by this change and I did not touch it. The
  bus-area suites above are green.
- The `plugin.output_buses_create_channels` transaction payload now names the activation restore; the
  command *descriptions* are untouched on purpose (they are in
  `tools/mcp-zene-control/zene_control/commands_snapshot.json`, the canary).
