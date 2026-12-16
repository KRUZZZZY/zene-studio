FALSE-POSITIVE

# cluster new-p23-50-port - ControlModulationSupport does not range-check chain/effect indices in modulationRouteFromArgs

Finding: `src/core/ControlModulationSupport.cpp:353` (historical) - "route.chain and
route.effect are cast from double with no bounds check, so negative or out-of-range
indices can be stored in a route and only fail later as 'unresolved' instead of being
refused at entry."

Round 2 note: round 1 (`a7b98fa1e5`/`1234f3d25c`) treated this as REAL and changed the
parse, the schema and `refusedRoute`. That product and test change is reverted here:
`src`/`include` are byte-identical to the port base `be86a89e2f`
(`git diff --cached be86a89e2f -- src include` - empty, EXIT 0, this session). This is the
faithful port of `da36797c1a`+`27b47e1ad6` (cluster new-p23-50) adapted to that base:
the `addressWith` helper and `targetSetRefusesAddressOutsideTheRack` verbatim, and this
report with line references recomputed for `be86a89e2f`. No `src/` or `include/` change.

## Verdict

The parse does cast without a local range check (`src/core/ControlModulationSupport.cpp:354-355`,
line numbers moved from 353), but nothing can store such an address. The one caller
resolves the target through the rack's own index check BEFORE it edits the layer and
returns a typed `InvalidArgs` refusal when the address names no chain or no effect, so
no route reaches `ModulationLayer::insertRoute`. The described symptom - a stored route
that only fails later as "unresolved" - does not occur.

## Evidence (code read this session)

- `src/core/ControlModulationSupport.cpp:354-355` - `route.chain` / `route.effect` are
  `static_cast<int>(...toDouble())` with no local bounds check. This is exactly what the
  finding quotes, and it is only the parse: the value is a candidate address, not a
  stored one.
- `src/core/ControlCommandsModulatorRoutes.cpp:250-252` - the ONLY caller of
  `modulationRouteFromArgs` (searched the tree: the declaration in
  `include/ControlModulationSupport.h:68`, this call, and a comment mention; no other
  call site). It parses, then `refusedRoute(layer, route)`, and returns
  `if (!refused.ok) { return refused; }` before any edit.
- `src/core/ControlCommandsModulatorRoutes.cpp:199-206` - the refusal, with the intended
  contract in its own comment: "Refused at BIND time, like rack.macro_target_add: a stored
  route that names nothing would only ever fail at apply time, silently." It returns
  `ControlErrorKind::InvalidArgs` when `modulationTargetModel(route, &why) == nullptr`
  (the check itself is at `:202`).
- `src/core/ControlModulationSupport.cpp:131-165` - `modulationTargetModel` copies
  `chain`/`effect` into a `RackMacroTarget` (`:159-162`) and resolves it via
  `rackMacroTargetModel` (`:164`).
- `src/core/RackMacros.cpp:48-83` - `effectOfTarget`, "the one place that knows the rack's
  shape": refuses `chain < 0` ("chain %1 is not a chain index", `:50-54`),
  `chain >= rack.chainCount()` ("the rack has no chain %1 (it has %2)", `:55-61`),
  `effect < 0` ("effect %1 is not an effect index", `:69-73`) and
  `effect >= chain->effects().size()` ("chain %1 has no effect %2 (it has %3)", `:74-81`).
  The finding's "or at least reject negatives" is therefore already the behaviour.
- Sibling paths agree: `rack.macro_target_add` uses the same
  `rackMacroTargetModel` guard (`src/core/ControlCommandsRackMacros.cpp:305-312`), and
  the instrument route builder sets `channel = -1` and leaves `chain`/`effect` at 0 because
  `modulationTargetModel` takes the `route.track >= 0` branch for it
  (`src/core/ControlCommandsModulatorVoices.cpp:187-196`).
- Not a fix on this branch: `git log --oneline -S "Refused at BIND time" --
  src/core/ControlCommandsModulatorRoutes.cpp` -> `052c8bcc14 feat(modulation): the #602
  modulation layer, its command group and per-note expression`, dated 2026-09-13 14:45:33
  +0100, i.e. the commit that introduced the layer, before the patrol that filed this
  finding. The guard was never missing, which is why this is FALSE-POSITIVE and not
  ALREADY-FIXED.

