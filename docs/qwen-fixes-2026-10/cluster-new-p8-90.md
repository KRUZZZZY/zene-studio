FALSE-POSITIVE

# cluster new-p8-90 - `plugin.output_bus_route` does not restore the bus activation state

**Verdict: FALSE-POSITIVE.** The finding quotes `src/core/ControlReversibilityTableClapInstrument.cpp:75`
(the `plugin.output_bus_route` row of the A16 reversibility table) and reads the limit that the row itself
discloses as a defect. The row is accurate: `control.undo` restores the route - the only state the command
owns, and the only state a project saves - and the bus activation it does not restore is the plug-in's own
one-way fact about its layout, not project state. The track's saved XML is **byte-identical** before the
route and after its undo (section 2, log 007). Nothing under `src/`, `include/` or `plugins/` was changed,
so there is no product change to revert and no regression test to add: this is a claim-only closure and the
QA verdict must rest on the code and contract cited in section 3.

## 1. The code the finding points at

`src/core/ControlReversibilityTableClapInstrument.cpp:75-80` (this branch's line numbers; the finding's
line 75 is the row's first line):

| field | text |
|---|---|
| class | `RC::TrueInverse`, `reversible = true` |
| reason | "a route is one channel id per bus, held by the instrument's InstrumentOutputBuses and saved with the track" |
| mechanism | "action checkpoint: the recorded undo step routes the bus back to the channel it had (or nowhere) through InstrumentOutputBuses::route; a VST3 aux bus the route activated stays active (no audible effect while unrouted)" |

The finding's "what" is that last clause. It has been there since the feature landed:
`git log -S "stays active" -- src/core/ControlReversibilityTableClapInstrument.cpp` names only
`009f591b27` ("0.5.0 catch-up wave 2: hardware I/O, multi-output instruments and layers, ...") - a
deliberate disclosure by the feature's author, with its rationale ("no audible effect while unrouted"),
not something that drifted in later.

## 2. Reproduced: the route is restored, and only what the row names is left

A temporary QtTest slot (never committed; a copy of the file carrying it is
`logs/repro-test-case.cpp.txt`) was added to the existing `tests/src/core/ControlPluginBusesTest.cpp` and
run against the unmodified tree:

| step | assertion | result |
|---|---|---|
| before | `plugin.output_buses`, bus 3 "Aux": `active == false` | PASS |
| route | `plugin.output_bus_route` bus 3 -> a fresh channel: `active == true` | PASS |
| undo | one `control.undo`: `InstrumentOutputBuses::routeOf(3) == -1` | PASS |
| after | `plugin.output_buses`, bus 3: `active == true` - the disclosed residual | PASS |
| after | the track's own `saveSettings` XML equals the XML captured before the route | PASS |

The last row is the decisive one: the *project* state the command wrote is restored exactly. The only
difference after the undo is the plug-in's activation flag, which is what the row says and all that it
says. The finding's "the result is not the original state" is therefore true of the plug-in's layout and
false of the project.

## 3. Why the residual is not a defect

**(a) The row's own scope is the route, and it is the saved state.**
`src/core/ControlReversibilityTableClapInstrument.cpp:76` defines what the command owns: "one channel id
per bus ... saved with the track". `InstrumentOutputBuses::saveSettings`
(`src/core/InstrumentOutputBuses.cpp:215-228`) writes exactly that - `<route bus=.. channel=..>` entries -
and nothing else; `loadSettings` (`:230-244`) re-applies them through `route()`, so a project that saved
without the route reopens with the bus inactive. The activation is never carried by saved data.

**(b) A16's classes classify project state on the undo stack.**
`include/ControlReversibility.h:47-60`: `TrueInverse` is "a live JournallingObject checkpoint ... the
engine's own ProjectJournal replays", including "the action (a recorded undo action that runs when the
stack unwinds) checkpoint"; `NotMutating` is "the command changes no project state". The command uses an
action checkpoint and it restores the route (section 2). The plug-in's activation is neither a
JournallingObject nor saved, so it is outside what the class asserts.

**(c) The activation is a reported fact of the plug-in, not a value the host owns.**
`include/InstrumentOutputBus.h:35-40`: `firstChannel = -1 while the bus is inactive` - the layout is the
plug-in's flat output, and `Vst3BusMapTest::testOutputBusesKeepInactiveOnes`
(`tests/src/plugins/Vst3BusMapTest.cpp:130-141`) pins that an inactive aux bus keeps `-1` until the host
activates it. `plugin.output_buses`'s `active` field reports that layout
(`src/core/ControlCommandsPluginBuses.cpp:96-107`), and the command says so itself: "'active' is false for a
VST3 aux bus the plug-in keeps off until it is routed" (`:138-141`).

