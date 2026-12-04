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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (`git apply -R L/fix.patch`, exit 0) → rebuilt (`build-03-reverted.log`, exit 0) → the two cases exit **2**
  with the pre-fix strings (`test-04-red-reverted.log`). Restored (`git apply L/fix.patch`, exit 0) → rebuilt
  (`build-04-reapplied.log`, exit 0) → the same command exits **0**, `Totals: 4 passed, 0 failed`
  (`test-05-green-restored.log`). The first RED run, before any fix, exits 8 for the same assertions
  (`test-01-red.log`).
- **The test is deterministic.** It uses fixed positions (one created channel, `rack.add_chain` returns 1, the
  same effect at index 0 on both chains), no sleeps, no wall-clock, no timers and no threads. It reads
  `QLabel::toolTip()` synchronously after `DevicePanel::rebuild()` + one `processEvents()`, exactly as the
  neighbouring panel tests do. The only timing code is in the screenshot driver, which is not the test.
- **The fix is at the cause and complete.** `targetTip` is the only builder of a target line's text, and
  `DevicePanel::addModulators` (`src/gui/shell/DevicePanel.cpp:353`) is its only construction site. The fields
  it now reads are the ones `modulationRouteJson` publishes (`ControlModulationSupport.cpp:232-238`). The
  sibling display of the same address, `RackMenu::unbindTargetText` (`src/gui/RackMenu.cpp:273-280`), already
  names the chain and now agrees in substance; `ModulatorPanel`'s target table is a separate widget and is
  listed under Other findings rather than changed here.
- **No collateral damage.** Only a `QLabel` tooltip string changed: no save format, no command, no schema, no
  limit or check. The whole `DevicePanelTest` family passes (`test-03-green-family.log`, exit 0; the same run
  before this fix was 38 passed / 2 failed, so the 38 other entries — the 36 pre-existing cases plus
  `initTestCase`/`cleanupTestCase` — still pass) and `ModulatorPanelTest` passes
  (`test-06-sibling-family.log`). Old projects are untouched by construction.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED.
- **Other criteria in the brief:** realtime — no audio-path file changed and nothing new runs per period;
  undo — no step added or changed; commands — none added (the `ControlCommandsSnapshot` canary is untouched);
  registration — `src/gui/shell/ModulatorCard.cpp` was already in `tests/fork-sources.txt:2575`, the modified
  test is registered in `tests/upstream-modifications.txt` with a new cluster line, and the file ends with a
  newline; TSan does not run on this box, and nothing here is concurrent.

## Other findings (not fixed here)

- `src/gui/ModulatorPanel.cpp:168`: the Modulators panel's assignments table has Channel/Effect/Parameter
  columns and no chain (or track) column, so the same two-chain collision is still ambiguous there. It is a
  different widget from the finding's card; fixing it would mean a new column and is out of this bug's scope.
- `src/gui/shell/DevicePanel.cpp:345`: `addModulators` matches a route's `channel` against the drawn target
  only. A track route's channel is empty (`ControlCommandsModulatorVoices.cpp:191`), so a modulator driving a
  track's instrument parameter has no card on that track's Device panel at all. The card's tooltip now names
  such a route's track when it is handed one (proven by `theModulatorCardNamesTheTrackItDrives`); the panel's
  filtering is a separate defect and was not changed.