## Regression test added (locks the contract the finding believed was missing)

`tests/src/core/ControlModulatorCommandsTest.cpp`, slot
`targetSetRefusesAddressOutsideTheRack` (`:647-687`), with the helper `addressWith`
(`:80-85`) in the file's anonymous namespace. It attempts four impossible addresses
against the shared rack fixture (2 chains, 1 effect in the driven chain):

| case | expected |
| --- | --- |
| `chain = -1` | `InvalidArgs`, message contains "chain -1 is not a chain index" |
| `chain = 2` (= `chainCount()`) | `InvalidArgs`, message contains "has no chain" |
| `effect = -1` | `InvalidArgs`, message contains "effect -1 is not an effect index" |
| `effect = 1` (= the chain's effect count) | `InvalidArgs`, message contains "has no effect" |

after each one: `routeCount() == 0` and `runtime().entryCount == 0`; then the same
arguments with the valid address (`chain = 1`, `effect = 0`) bind, store `chain == 1`,
`effect == 0` and publish one runtime entry - so the refusals measure the index check, not
the fixture. No timing, no sleeps, no threads: every value is injected through the command
arguments, and the fixture is deterministic.

## Test matrix

| path | covered by | result |
| --- | --- | --- |
| normal path (valid address binds) | the test's last block (`:682-686`) | PASS |
| failure path (negative / out-of-range chain and effect) | the test's loop, four cases (`:659-678`) | PASS |
| exhaustion (`ModulationLayer::MaxRoutesPerModulator`) | not exercised by this job and not changed: the cap is checked before the address is parsed (`src/core/ControlCommandsModulatorRoutes.cpp:237-242`) | unchanged |
| reconfiguration (a route whose chain disappears after binding) | not changed: a persisted route with a vanished chain must load and report `resolved:false` (`src/core/ControlModulationSupport.cpp:225-243`, the `resolved` insert at `:240`), which is intended for old projects | unchanged |
| audio thread | no product file changed; the test drives the command thread only | no new audio-path code |
| platform | test-only `QtTest`/`QJsonObject`/`QStringLiteral`, all already used in this file and Qt 5.15-safe; target comes from `tests/CMakeLists.txt` | builds here (GCC 16.2.1, Qt 6.12.0) |

## Commands and exit codes (all run in this worktree this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-50-port.r2/logs/`.

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `git checkout be86a89e2f -- include/ControlModulationSupport.h src/core/ControlCommandsModulatorRoutes.cpp src/core/ControlModulationSupport.cpp tests/src/core/ControlModulatorCommandsTest.cpp` (revert of round 1), then the verbatim test port | 0 | `git diff --cached be86a89e2f -- src include` empty (no log file; output seen this session) |
| 2 | `cmake --build build --target ControlModulatorCommandsTest -j4 > <logs>/build-1.log 2>&1` | 0 | build-1.log |
| 3 | `cd build/tests && ./ControlModulatorCommandsTest targetSetRefusesAddressOutsideTheRack > <logs>/test-1.log 2>&1` | 0 | test-1.log - `PASS : ...targetSetRefusesAddressOutsideTheRack()` |
| 4 | temporary mutation (see 4b): `src/core/ControlCommandsModulatorRoutes.cpp:202` `if (modulationTargetModel(route, &why) == nullptr)` -> `if (false && modulationTargetModel(route, &why) == nullptr)`, then `cmake --build build --target ControlModulatorCommandsTest -j4 > <logs>/build-2-mutation.log 2>&1` | 0 | build-2-mutation.log |
| 5 | `cd build/tests && ./ControlModulatorCommandsTest targetSetRefusesAddressOutsideTheRack > <logs>/test-2-mutation-red.log 2>&1` | 1 | test-2-mutation-red.log - `FAIL! ... 'result.errorKind == ControlErrorKind::InvalidArgs' returned FALSE. (chain -1: )` at `ControlModulatorCommandsTest.cpp(670)` |
| 6 | restore the mutated line exactly (edit back), verify `git diff -- src/core/ControlCommandsModulatorRoutes.cpp include/ControlModulationSupport.h src/core/ControlModulationSupport.cpp` and `git diff --cached be86a89e2f -- src include` both empty (EXIT 0), then `cmake --build build --target ControlModulatorCommandsTest -j4 > <logs>/build-3-restored.log 2>&1` and `cmake --build build --target zene -j4 > <logs>/build-4-zene.log 2>&1` | 0 | build-3-restored.log, build-4-zene.log |
| 7 | `cd build/tests && ./ControlModulatorCommandsTest targetSetRefusesAddressOutsideTheRack > <logs>/test-3-restored-green.log 2>&1` | 0 | test-3-restored-green.log - `PASS` |
| 8 | `cd build/tests && ctest -R ControlModulatorCommandsTest --output-on-failure > <logs>/test-4.log 2>&1` | 0 | test-4.log - `1/1 Test #206: ControlModulatorCommandsTest ... Passed` |
| 9 | `cmake --build build --target ModulationLayerTest ControlNoteExpressionCommandsTest RackMacrosTest ModulationLayerValueTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest RackZonesTest ModulationRateTest ModulatorToolsTest ModulatorPanelTest -j4 > <logs>/build-5-family.log 2>&1` | 0 | build-5-family.log |
| 10 | `cd build/tests && ctest -R "Modulat\|RackMacros\|RackZones\|ControlNoteExpression" --output-on-failure > <logs>/test-5-family.log 2>&1` | 0 | test-5-family.log - `100% tests passed out of 11`, `EXIT=0` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-1.log 2>&1` (rerun after the report was written: `gate-2.log`, same command) | 0 | gate-1.log and gate-2.log - every gate `PASS`, `RESULT: PASS`, `EXIT=0` |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-50-port > <logs>/submit-1.log 2>&1` | 0 | submit-1.log - every item `PASS`, the five `?` ASKs answered in Self-check below, `RESULT: PASS - submit` |

## 4b - proof that the new test catches the defect

There is no product change of mine to revert (the verdict is FALSE-POSITIVE), so I
disabled the PRE-EXISTING guard instead, rebuilt, and ran the test:

1. Temporary mutation, not committed: `src/core/ControlCommandsModulatorRoutes.cpp:202`
   `if (modulationTargetModel(route, &why) == nullptr)` ->
   `if (false && modulationTargetModel(route, &why) == nullptr)`.
2. `cmake --build build --target ControlModulatorCommandsTest -j4 > <logs>/build-2-mutation.log 2>&1` - EXIT 0.
3. `cd build/tests && ./ControlModulatorCommandsTest targetSetRefusesAddressOutsideTheRack > <logs>/test-2-mutation-red.log 2>&1` - **EXIT 1**, and the log says:
   `FAIL!  : ...targetSetRefusesAddressOutsideTheRack() 'result.errorKind == ControlErrorKind::InvalidArgs' returned FALSE. (chain -1: )`
   i.e. with the guard gone, `chain -1` is accepted and the route would be stored.
4. Restored the line exactly (edit, not git), verified both unstaged and cached-vs-`be86a89e2f`
   diffs over `src`/`include` are empty, then
   `cmake --build build --target ControlModulatorCommandsTest -j4 > <logs>/build-3-restored.log 2>&1` - EXIT 0.
5. `cd build/tests && ./ControlModulatorCommandsTest targetSetRefusesAddressOutsideTheRack > <logs>/test-3-restored-green.log 2>&1` - **EXIT 0**.
6. `git status --porcelain` after the restore: only the staged round-1 revert and the
   ported test file - the product tree is untouched versus `be86a89e2f`.
   After the commit the only change on the branch versus `be86a89e2f` is that test file
   and this report; `git status --porcelain` is empty (checked by `submit_check.py`).

So the test does fail when the range check is absent and passes when it is present, and it
measures the guard the finding says does not exist.

## Self-check

- **? The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** I have no product change: the verdict is FALSE-POSITIVE. Proof that the test is
  not vacuous is the 4b mutation above against the pre-existing guard: with `refusedRoute`'s
  resolution check disabled (`if (false && ...)` at
  `src/core/ControlCommandsModulatorRoutes.cpp:202`), the test exits 1
  (`test-2-mutation-red.log`, assertion `chain -1` accepted, at
  `tests/src/core/ControlModulatorCommandsTest.cpp:670`); with the guard restored exactly,
  it exits 0 (`test-3-restored-green.log`). On the untouched product code the test also
  passes (`test-1.log`, EXIT 0) - that is the refutation itself. The full
  `ControlModulatorCommandsTest` suite passes via ctest (`test-4.log`, EXIT 0).
- **? The test is deterministic: no wall-clock timing, sleeps or races.** Yes. No sleeps,
  timers, threads or file I/O. It injects the four addresses as command arguments
  (`addressWith`, `:80-85`) and reads the layer and the published runtime synchronously
  through the registry. It uses the shared `racktest::initRackFixture` fixture (via
  `initTestCase`, `:98-102`; 2 chains, 1 effect) and asserts those counts (`:655-656`), so a
  changed fixture fails loudly instead of weakening the case.
- **? The fix is at the cause and complete: every caller and sibling of what you changed was
  checked and stays consistent.** No product code changed. For the finding's function I
  checked: `modulationRouteFromArgs` has one caller
  (`src/core/ControlCommandsModulatorRoutes.cpp:250`); that caller refuses through
  `modulationTargetModel` -> `rackMacroTargetModel` -> `effectOfTarget`
  (`src/core/RackMacros.cpp:48-83`); the rack-macro sibling has the same bind-time check
  (`src/core/ControlCommandsRackMacros.cpp:305-312`); the instrument sibling never uses
  `chain`/`effect` (`src/core/ControlCommandsModulatorVoices.cpp:187-196`); the persisted
  path (`src/core/ModulationLayer.cpp:184-196`) checks only that chain/effect are numbers,
  never against the live rack, so a persisted route whose chain is gone still loads.
- **? No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it.** Nothing in
  `src/` or `include/` changed (verified: diff versus `be86a89e2f` over `src`/`include` is
  empty), so no caller sees a new limit: a chain/effect that a rack really has still binds
  (the test's last block, `:682-686`), and persisted routes still load unresolved when
  their chain is gone. The 11-test modulation/rack family passes (`test-5-family.log`,
  EXIT 0), including the project round-trip test.
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
  intended contract that shows it.** FALSE-POSITIVE, cited above with file:line:
  `src/core/ControlCommandsModulatorRoutes.cpp:199-206,250-252`,
  `src/core/ControlModulationSupport.cpp:131-165,354-355`,
  `src/core/RackMacros.cpp:48-83`, and the history check
  (`git log -S "Refused at BIND time"` -> `052c8bcc14`, 2026-09-13, before the patrol).
  `submit_check.py` run 12: EXIT 0, `RESULT: PASS - submit` (`submit-1.log`).
- **? Sibling commands in the command files you changed - confirm each is consistent with
  your fix (or say why it is not affected).** No command file changed in this round
  (`src`/`include` identical to `be86a89e2f`). The commands registered in
  `src/core/ControlCommandsModulatorRoutes.cpp` are `modulator.target_set` (`:213`, the
  only caller of `modulationRouteFromArgs`, checked above), `modulator.depth_set` (`:284`),
  `modulator.per_sample_set` (`:352`) and `modulator.target_remove` (`:415`) - the last
  three address an already-bound route by its route index and take no `chain`/`effect`
  argument, so they cannot store an unchecked rack address and are not affected.

## Other findings

- `src/core/ControlModulationSupport.cpp:354-355`: the `static_cast<int>` of an unbounded
  double is UB when the double is outside `int`'s range, and the args validator accepts any
  integral double (`src/core/ControlSchema.cpp:50-53`), so `chain: 1e300` reaches the cast.
  It is not exploitable: x86-64 yields `INT_MIN` and AArch64 saturates, and both values are
  refused by `effectOfTarget`, so no route is stored. I did not change it: a naive
  `QJsonValue::toInt()` would turn an out-of-range chain into 0, and chain 0 is a REAL
  chain (the channel's own fx chain), which would silently bind the wrong device. A safe
  fix needs an explicit "not representable" branch and a test whose expectation is not
  UB-dependent, which is outside this finding's scope.
- `modulator.target_set` lists `chain` as optional (`routeSchema(true)` +
  `objectSchema(..., required)` at `src/core/ControlCommandsModulatorRoutes.cpp:226-228`),
  so omitting it silently addresses chain 0. That is a foot-gun for a caller who means the
  rack's parallel chain, but it is existing, intended-looking behaviour and not this
  finding; not changed.
- `tests/src/core/ControlModulatorCommandsTest.cpp` is now 857 lines, over the 500-line
  ratchet that applies to NEW files only; `feature_check.py` reports `file-length  PASS  no
  new item in your files`.