**(d) The host contract is one-way by design, so there is no captured value to put back.**
`include/InstrumentOutputBuses.h:73-74`: "Asked to activate bus @a bus; true when the host did (it reports
the new layout itself)"; `route()` calls it only for `channelId >= 0`
(`src/core/InstrumentOutputBuses.cpp:181-192`). There is no deactivate operation anywhere: a
`multi_grep` of `setDisableHook|DisableHook|deactivateOutputBuses|deactivateBus` over `*.cpp`/`*.h`
returns 0 matches, and the only `setEnableHook` callers are `plugins/Vst3Instrument/Vst3Instrument.cpp:120`
and the two test doubles. Activation exists only for VST3: `ClapInstrument.cpp:152`/`:236` and
`Lv2Instrument.cpp:252` set layouts with real channel offsets and set no hook, so those buses are never
"inactive". "Capture and restore the bus activation state" would therefore be a **new host capability**,
not the restoration of a captured value: `HostedPlugin::activateOutputBuses` only runs on an unprepared
component (`plugins/Vst3Effect/Vst3HostReports.cpp:97-100`), so an undo-time deactivation would have to
`release()` + `activateBus(..., false)` + `prepare()` the live instrument - a state reset inside undo - and
VST3's process contract only lets the host skip *trailing* buses
(`plugins/CarlaBase/carla/source/includes/vst3sdk/pluginterfaces/vst/ivstcomponent.h:177-182`) while
buffers are prepared for every bus regardless
(`.../ivstaudioprocessor.h:206-210`). A per-bus activation state cannot be restored in general.

**(e) The table already carries a disclosed limit in a `true_inverse` row.**
`track.add`'s row says "The project-scoped next-id counter is monotonic and is NOT rewound: a re-add gets
a fresh trk-<n>, which is the documented limit of this inverse"
(`src/core/ControlReversibilityTableStructure.cpp:84-86`) and stays `TrueInverse`/`reversible`. A row that
names what its inverse does not reach is the established shape of this table, not a defect in it.

**(f) Nothing audible or persisted changes.**
An unrouted bus plays nowhere: `routedBuffer()` returns `nullptr` for `channelId < 0`
(`src/core/InstrumentOutputBuses.cpp:281-287`) and `deliver()` skips every bus without a prepared block
(`:311-318`). The track's channel counts follow the *main* bus only
(`plugins/Vst3Instrument/Vst3Instrument.cpp:205-216`), and the route is the only value saved - see (a).
This is the row's "no audible effect while unrouted", and it holds.

## 4. What a fix would be, and why it is a design change rather than a defect repair

A real restoration needs, in this order: a deactivate hook on `InstrumentOutputBuses`, a
`HostedPlugin::deactivateOutputBuses` that is legal only for the last active bus, a release/re-prepare of
the live VST3 component inside the undo step, a test double that can turn a bus off, and both
`plugin.output_bus_*` rows rewritten. That changes what undo *does* to a running plug-in, for a state that
is not saved, not journaled and not audible. The contract deliberately declines it, which is why the row
discloses it. I did not make that change; it is recorded here so the decision is visible rather than
silently taken.

## 5. Commands and exit codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-90.r1/logs/`.

| # | command | exit |
|---|---|---|
| 001 | `cmake --build build --target ControlPluginBusesTest -j4` (cwd: worktree; first reproduction slot) | 0 |
| 002 | `ctest -R '^ControlPluginBusesTest$' --output-on-failure` (cwd: `build/tests`) | 0 - 1/1 passed |
| 003 | `./ControlPluginBusesTest reproUndoOfARouteKeepsTheActivatedBusActive` (cwd: `build/tests`) | 0 - PASS |
| 004 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `RESULT: PASS` (the shell did not append its exit line to `004-gates.log`; `013` re-runs the same gates and records `EXIT=0`) |
| 005 | `cmake --build build --target ControlPluginBusesTest -j4` after reverting the slot | 0 |
| 006 | `cmake --build build --target ControlPluginBusesTest -j4` with the saved-XML comparison added | 0 |
| 007 | `./ControlPluginBusesTest reproUndoOfARouteKeepsTheActivatedBusActive` (cwd: `build/tests`) | 0 - PASS |
| 008 | `cmake --build build --target zene ControlPluginBusesTest -j4` (tree reverted, clean binary) | 0 |
| 009 | `ctest -R '^(ControlPluginBusesTest\|InstrumentLayersCommandsTest\|InstrumentLatencyPdcTest\|Vst3BusMapTest\|Vst3ChunkProbeTest)$'` | 8 - ControlPluginBusesTest passed; four are *not built* in this tree (`Not Run`) |
| 010 | `cmake --build build --target InstrumentLayersCommandsTest Vst3BusMapTest -j3` | 0 |
| 011 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-90` (before the report was committed) | 1 - the two expected items: "nothing committed since the base", untracked report; `gates` PASS |
| 012 | `ctest -R '^(ControlPluginBusesTest\|InstrumentLayersCommandsTest\|Vst3BusMapTest)$'` (cwd: `build/tests`) | 0 - 3/3 passed |
| 013 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (after the report commit) | 0 - every row PASS, `RESULT: PASS` |
| 014 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-90` (after the report commit) | 0 - every item PASS, `RESULT: PASS - submit` |

