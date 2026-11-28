IMPLEMENTED

# cluster Q050-265.1: out-of-process VST3 hosting, stage 1

Q050-265.1: IMPLEMENTED

Each VST3 instrument and effect instance can run its audio in a `zene-vst3-client` process of its own, chosen
per instance through the existing `oop.set_mode` command (GUI: the device menu's Hosting submenu, which
dispatches that same command) and saved as the `separateprocess` attribute. A client that dies leaves the
project, the song and the process that owns them alive; the instance goes silent, reports
`separate-process-exited`, and `oop.restart` brings up a fresh client that restores the saved state.

## Acceptance

| # | Criterion | Test (file) | What it proves | Command | Exit |
| --- | --- | --- | --- | --- | --- |
| 1 | Select isolation per VST3 instance in the GUI and through the existing agent commands; a VST3 fixture crash leaves the project and main host process alive | `Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive` (`tests/src/plugins/Vst3IsolationTest.cpp:267`) | A VST3 effect on a real mixer channel is isolated with `oop.set_mode`; audio renders through the client (peak 0.5 = input 1.0 x the fixture's gain 0.5); the fixture's own `process()` then writes through a null pointer IN THE CLIENT; this process, the song, the channel and the effect survive, the dead period renders silence, the next period still renders, the death is counted under the client executable's name and `oop.get_state` answers `client-exited` with pid 0 | `ctest -R Vst3IsolationTest --output-on-failure` | 0 |
| 1 | (same, GUI path) | `Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack` (`tests/src/gui/Vst3IsolationMenuTest.cpp:137`) | The real Hosting submenu is built for a VST3 instance and its `QAction` is TRIGGERED as a user triggers it; the action's `data()` is `oop.set_mode`, the instance comes up isolated in its own process, `oop.get_state` agrees, the status line follows, `Restart its process` (`oop.restart`) brings a new pid, and `control.undo_depth` is unchanged (no undo step) | `ctest -R Vst3IsolationMenuTest --output-on-failure` | 0 |
| 2 | After saving non-default VST3 state and crashing the fixture, explicitly restart it; verify saved state restoration, status and agent read-back | `Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt` (`:362`) | A non-default state chunk (marker 742) is written into the instance's element by `saveSettings`; the fixture crashes; `oop.restart` starts a NEW client; the marker that client publishes - read BEFORE any block is rendered, so it is the client's own restored value and not the host's copy - is 742; `oop.get_state` reports `separate-process`, the new pid, and the restart count; an instance loaded from the saved element comes up isolated with the same state | `ctest -R Vst3IsolationTest --output-on-failure` | 0 |
| 2 | (same, the instrument half of both criteria) | `Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` (`tests/src/plugins/Vst3InstrumentIsolationTest.cpp:226`) | On an InstrumentTrack: `oop.set_mode` isolates it, the client publishes the state's marker 531, the client is SIGKILLed from outside, this process and the track survive, `oop.get_state` says `client-exited` with pid 0 and >=1 recorded crash, `oop.restart` brings a new pid that restores 531, and `separateprocess="1"` + the state chunk round-trip through save and load | `ctest -R Vst3InstrumentIsolationTest --output-on-failure` | 0 |

Build and test commands (worktree, `-j4`, unpiped; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/Q050-265.1.r2/logs`):

```
cmake --build build --target vst3effect vst3instrument zene-vst3-client vst3-isolation-probe \
    Vst3IsolationTest Vst3IsolationMenuTest Vst3InstrumentIsolationTest OutOfProcessHostTest \
    Vst3EffectIntegrationTest Vst3InstrumentIntegrationTest -- -j4
                                                                             -> EXIT=0  (build-10.log)
ctest -R "OutOfProcessHostTest|Vst3InstrumentIntegrationTest|Vst3EffectIntegrationTest|\
Vst3IsolationTest|Vst3IsolationMenuTest|Vst3InstrumentIsolationTest|\
ControlCommandsSnapshot|ReversibilityContractTest" --output-on-failure
                                                                             -> EXIT=0, 8/8 (test-5-green.log)
```

## RED evidence

1. Feature switch reverted - only `src/core/OutOfProcessHosting.cpp` back to its pre-change file (the two VST3
   families answer `refused-no-client`); nothing else touched. Build `EXIT=0` (`build-8-red1.log`), ctest
   `EXIT=8` (`test-3-red1.log`): all three new tests fail - `oop.set_mode: VST3 (ch-3/fx-4) cannot run
   in a separate process in this build`, the menu action isolates nothing (`effect->isolated()` false), and the
   instrument's `oop.set_mode` refuses the same way.
2. State restore removed - only the `loadState()` call in the client (`plugins/Vst3Effect/client/Vst3HostClient.cpp`)
   put behind `false &&`, so a fresh client starts with defaults. Build `EXIT=0` (`build-9-red2.log`), ctest
   `EXIT=8` (`test-4-red2.log`): `aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt` fails on
   `republished` (client reports marker 0, not 742) and `Vst3InstrumentIsolationTest` fails on marker 0 vs 531.
3. Restored to the committed files: build `EXIT=0` (`build-10.log`), the 8-test affected surface `EXIT=0`
   (`test-5-green.log`).

## What a reviewer should look at first

- `plugins/Vst3Effect/Vst3ClientHost.{h,cpp}` - the host side: `QProcess`, the segments, and the audio-thread
  `process()` (no allocation, no lock, no wait, no I/O; see the class comment and `## Round 3 (review r2: the transport could silence an instance for good, and an isolated instrument lost its own notes)

Both findings reproduced, both fixed, and the diagnostic checkpoint carried out in full.

**1. The late client.** `m_period` counted audio CALLS. A client two periods behind made the host drop a
period - but the counter advanced anyway, and `request` was never published again, so `ready` could not
reach the counter and every later call was a drop. The publication sequence is now the clock
(`include/Vst3ClientLink.h`, protocol 2): one acquire load of `ready` per call delivers the newest finished
period once (`deliverNewest`) and publishes `request + 1` only when its slot is free (`slotFree`: the client
has finished the period that occupied it two publications ago). A call that cannot publish changes neither
counter and counts an overrun, so the sequence stays gap-free and a late client recovers by itself.

**2. The isolated instrument's own notes.** The in-process branch forwarded them, the isolated one had
nothing to forward. Protocol 2 adds `outputEventCount`/`outputEvents` to the slot and
`outputEventsDropped` to the block header; the client copies its plug-in's output list after `process()`
and before publishing `ready`; `ClientHost::takeOutputEvents()` hands a delivered period's events over
exactly once; `Vst3Instrument::forwardIsolatedOutputEvents()` forwards them through the same `forwardEvent()`
(same port, same `TimePos::fromFrames` offset mapping) as the in-process path.

**3. The export barrier.** `ClientHost` is an `offlinerender::Participant`; `ProjectRenderer::run` already
calls `offlinerender::waitForAll()` between periods, so an export waits for the client there (never inside a
render period) instead of writing the silence of an unanswered period.

**Seams and fixtures.** `openForTest()`/`linkForTest()`/`slotForTest()`/`floatsForTest()` (LMMS_TESTING
only) drive the shipped `process()` with no process at all; the isolation probe has a one-shot `Stall`
parameter (250 ms in one `process()`); the instrument fixture has `VST3_TEST_INSTRUMENT_EMIT`, which writes
one note-on into its own output list at offset 7 in every block.

| What | Command | Exit | Log |
| --- | --- | --- | --- |
| Build (all VST3 targets + `zene`) | `cmake --build build --target zene Vst3IsolationTest Vst3IsolationMenuTest Vst3InstrumentIntegrationTest Vst3InstrumentIsolationTest Vst3EffectIntegrationTest OutOfProcessHostTest OutOfProcessHostClientLoopTest vst3effect vst3instrument vst3-isolation-probe vst3-test-instrument zene-vst3-client -- -j4` | 0 | `build-18-green6.log` |
| 9 tests: the three isolation tests, the two integration tests, the two out-of-process tests, `ControlCommandsSnapshot`, `ReversibilityContractTest` | `ctest -R '^Vst3IsolationTest$|^Vst3IsolationMenuTest$|^Vst3InstrumentIsolationTest$|^Vst3InstrumentIntegrationTest$|^Vst3EffectIntegrationTest$|^OutOfProcessHostTest$|^OutOfProcessHostClientLoopTest$|^ControlCommandsSnapshot$|^ReversibilityContractTest$' --output-on-failure` | 0 (100% of 9) | `test-17-green.log` |
| RED-1: `slotFree()` made to return true always (the old clock) | same build target `Vst3IsolationTest`, then `ctest -R '^Vst3IsolationTest$'` | 8 (fails at `Vst3IsolationTest.cpp:552`: `request` was 5, expected 2) | `build-6-redA.log`, `test-5-redA.log` |
| RED-2: `waitUntilCaughtUp()` made a no-op (the pre-barrier behaviour) | same, then `ctest -R '^Vst3IsolationTest$'` | 8 (`anExportWaitsForTheClientBetweenPeriods`: "the barrier waited 0 ms") | `build-7-redB.log`, `test-6-redB.log` |
| RED-3: the client's `publishOutputEvents()` behind `if (false)` (the pre-fix client) | `cmake --build build --target zene-vst3-client Vst3InstrumentIntegrationTest`, then `ctest -R '^Vst3InstrumentIntegrationTest$'` | 8 (`testAnIsolatedInstrumentForwardsItsOutputNotes`: "the isolated instance forwarded nothing of the 8 events the same plug-in produced in process") | `build-14-redC4.log`, `test-13-redC4.log` |
| Restored, green again | the build and ctest rows above | 0 / 0 | `build-18-green6.log`, `test-17-green.log` |

One intermediate red run is worth recording honestly: the first version of the MIDI test counted events
offered to the port without waiting for the client, so it measured the pipeline's warm-up and both counts
were 2 (`test-10-green.log` had it failing after the fix; `build-12-probe.log`, `test-11-probe.log` are the
diagnostic that showed the in-process path offered 10 against 2 when the fixture generated nothing). The
test now waits for the client between periods with `offlinerender::waitForAll()`, exactly as an export does.

## Self-check`).
- `include/Vst3ClientLink.h` - the transport layout: two slots, `request`/`ready` acquire/release, a POD
  `InitHeader` carrying geometry, parameter ids and the state chunk.
- `plugins/Vst3Effect/client/Vst3HostClient.cpp` - the client executable: load, prepare, restore the chunk,
  publish the values it ended up with, then answer periods.
- `plugins/Vst3Effect/Vst3Effect.cpp:159-232,367-430` and
  `plugins/Vst3Instrument/Vst3InstrumentIsolation.cpp` + `plugins/Vst3Instrument/Vst3Instrument.cpp:411-497` -
  the per-instance branch behind a `m_isolated` flag.
- `plugins/Vst3Effect/CMakeLists.txt` (`LMMS_VST3_EFFECT_SOURCES`) - the fix that makes the shipped module
  loadable (see the Defect note below).

**Defect found and fixed while proving it.** `Vst3Effect` owns a `vst3::ClientHost`, but the module's source
list did not carry `Vst3ClientHost.cpp`, so `libvst3effect.so` shipped with undefined
`lmms::vst3::ClientHost::...` symbols - a module that cannot be dlopened at all, i.e. the product could not
have loaded a VST3 effect. `Vst3InstrumentIntegrationTest`'s editor case (which dlopens the module) failed with
`symbol lookup error: libvst3effect.so: undefined symbol: _ZN4lmms4vst310ClientHostC1Ev` until it was added;
`nm -D build/plugins/libvst3effect.so` now reports 0 undefined `ClientHost` symbols, and that test passes
(`test-5-green.log`).

## Format changes

One attribute on existing elements, written only when the instance is isolated: `separateprocess="1"` on
`<vst3effect>` / `<vst3instrument>`, beside the state chunk. Absent means in-process, so every project saved
before this unit loads and renders exactly as before (the isolated branch is not entered). No command id,
schema or reversibility class changed: `ControlCommandsSnapshot` passes (`test-9-contract.log`).

## Known limits

- One period of pipeline latency, reported through the plug-in latency path (`reportLatency()`), so a chain is
  delay compensated; it is still one period more than in-process.
- No auto-restart; after `maxCrashesPerClient()` (3) deaths of the same client executable the mode is refused
  until `oop.reset_crashes`. The accounting is keyed by the executable, so three different instances count
  against the same bound.
- The host keeps an in-process copy of every isolated plug-in for the editor, parameter list and state chunks.
  A plug-in that changes a value on its own (a meter, a mode switch) shows it in its editor; it is not pushed
  back into LMMS' knobs.
- The instrument crash proof is a SIGKILL of the client from outside: the only in-tree fixture that crashes by
  itself is an effect. The event the host reacts to - its client process is gone - is the same one.
- Local TSan does not run on this box; the thread argument for the transport is reasoned (see Self-check) and
  the atomic protocol is documented at the layout.
- Unrelated to this unit: `ControlHeadlessProjectOpen` (a control-socket test, not one of the eight this unit
  runs) fails on this box because its fixture premise no longer holds - the tutorial project now loads with
  `error_count: 0` and the script's own guard raises "the fixture no longer carries an error and this test
  would prove nothing" (`logs/headless-open.log`, ctest `EXIT=8`). It touches no VST3 code and this unit did
  not change it; it is recorded here rather than fixed, because its fix belongs to whoever owns that fixture.

## Round 2 (review r1: six skips, six CCN regressions)

The r1 external check (`kads_submit_extra`) found two families of problem. Both are fixed in
`7a7556e091`, with one follow-up split in `33e52b95ff` (`copyInputPlane` out of `publishInputs`, so the
"Now" column below lists it separately), and both fixes are covered by the runs above.

**1. The six `QSKIP`s are gone.** `Vst3IsolationTest`, `Vst3IsolationMenuTest` and
`Vst3InstrumentIsolationTest` each skipped when the fixture bundle or the client executable was missing. A
skip is a weakened check, and here it was also a false one: the fixture and the client are `add_dependencies`
of all three test targets, so a build without them is broken, not a configuration. Each of the six is a
`QVERIFY2` now:

```
$ ctest -R "Vst3IsolationTest|Vst3IsolationMenuTest|Vst3InstrumentIsolationTest" --output-on-failure
-> EXIT=0, 3/3 passed                    (test-1.log, re-run in test-5-green.log)
$ python3 - <<'EOF'   # no skip left in any of the three
  counts QSKIP / QVERIFY2 per file    -> QSKIP=0 in all three (skip-check.log); 25 / 12 / 21 QVERIFY2
EOF
```

and the same three binaries failed rather than skipped in both RED runs (`test-3-red1.log`,
`test-4-red2.log`) - a skip could not have reported those.

**2. The six functions over CCN 10 are split**, along seams that were already there; no baseline was
re-anchored and no gate was touched. Function by function, with the local estimate (lizard is not installed
in this session; the external check is the authority):

| Was (CCN) | Now |
| --- | --- |
| `vst3::clientMain` (30) | `clientMain` (3) + `bringUp`, `attachSegments`, `linkProblem`, `stateSegmentProblem`, `preparePlugin`, `parametersDiffer`, `publishParameters`, `pushEvents`, `applyParameterValues`, `bindPlanes`, `servePeriod`, `runServiceLoop`, `reservePeriodStorage` - each 1-6 |
| `vst3::parseOptions` (17) | `parseOptions` (5) + a table of `OptionSetter`s with `applyOption` (3) and `Options::complete()` (6) |
| `vst3::ClientHost::start` (23) | `start` (6) + `startProblem` (4), `geometryProblem` (7), `openSegments` (5), `clientArguments` (1), `waitUntilRunning` (6), `startFailureReason` (3) |
| `vst3::ClientHost::process` (20) | `process` (5) + `clientBehind` (3), `previousPeriodDone` (3), `publishInputs` (6), `copyInputPlane` (3), `copyOutputs` (4) |
| `IsolationProbe::process` (17) | `process` (4) + `carriesAudio` (2), `renderOutputs` (5), `renderBus` (3), `renderChannel` (4), `crashNow` (1) |
| `Vst3Instrument::processImpl` (16) | `processImpl` (6) + `silencePlanes` (2), `processIsolated` (4), `drainPeriodEvents` (3), `snapshotClientParameters` (2) |

The refactor is behaviour-preserving, and the run above proves it: the same three tests pass, the two
integration tests that load the modules pass, and `ControlCommandsSnapshot`/`ReversibilityContractTest` are
unchanged. The RED runs were re-done against the refactored code (`test-3-red1.log`, `test-4-red2.log`), so
the red evidence is for what is committed now, not for the round-1 shape.

## Self-check

**Checks.** `python3 .local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `RESULT: PASS`, exit 0
(`feature-check-3.log`); `python3 .local/share/zene-bunny-fix/qwen/submit_check.py <worktree> Q050-265.1` -
`RESULT: PASS - submit`, exit 0, `PASS  working tree clean` (`submit-check-3.log`);
`python3 tests/scripted/check-namespace` - 0 errors, exit 0 (`check-namespace-4.log`);
`bash tests/file-length-gate.sh --check` - `PASS (check mode: no regressions)`, exit 0 (`file-length-3.log`);
`bash tests/all-sources-reproduce.sh` - `REPRODUCES`, exit 0 (`all-sources-2.log`);
`python3 tests/doc-figures-gate.py` - `RESULT: PASS` (935 ids / 78 groups), exit 0 (`doc-figures-1.log`).

**? Each new test FAILS with your product change reverted, then PASSES restored.**
Round 3, three independent reversions, each rebuilt and run unpiped: RED-1 `slotFree()` always true - ctest
`EXIT=8`, `request` 5 where 2 was expected (`test-5-redA.log`); RED-2 `waitUntilCaughtUp()` a no-op - `EXIT=8`,
"the barrier waited 0 ms" (`test-6-redB.log`); RED-3 the client's `publishOutputEvents()` behind `if (false)`
- `EXIT=8`, "the isolated instance forwarded nothing of the 8 events the same plug-in produced in process"
(`test-13-redC4.log`). Restored, the same commands give build `EXIT=0` and ctest `EXIT=0, 100% of 9`
(`build-18-green6.log`, `test-17-green.log`). The round-2 reversions above still stand for the crash and
state cases.
Reverted the non-test hunk in `src/core/OutOfProcessHosting.cpp` (the family table is what enables the whole
feature): build `EXIT=0` (`build-8-red1.log`), `ctest -R "Vst3IsolationTest|Vst3IsolationMenuTest|Vst3InstrumentIsolationTest"`
`EXIT=8` (`test-3-red1.log`, 0% passed). Second, independent revert (client state restore behind
`false &&`): build `EXIT=0` (`build-9-red2.log`), ctest `EXIT=8` (`test-4-red2.log`), the two state
assertions fail. Restored: build `EXIT=0` (`build-12.log`), ctest `EXIT=0` (`test-8-green.log`, 8/8, 100% passed), both at `33e52b95ff`.

**? Every acceptance criterion is proven by a test you ran yourself.**
Criterion 1: `Vst3IsolationTest::aFixtureCrashLeavesTheHostAndTheProjectAlive` exit 0 and
`Vst3IsolationMenuTest::theHostingMenuIsolatesTheInstanceAndBringsItBack` exit 0 (the GUI path).
Criterion 2: `Vst3IsolationTest::aRestartRestoresTheSavedStateAndTheAgentSurfaceReportsIt` exit 0 and
`Vst3InstrumentIsolationTest::anInstrumentInstanceIsIsolatedToo` exit 0. All four in `test-8-green.log`
(`EXIT=0, 100% tests passed out of 8`), re-run at this round's last commit `33e52b95ff`.

**? Each edit is ONE undo step, and every new or changed command has an honest reversibility class.**
No command was added or changed, so no class changed: `oop.set_mode`/`oop.restart` stay `irreversible`
(their `__transaction` blocks record `mode_before`/`state_before` and name the fallback call),
`oop.get_state`/`oop.list_families` stay `not_mutating`. `ReversibilityContractTest` passes
(`test-9-contract.log`, exit 0) and `ControlCommandsSnapshot` passes (same run), so the A16 table needed no
update. The two GUI actions add no undo step at all, and the menu test asserts it with
`control.undo_depth` before/after (`Vst3IsolationMenuTest.cpp:172-192`).

**? Nothing you added runs on the audio thread and allocates, frees, locks, waits, does I/O or emits a signal.**
Round 3's audio-thread additions are `deliverNewest`/`publishNext`/`noteOverrun`/`takeOutputEvents` in
`ClientHost` and `forwardIsolatedOutputEvents` in the instrument: copies, two relaxed atomic loads/stores per
call, no allocation (the event buffers are sized in `startClient()`/`start()`), no lock, no wait, no I/O, no
signal. `forwardEvent` is the pre-existing in-process call, now shared. The one new wait,
`ClientHost::waitUntilCaughtUp()`, is a `Participant` callback: `ProjectRenderer::run` calls
`offlinerender::waitForAll()` BETWEEN render periods (`src/core/ProjectRenderer.cpp:296,311`), outside
`AudioEngine::renderNextPeriod` and its `RealtimeScope`. The client side (`publishOutputEvents`) runs in the
client process, never in the host's audio thread.
The audio-thread functions are `Vst3Effect::processImpl` (`Vst3Effect.cpp:367`) and
`Vst3Instrument::processImpl` (`Vst3Instrument.cpp:426`) in their `m_isolated` branch, plus
`vst3::ClientHost::process` (`Vst3ClientHost.cpp:455`), the helpers it and `Vst3Instrument::processImpl`
call (`publishInputs`, `copyOutputs`, `clientBehind`, `previousPeriodDone`, `processIsolated`,
`drainPeriodEvents`, `snapshotClientParameters`, `silencePlanes`) and the small accessors it uses
(`isRunning()`, `overruns()`, `latencyFrames()`). Each one copies planes with `memcpy` into memory the
GUI thread published in `start()`, does two relaxed/acquire/release atomic stores/loads on the slot header,
and reads a `std::atomic<bool>`. The pointers are published under a release store of `m_running` and
withdrawn under the same flag, so the audio thread's acquire load orders them; `AudioProcessGate`
(`beginReconfigure()`/`endReconfigure()`) keeps `processImpl` out while a client is started or stopped.
No `new`, no `free`, no `QMutex`, no `wait`, no `QFile`/socket, no signal: `QProcess` and `qWarning` are only
touched from the GUI thread. The per-period MIDI buffer and the parameter vector are sized in
`startClient()` (GUI thread, inside the gate). The flagged lines the checker listed are
`hostingState()`, `hostingProcessId()` and the `qWarning` in `setHostingMode` - none of them is called from
the audio thread: they are the `Q_INVOKABLE` surface `oop.*` and the GUI call. `Vst3Effect.cpp:410` in the
checker's list is the audio-thread call into `ClientHost::process`, described above.

**? Old projects still load and render exactly as before; new data round-trips through save and load.**
Old projects: the attribute is absent, `m_isolated` stays false, `loadSettings` does not call
`setHostingMode`, and `processImpl` takes the unchanged in-process branch; the tests assert the pre-condition
(`QVERIFY(!effect->isolated())`, `hostingState() == "in-process"` for the fresh instance). New data: both
restart cases save through `saveSettings` (asserting `separateprocess="1"` and a state chunk) and load a
SECOND instance through `loadSettings`, which comes up isolated with the same marker (instrument test,
`Vst3IsolationTest.cpp:474-492`), i.e. the round trip through the project writer. `Vst3EffectIntegrationTest`
and `Vst3InstrumentIntegrationTest` (the project-file state tests) pass unchanged (`test-5-green.log`).

**? Completeness: the real user path and the agent path, and the edge cases you tried.**
Round 3's edge cases: a client that misses its deadline and then answers (`aLateClientResumesWhenItCatchesUp`
- three drops, three overruns, recovery, and the request sequence continuing at 4 with no gap); an export
between periods (`anExportWaitsForTheClientBetweenPeriods`); a generated note arriving with its offset
(`takeOutputEvents` returns `frameOffset` 7, and a second call returns 0 - nothing is forwarded twice); a
plug-in that generates no notes (the isolated instance offers the port nothing, so the comparison cannot
pass on the track's own echo); a client that is quiet while the transport waits (`slotFree` false leaves both
counters untouched).
Agent path: `oop.set_mode` -> `oop.get_state` -> kill -> `oop.get_state` (`client-exited`) -> `oop.restart` ->
`oop.get_state` (`separate-process`, new pid, restart count). GUI path: the mixer device menu's Hosting
submenu, triggered, with the status line re-read from a freshly built menu and the undo depth unchanged.
Edge cases tried: a device whose plug-in lacks the invokables (pre-existing typed refusal, still covered by
`OutOfProcessHostTest`), a target with no instrument (`resolveHostedDevice` refusal), a project element with
no `separateprocess` attribute (in-process, proven above), a client that dies while the mode stays chosen
(state `client-exited`, pid 0, next period silent but still successful), a second instance built from the
saved element, and switching back to in-process through the same call the command makes (pid 0,
`in-process`). A crash loop (3 deaths) refuses the mode - that accounting is pre-existing and its tests
(`OutOfProcessHostTest`, `OutOfProcessHostClientLoopTest`) pass with my change (`test-5-green.log`).

**? The GUI test drives the visible control and checks the same registered command ran.**
`Vst3IsolationMenuTest` builds the real `addEffectHostingMenu(&menu, effect)`, reads the action's
`data() == "oop.set_mode"`, calls `QAction::trigger()` (not the handler, not the command), then asserts the
effect is isolated with a pid of its own, that `oop.get_state` reports the same state, and that
`control.undo_depth` is unchanged. The restart action is triggered the same way and assert a new pid. The
menu action's code path is `run("oop.set_mode", ...)` (`src/gui/EffectHostingMenu.cpp:102`), the same registry
call the agent makes.

**? Qt 5.15 / MSVC / macOS < 10.15 portability.**
Round 3 adds no Qt-6-only API: the new host code uses `std::chrono`/`std::this_thread::sleep_for` (the
pattern `CarlaVst2Renderer` already uses), the link header stays Qt-free POD, and no identifier is `small`,
`near`, `far`, `interface`, `min` or `max`. `std::filesystem` is not used, and no POSIX call is added.
`plugins/Vst3Instrument/CMakeLists.txt` now compiles `src/common/SharedMemory.cpp` into the module - the same
file the client target already carries - because the integration test's binary did not export
`SharedMemoryData` and the module's lazy symbol resolution failed on the first client start; MSVC's
`/FORCE:MULTIPLE` for that module is already there and covers the duplicate-definition risk on the import
library side. This box builds Qt 6 only, so a CI-only compile error would not show here.
No Qt-6-only API: the new code uses `QProcess` (`finished`/`errorOccurred` via the `QOverload`-free
`connect(&m_process, &QProcess::finished, ...)` overloads available in 5.15), `QByteArray`, `QJsonObject`,
`QString`, `std::atomic`, `memcpy`. `std::filesystem` is not used. No identifier named `small`, `near`, `far`,
`interface`, `min` or `max`. The one POSIX call is `::kill()` and it lives in the tests behind
`#ifndef Q_OS_WIN` (`signal.h` included under the same guard); product code uses only `QProcess`. The
transport header is plain C++ with `std::atomic`, and a `static_assert` states its counters must be lock
free. Nothing in `include/Vst3ClientLink.h` or the client uses C++23 or GCC-only extensions.

**? Realtime, absolute.** Covered in the item above; the only audio-thread additions are the two `processImpl`
branches and `ClientHost::process`, and none of them allocates, frees, locks, waits, does I/O or emits a Qt
signal.
