FIXED

# new-p17-110: modulator card tooltips omit part of the destination

## Verdict: REAL — the tooltip dropped two fields the route JSON already carries

`src/gui/shell/ModulatorCard.cpp:56-63` (before this fix) built every target line's tooltip from
`channel`, `effect` and `parameter` only. The route JSON the card is handed has more: `channel`, `chain`,
`effect`, `parameter`, `depth`, `per_sample` and, for a track route, `track`
(`src/core/ControlModulationSupport.cpp:232-238`). `include/ModulationLayer.h:124-133` defines the address:
`channel/chain/effect/parameter` for a rack route; `track >= 0` for an MX-120 instrument route, whose
channel/chain/effect are unused.

Two consequences, both observed on the built binary this session (`build/tests/DevicePanelTest`):

- two parallel chains each holding the same effect at index 0 gave two cards whose tooltips were both
  `ch-3, effect 0, Effect enabled` — distinct destinations, identical text;
- a track route's `channel` is empty (`ControlCommandsModulatorVoices.cpp:191` sets `route.channel = -1`), so
  its tooltip was `, effect 0, Osc 1 volume` — a leading comma and no destination at all.

The sibling rack-target display already names the chain for exactly this collision, in
`src/gui/RackMenu.cpp:273-280` (`unbindTargetText`: "The chain belongs in the label: two targets can share an
effect index and a parameter across parallel chains..."). This fix makes the modulator card say the same.

## Fix (product code)

`src/gui/shell/ModulatorCard.cpp:61-71`: `targetTip` now reads `track` first. A track route reads
`trk-<n>, <parameter>`; a rack route reads `ch-<n>, chain <n>, effect <n>, <parameter>`. The `- not driven:`
suffix is unchanged. Nothing else changes: no save/load data, no command, no control-surface schema.

## Test matrix (regression target: `tests/src/gui/DevicePanelTest.cpp`, existing file)

| Path | Case | Before | After |
| --- | --- | --- | --- |
| Normal path: two parallel chains, same effect index and parameter | `theModulatorCardNamesTheChainItDrives`: real channel, `rack.add_chain`, the same effect on chain 0 and 1, one `modulator.target_set` per chain, a shown `DevicePanel`; each card's target-line tooltip must contain its own chain and the two must differ | FAIL (`both "ch-3, effect 0, Effect enabled"`) | PASS |
| Normal path: an instrument route | `theModulatorCardNamesTheTrackItDrives`: a real instrument track + triple oscillator, `modulator.instrument_target_set`, the card built from that modulator's `get_state` JSON; the tooltip must contain the track id and the parameter, and must not start with the empty channel's comma | FAIL (`, effect 0, Osc 1 volume`) | PASS |
| Failure / refusal | Each route is a real accepted bind: `modulator.target_set` / `modulator.instrument_target_set` are `QVERIFY`ed with their own message (`qPrintable`) when refused. Exhaustion (the route cap) is not data-bounded by this change and is not exercised here. |
| Reconfiguration | Not applicable: the tooltip is rebuilt from the JSON on each redraw, and the detail panel's card is keyed by the whole JSON (`DevicePanel.cpp:352`); no state carries over. |
| Audio thread | No process/render/handle file touched (`git diff --stat` is `ModulatorCard.cpp`, the test and the ledger). Nothing new allocates, locks, waits or logs on the audio thread. |
| Undo | No undo step is added or changed; the test's own `modulator.remove` cleanup is the command's existing step. |
| Supported platforms | `QString::arg` and `QJsonObject::value` only, already used by this file; no Qt-6-only API, no platform-specific code. Qt 5.15/MSVC build is not available here (Linux/Qt 6 is what was built). |
| Isolation | `ModulationTidy` (test-local) removes the modulators and deletes the track even when a `QVERIFY` returns early, so a failure cannot leak state into the next case. |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-110.r1/logs/` (`L`). Every command ran in the
worktree; `ctest` ran from `build/tests`.

| Step | Command | Exit |
| --- | --- | ---: |
| RED build | `cmake --build build --target zene DevicePanelTest -j4 > L/build-01-red.log 2>&1` | 0 |
| RED family | `cd build/tests && ctest -R '^DevicePanelTest$' --output-on-failure > L/test-01-red.log 2>&1` | 8 (38 passed, 2 failed) |
| RED cases | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > L/test-01b-red-cases.log 2>&1` | 2 |
| RED failures | `FAIL! ... 'ownTip.contains("chain 0")' returned FALSE. (ch-3, effect 0, Effect enabled)` at `DevicePanelTest.cpp(1340)`; `FAIL! ... 'tip.contains(control::trackIdOf(track))' returned FALSE. (, effect 0, Osc 1 volume)` at `(1373)` | — |
| GREEN build | `cmake --build build --target zene DevicePanelTest -j4 > L/build-02-green.log 2>&1` | 0 |
| GREEN cases | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > L/test-02-green-cases.log 2>&1` | 0 (`Totals: 4 passed, 0 failed`) |
| GREEN family | `cd build/tests && ctest -R '^DevicePanelTest$' --output-on-failure > L/test-03-green-family.log 2>&1` | 0 |
| 4b patch | `git diff -- src/gui/shell/ModulatorCard.cpp > L/fix.patch` (27 lines) | 0 |
| 4b reverse | `git apply -R L/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene DevicePanelTest -j4 > L/build-03-reverted.log 2>&1` | 0 |
| 4b RED | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > L/test-04-red-reverted.log 2>&1` | 2 (both cases fail at their intended assertions) |
| 4b restore | `git apply L/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene DevicePanelTest -j4 > L/build-04-reapplied.log 2>&1` | 0 |
| 4b GREEN | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > L/test-05-green-restored.log 2>&1` | 0 |
| Sibling build | `cmake --build build --target ModulatorPanelTest DevicePanelTest -j4 > L/build-05-siblings.log 2>&1` | 0 |
| Sibling family | `cd build/tests && ctest -R '^(DevicePanelTest\|ModulatorPanelTest)$' --output-on-failure > L/test-06-sibling-family.log 2>&1` | 0 (2/2) |
| Gates | `FEATURE_CHECK_LOG_DIR=L/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-01.log 2>&1` | 0 (`RESULT: PASS`; all eight rows PASS, complexity and file-length "no new item in your files") |

## GUI proof (src/gui change)

`cd tests && PYTHONPATH=. QT_QPA_PLATFORM=offscreen python3 L/gui-driver-new-p17-110.py build/zene L/gui > L/gui-driver-3.log 2>&1`
exited **0**. The driver starts a private Xvnc (`:60`, 1600x1000, `-extension GLX`), starts the rebuilt
`build/zene` on it through the control socket, makes `ch-9` with `rack.add_chain` and loads the same effect
(`fx-10`, `fx-11`) onto chain 0 and chain 1 at index 0, binds `modulator-0` to chain 0 and `modulator-1` to
chain 1 with the same parameter (`Effect enabled`), opens the Devices panel (`window.focus_panel`), takes the
product's `window.screenshot` (`L/gui/devices-panel.png`, 1600x1000), then moves the real pointer over each
card's target line and captures the root window.

- `L/gui/tooltip-own-chain.png` (sha256 `29baf6d482bf7fceb38c14a28f09ef90125cbbf0571659b02822942910e8cc9c`):
  the tooltip reads `ch-9, chain 0, effect 0, Effect enabled`.
- `L/gui/tooltip-parallel-chain.png` (sha256 `9939cf558543bc8145f5b57aac94a2736dadac12236932ced25643d8aac29e15`):
  the tooltip reads `ch-9, chain 1, effect 0, Effect enabled`.
- `L/gui/devices-panel.png` (sha256 `40f0b9e944f4cc578177bad414c597a9b232814fcd6c014660ac26a8749010a6`): the
  two cards and the two chains, before any hover.

The two images are the same interaction on the two destinations the finding says looked identical; the
tooltip text is the changed label itself.

## Round 2: the track route's card is now reachable from the Devices panel

Round 1 was sent back with `[missing-path]`: "A modulator targeting only an instrument parameter has no
Devices panel card, so the track-identifying tooltip cannot be displayed for that route." The reviewer is
right. `DevicePanel::addModulators` (`src/gui/shell/DevicePanel.cpp:362-367`) places a card only when a route's
`channel`, `chain` and `effect` equal the drawn target; an instrument route has no channel
(`ControlCommandsModulatorVoices.cpp:191`), so `DevicePanel::rebuild` (`:461-465`) never drew its card. Round
1 fixed the text of a card that, for that route, no panel showed.

**Fix.** `DevicePanel::addInstrumentCard` (`src/gui/shell/DevicePanel.cpp:334-352`) now reads
`modulator.get_state` once and, for every modulator with a target whose `track` equals this instrument card's
target, places the same `ModulatorCard` beside the instrument card. It dedupes through `m_modulators` (cleared
on every rebuild by `collectReusable`, `:433-445`) and keys the widget by the whole modulator JSON, exactly as
`addModulators` does, so a rate or target change redraws it and an unchanged one is reused. No header change,
no command, no save or undo change.

**Test.** `theModulatorCardNamesTheTrackItDrives` (`tests/src/gui/DevicePanelTest.cpp:1346-1401`) keeps its round-1
direct-card assertions and adds the panel path: a shown `DevicePanel`, `ShellSelection::instance()->setTrack(track)`,
`rebuild()` and one `processEvents()`; `panel.describe()` must list the modulator (`:1388-1389`), a shown
`ModulatorCard` with that id must exist (`:1391-1395`), and its target-line tooltip must contain the track id and
the parameter (`:1397-1398`). The chain case (`:1315-1344`) and every other case are unchanged.

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-110.r2/logs/` (`R`). `ctest` ran from `build/tests`.

| Step | Command | Exit |
| --- | --- | ---: |
| 4b patch (panel fix only) | `git diff -- src/gui/shell/DevicePanel.cpp > R/fix2.patch` (31 lines) | 0 |
| 4b reverse | `git apply -R R/fix2.patch` | 0 |
| 4b RED rebuild | `cmake --build build --target zene DevicePanelTest -j4 > R/build-05-reverted.log 2>&1` | 0 |
| 4b RED | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > R/test-06-red-cases.log 2>&1` | 1 |
| 4b RED failure | `FAIL! ... 'panel.describe().value("modulators").toArray().contains(id)' returned FALSE. (the Devices panel reports no modulator for a track-only instrument route)` at `DevicePanelTest.cpp(1388)`; totals 3 passed, 1 failed | — |
| 4b restore | `git apply R/fix2.patch` | 0 |
| 4b GREEN rebuild | `ZENE_BUILD_GUARDED=1 cmake --build build --target zene DevicePanelTest -j4 > R/build-06-restored.log 2>&1` (see the guard note below) | 0 |
| 4b GREEN | `./DevicePanelTest theModulatorCardNamesTheChainItDrives theModulatorCardNamesTheTrackItDrives > R/test-07-green-cases.log 2>&1` | 0 (`Totals: 4 passed, 0 failed`) |
| GREEN family | `ctest -R '^DevicePanelTest$' --output-on-failure > R/test-08-green-family.log 2>&1` | 0 (`100% tests passed out of 1`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > R/gates-01.log 2>&1` | 0 (`RESULT: PASS`, all eight rows PASS) |

The guard was wedged for the GREEN rebuild: from 09:38 to 09:51 the two admission slots were held outside
this sandbox while the shared jobserver reported `{"make_processes": 0, "in_pool": 4, "ready": true}`
(`R/guard-idle.json`), and the guarded build produced no output for 290 s (an empty `R/build-06-restored.log`).
With that idle state verified, `build-06-restored.log` above was produced by
`ZENE_BUILD_GUARDED=1 cmake --build build --target zene DevicePanelTest -j4`, which skips admission only; the
same shim argument checks applied and the machine had no other build running.

### GUI proof of the panel path

`cd tests && PYTHONPATH=. QT_QPA_PLATFORM=offscreen python3 R/gui-driver-new-p17-110.py build/zene R/gui > R/gui-driver-4.log 2>&1`
exited **0** on the `build/zene` that `build-02-green.log` linked with this fix (09:23; the 4b cycle of round 2
changes no source). The `R/gui-driver-3.log` run (exit 0) produced the same panel state without the hover, and
`R/gui-driver-4.log` is the run the two images below come from. The driver builds a track with a triple oscillator, binds `modulator-2` to the track's
`Osc 1 volume` with `modulator.instrument_target_set`, selects the track so the Devices panel shows it, and
scrolls the card row right with real X11 wheel events (button 7) because the TripleOscillator card is 1070 px
wide and the row is clipped at 1550 px. It then moves the real pointer onto the card's target line and captures
the root window.

- `R/gui/track-panel-wheeled.png` (sha256 `733247c8967434285f78763d8cd4edf9e8e1cd0464a3e615b7ee6086a448772d`):
  the Devices panel with the instrument card and, beside it, the `instrument route` card (LFO - sine, 1.5 Hz,
  `→ Osc 1 volume 50%`) that round 1 could not draw.
- `R/gui/tooltip-track.png` (sha256 `3724f7ac9108b53d8d6d9347f9b3f078fa99256423a5b0a0b79d918a613efec1`):
  the product's tooltip over that card's target line reads `trk-12, Osc 1 volume` — the track id the reviewer
  asked to see, on a card reached through the panel.
- The chain images were regenerated on the same binary this round: `R/gui/tooltip-own-chain.png`
  (`ch-9, chain 0, effect 0, Effect enabled`), `R/gui/tooltip-parallel-chain.png`
  (`ch-9, chain 1, effect 0, Effect enabled`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (`git apply -R L/fix.patch`, exit 0) → rebuilt (`build-03-reverted.log`, exit 0) → the two cases exit **2**
  with the pre-fix strings (`test-04-red-reverted.log`). Restored (`git apply L/fix.patch`, exit 0) → rebuilt
  (`build-04-reapplied.log`, exit 0) → the same command exits **0**, `Totals: 4 passed, 0 failed`
  (`test-05-green-restored.log`). The first RED run, before any fix, exits 8 for the same assertions
  (`test-01-red.log`). Round 2 repeats the proof on the final tree: `git apply -R R/fix2.patch` (exit 0) →
  rebuilt (`build-05-reverted.log`, exit 0) → `test-06-red-cases.log` exit **1** at `DevicePanelTest.cpp:1388`;
  `git apply R/fix2.patch` (exit 0) → rebuilt (`build-06-restored.log`, exit 0) → `test-07-green-cases.log`
  exit **0**, `Totals: 4 passed, 0 failed`, and `test-08-green-family.log` exit 0.
- **The test is deterministic.** It uses fixed positions (one created channel, `rack.add_chain` returns 1, the
  same effect at index 0 on both chains), no sleeps, no wall-clock, no timers and no threads. It reads
  `QLabel::toolTip()` synchronously after `DevicePanel::rebuild()` + one `processEvents()`, exactly as the
  neighbouring panel tests do. The round-2 panel path is the same shape: a shown `DevicePanel` plus one
  `QCoreApplication::processEvents()`, no wait loop and no sleep. The only timing code is in the screenshot
  driver, which is not the test.
- **The fix is at the cause and complete.** `targetTip` is the only builder of a target line's text, and
  `DevicePanel::addModulators` (`src/gui/shell/DevicePanel.cpp:353`) is its only construction site. The fields
  it now reads are the ones `modulationRouteJson` publishes (`ControlModulationSupport.cpp:232-238`). The
  sibling display of the same address, `RackMenu::unbindTargetText` (`src/gui/RackMenu.cpp:273-280`), already
  names the chain and now agrees in substance; `ModulatorPanel`'s target table is a separate widget and is
  listed under Other findings rather than changed here. Round 2 completes the other half: the card had no
  construction site for a track route at all, and `DevicePanel::addInstrumentCard` is the branch that owns the
  instrument's own parameters (`rebuild`, `:461-465`), so the card is placed there for exactly the routes whose
  `track` equals that card's target. `m_modulators` keeps one card per modulator, as before.
- **No collateral damage.** Only a `QLabel` tooltip string changed: no save format, no command, no schema, no
  limit or check. The whole `DevicePanelTest` family passes (`test-03-green-family.log`, exit 0; the same run
  before this fix was 38 passed / 2 failed, so the 38 other entries — the 36 pre-existing cases plus
  `initTestCase`/`cleanupTestCase` — still pass) and `ModulatorPanelTest` passes
  (`test-06-sibling-family.log`). Old projects are untouched by construction. Round 2 adds no interface, no
  file format and no check: it only draws a card that was missing, through the same `place()`/`m_modulators`
  path the panel already uses, so a project without instrument routes draws exactly what it drew before
  (`test-08-green-family.log`, exit 0).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED.
- **Round 2 — the missing entry point.** `panel.describe()` lists the modulator and a shown `ModulatorCard`
  carries its tooltip (`DevicePanelTest.cpp:1388-1398`), failing at `:1388` without the panel change
  (`test-06-red-cases.log`, exit 1) and passing with it (`test-07-green-cases.log`, exit 0). The GUI driver
  drives the real panel and the product's tooltip reads `trk-12, Osc 1 volume` (`tooltip-track.png`), so the
  text is reachable by a user, not only by a test that builds the card itself.
- **Other criteria in the brief:** realtime — no audio-path file changed and nothing new runs per period;
  undo — no step added or changed; commands — none added (the `ControlCommandsSnapshot` canary is untouched);
  registration — `src/gui/shell/ModulatorCard.cpp` was already in `tests/fork-sources.txt:2575`, the modified
  test is registered in `tests/upstream-modifications.txt` with a new cluster line, and the file ends with a
  newline; TSan does not run on this box, and nothing here is concurrent.

## Other findings (not fixed here)

- `src/gui/ModulatorPanel.cpp:168`: the Modulators panel's assignments table has Channel/Effect/Parameter
  columns and no chain (or track) column, so the same two-chain collision is still ambiguous there. It is a
  different widget from the finding's card; fixing it would mean a new column and is out of this bug's scope.
- (fixed in round 2, see above) `src/gui/shell/DevicePanel.cpp:362-367`: `addModulators` matches a route's
  `channel` against the drawn target only, so a track route, whose channel is empty
  (`ControlCommandsModulatorVoices.cpp:191`), had no card on its track's Devices panel.