`git status --porcelain` was empty after the reproduction slot was reverted (`git checkout --
tests/src/core/ControlPluginBusesTest.cpp`), and every commit of this job touches only this report.

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
Not applicable, and there is no product change: the verdict is FALSE-POSITIVE and every commit of this job
lists only this report (`git show --stat` on each names `docs/qwen-fixes-2026-10/cluster-new-p8-90.md`). The temporary
reproduction case (logs 003 and 007, EXIT=0) is the *observation*, not a regression test: it asserts the
finding's facts and that the route and the saved XML come back, and it was run on the unmodified tree and
then removed. A test that "fails without the fix" cannot exist while there is no fix to make; inventing
one would pin a behaviour change this report argues against.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.**
The reproduction drove `ControlRegistry::invoke` synchronously (`control.undo` is a stack pop, no timer), and
asserted on the returned JSON, `InstrumentOutputBuses::routeOf()` and the track's own `saveSettings` XML.
No sleeps, no `QTest::qWait`, no threads: logs 003 (0.84 s) and 007 (0.82 s) are the same case on the two
builds of it, and both PASS.

**ASK: The fix is at the cause and complete: every caller and sibling of what you changed was checked.**
Nothing was changed. For the record, the callers of `InstrumentOutputBuses::route()` are
`src/core/ControlCommandsPluginBuses.cpp:196`/:198 (the route command's undo/redo), `:252`
(`createChannelFor`) and `:273` (the create-channels undo), `src/core/InstrumentOutputBuses.cpp:242`
(`loadSettings`) and the tests' `cleanup()`. The sibling `plugin.output_buses_create_channels` activates
buses through the same one-way hook and its undo likewise leaves them active; its row
(`ControlReversibilityTableClapInstrument.cpp:81-85`) is unchanged. CLAP and LV2 instruments set no enable
hook, so they have no activation to restore (section 3(d)).

**ASK: No collateral damage: old projects and saved data still load as before...**
No product, serialization, limit or check was touched. The saved `<outputbuses>` format is read and written
by unchanged code, and section 2 shows the saved XML is identical across route + undo. The bus-area suites
pass on this tree: `ControlPluginBusesTest`, `InstrumentLayersCommandsTest`, `Vst3BusMapTest` (log 012,
EXIT=0).

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.**
`src/core/ControlReversibilityTableClapInstrument.cpp:75-80` (the row, whose `reason` scopes the command to
the saved route and whose `mechanism` discloses the activation limit),
`src/core/InstrumentOutputBuses.cpp:181-192` (the one-way `EnableHook` path: only `channelId >= 0` asks the
host), `:215-244` (`saveSettings`/`loadSettings`: the route is the only persisted state),
`include/InstrumentOutputBuses.h:73-74` (the hook's contract), `include/ControlReversibility.h:47-60` (the
classes are about the undo stack and project state), and
`src/core/ControlReversibilityTableStructure.cpp:84-86` (the established precedent: a `true_inverse` row
that names a limit of its inverse).

## Other findings

- The per-call transaction message for a route (`src/core/ControlCommandsPluginBuses.cpp:201-207`, the
  `transactionPayload` mechanism string) does not repeat the row's activation caveat, so an agent that
  reads only the undo record is not told; the contract row is. Left unchanged here.
- `plugin.output_buses_create_channels` activates buses through the same hook, and its row
  (`src/core/ControlReversibilityTableClapInstrument.cpp:81-85`) names the channels it deletes but not the
  buses it leaves active. Same documentation shape as the row this finding quotes; not changed here.
- In this build tree `InstrumentLatencyPdcTest` and `Vst3ChunkProbeTest` are registered by ctest but not
  built (log 009: `Not Run`, "Unable to find executable"), so they could not be run. Not a regression:
  nothing in this job builds or changes them.
