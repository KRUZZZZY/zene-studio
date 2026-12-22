FIXED

# Cluster new-p16-21-port: modulator.target_set does not require depth

## Decision

REAL. `modulator.target_set` declared `modulator`, `channel`, `effect` and
`parameter` in its argsSchema required list but not `depth`
(`src/core/ControlCommandsModulatorRoutes.cpp:226-228` before the fix), even
though the description calls `depth` the modulation amount (-1..1) and the
handler reads it unconditionally (`:243`): `args.value("depth").toDouble()`
returns 0 for an absent key, so an omitted depth silently bound a route at
depth 0 - a route that drives nothing, recorded as a successful bind with an
undo step. The registry validates args before the handler
(`src/core/ControlRegistry.cpp:255`, `validateArgs` at
`src/core/ControlSchema.cpp:178`; missing-required message at `ControlSchema.cpp:158`), so requiring
`depth` in the schema makes the absence an `InvalidArgs` refusal before any
route is written.

Sibling audit (every `depth` reader in the modulator group):

- `modulator.depth_set` already required `depth`
  (`src/core/ControlCommandsModulatorRoutes.cpp:292-293`, unchanged).
- `modulator.instrument_target_set` had the same hole: required list was
  `modulator`, `target`, `parameter` only
  (`src/core/ControlCommandsModulatorVoices.cpp:268` before the fix) and the
  handler read `args.value("depth").toDouble()` (`:219`) into
  `instrumentRoute`'s clamp (`:193`). Fixed the same way.
- `modulator.create` / `rate_set` / `voice_set` / `per_sample_set` /
  `target_remove` read no `depth`, so they are outside this finding.
- The project load path is untouched: saved routes carry their depth as data
  (`ModulationLayer` load, `boundedValue` at `src/core/ModulationLayer.cpp:104`),
  so old projects load exactly as before. Only the two bind commands now
  refuse the absent key; an explicit `depth: 0` is still accepted and binds.
- Undo inverses already always send an explicit depth
  (`target_remove` inverse at `src/core/ControlCommandsModulatorRoutes.cpp:456`),
  so replays are unaffected.

## Fix

- `src/core/ControlCommandsModulatorRoutes.cpp:228`: added `depth` to
  `modulator.target_set`'s required list.
- `src/core/ControlCommandsModulatorVoices.cpp:268-269`: added `depth` to
  `modulator.instrument_target_set`'s required list.

No handler, description, command id or reversibility row changed, so no
ControlCommandsSnapshot canary moves (the snapshot test below passed). The
panel's Bind button always sends an explicit depth
(`src/gui/ModulatorPanel.cpp:464-466`, default 0.25 at `:182`), and the
instrument assign menus open a form that now asks for the required field like
every other required field (`src/gui/CommandForm.cpp:274-278`).

## Regression tests

`tests/src/core/ControlModulatorCommandsTest.cpp`, two new slots:

- `targetSetRequiresDepth` (`:559`): create a modulator, call
  `modulator.target_set` without `depth` on a resolvable parameter -> "
  `InvalidArgs`, message contains `'depth'`, route count and runtime entry
  count stay 0. Then bind with explicit `depth: 0` -> ok, stored depth 0.
- `instrumentTargetSetRequiresDepth` (`:579`): call
  `modulator.instrument_target_set` without `depth` -> `InvalidArgs`, message
  contains `'depth'`, no route. The explicit-zero control uses the same
  unavailable parameter and is refused for the parameter WITHOUT `'depth'` in
  the message, which proves the zero was accepted as present (the fresh track
  in this binary has no resolvable instrument parameter; `trackRouteModel`
  at `src/core/ControlModulationSupport.cpp:83-97`).

Deterministic: synchronous registry calls against the rack fixture, no
sleeps, no wall-clock, no threads.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-21-port.r2/logs`.
Builds used `-j4`; ctest ran from `build/tests`.

RED (test added, product code untouched):

```text
cmake --build build --target ControlModulatorCommandsTest -j4     build-3-red.log EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest targetSetRequiresDepth instrumentTargetSetRequiresDepth   test-2-red.log EXIT=2
FAIL! targetSetRequiresDepth() Actual (refused.errorKind): 0 Expected (InvalidArgs): 3  Loc: ControlModulatorCommandsTest.cpp(566)
FAIL! instrumentTargetSetRequiresDepth() 'refused.errorMessage.contains("'depth'")' returned FALSE. ('Unavailable' does not resolve...)  Loc: (592)
```

GREEN (with the fix):

```text
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-4-green.log EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./ControlModulatorCommandsTest targetSetRequiresDepth instrumentTargetSetRequiresDepth   test-3-green.log EXIT=0
```

Step 4b proof (product files only, `fix.patch`):

```text
git diff -- src/core/ControlCommandsModulatorRoutes.cpp src/core/ControlCommandsModulatorVoices.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch   EXIT=0
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-6-proof-red.log EXIT=0
./ControlModulatorCommandsTest targetSetRequiresDepth instrumentTargetSetRequiresDepth   test-6-proof-red.log EXIT=2
git apply .../logs/fix.patch   EXIT=0
cmake --build build --target zene ControlModulatorCommandsTest -j4   build-7-proof-green.log EXIT=0
./ControlModulatorCommandsTest targetSetRequiresDepth instrumentTargetSetRequiresDepth   test-7-proof-green.log EXIT=0
```

Families and neighbours:

```text
ctest -R '^(ControlModulatorCommandsTest|ControlNoteExpressionCommandsTest|ModulationLayerValueTest|ModulationLayerTest|ModulationAudioViewTest|ModulationLayerProjectRoundTripTest|ModulationRateTest)$' --output-on-failure   test-5-family.log EXIT=0 (7/7)
./ModulatorPanelTest   test-10-panel.log EXIT=0 (12 passed)
./ModulatorToolsTest   test-11-tools.log EXIT=0 (11 passed)
ctest -R '^DevicePanelTest$' --output-on-failure   test-12-device.log EXIT=0
ctest -R '^(ControlModulatorCommandsTest|ControlSuccessPathsTest|ControlCommandsSnapshot|InstrumentLayersCommandsTest|ModulationLayerProjectRoundTripTest)$' --output-on-failure   test-9-related.log EXIT=8
```

`test-9-related.log` detail: ControlModulatorCommandsTest, ModulationLayerProjectRoundTripTest,
InstrumentLayersCommandsTest and ControlCommandsSnapshot all PASSED (snapshot canary did not move);
ControlSuccessPathsTest FAILED on three unrelated directory writes outside the worktree
(`could not write the template file ... under /home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`,
`QDir().mkpath(cacheLocation)` / `mkpath(templateDir)` returned FALSE). Its modulator case passed
(`PASS : ControlSuccessPathsTest::modulatorTargetRemove()`). This session cannot create those
directories (`touch` under that path: No such file or directory, `test-9` log lines), and no
untouched-tree run was possible because `git stash` is refused in this lane.

## Gates

```text
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-21-port   gate-1-feature.log EXIT=0
feature-check kads-new-p16-21-port (base c0482f9ec, 3 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Registration: no new product file, no inherited file changed - only the
existing fork test file, already listed in `tests/fork-sources.txt` and
`tests/all-sources.txt`; the fork-sources / all-sources-reproduce rows above
are the proof. No `src/gui` file changed, so no screenshot is owed; the
DevicePanel suite above covers the panel path that binds through
`modulator.target_set` with an explicit depth.

## Self-check

- RED/GREEN with proof: test fails without the product change (EXIT=2,
  `test-2-red.log`; reversed-patch run `test-6-proof-red.log` EXIT=2) and
  passes with it (EXIT=0, `test-3-green.log`; restored run
  `test-7-proof-green.log` EXIT=0). Commands and EXIT codes are above, copied
  from the logs.
- Deterministic: synchronous `ControlRegistry::invoke` calls via the test
  harness `run()`; the only inputs are fixed JSON objects. No sleeps, no
  wall-clock reads, no threads, no ordering assumptions.
- Fix at the cause, complete: the cause is "the bind schema does not require
  the amount the handler unconditionally reads". Both bind commands are fixed
  (`target_set` and its sibling `instrument_target_set`); `depth_set` already
  required it. Every in-tree caller that binds sends an explicit depth (panel
  Bind, menus' form, inverses at `ControlCommandsModulatorRoutes.cpp:456`,
  DevicePanel/instrument tests), so nothing legitimate is rejected.
- No collateral damage: no handler or persistence change; old projects load as
  before (depths are data on load); explicit 0 still binds on both commands
  (asserted in the tests); the refusal happens before any route, runtime
  entry, undo step or journal record. Nothing runs on the audio thread; no
  undo step shape changed; no control command added.
- Gates: `feature_check.py` EXIT=0, all eight rows PASS (`gate-1-feature.log`).
- Completion check: `submit-2.log` EXIT=0, `RESULT: PASS - submit` (all five
  mechanical rows PASS). The pre-commit run `submit-1.log` EXIT=1 had exactly
  the three not-yet-committed FAILs (no commit, dirty tree, tests changed);
  it is superseded by `submit-2.log`.
- Siblings in the changed files, one by one (the read of a value the schema
  does not require is the defect pattern; only the two binds had it):
  - `modulator.create`: no `depth` read; `name` is optional-by-schema but the
    handler refuses empty (`src/core/ControlCommandsModulator.cpp:206`,
    `:217-223`) - same pattern, different command, left unchanged (see Other
    findings). Not affected by this fix.
  - `modulator.remove`, `modulator.get_state`: no `depth` read. Not affected.
  - `modulator.rate_set`: no `depth` read; omitted fields keep previous values
    by design (`modulationSourceFromArgs(args, previous, ...)` at
    `src/core/ControlCommandsModulator.cpp:359`), so absence is meaningful
    there, unlike a bind. Not affected.
  - `modulator.voice_set`: no `depth` read; `per_voice` is required
    (`src/core/ControlCommandsModulatorVoices.cpp:158`). Not affected.
  - `modulator.instrument_target_set`: FIXED here - `depth` added to the
    required list (`src/core/ControlCommandsModulatorVoices.cpp:268-269`);
    explicit 0 asserted in `instrumentTargetSetRequiresDepth`.
  - `modulator.depth_set`: already required `depth`
    (`src/core/ControlCommandsModulatorRoutes.cpp:292-293`). Consistent, no
    change needed.
  - `modulator.per_sample_set`: `per_sample` is required and type-checked in
    the handler (`src/core/ControlCommandsModulatorRoutes.cpp:363`, `:380-384`);
    no `depth` read. Not affected.
  - `modulator.target_remove`: no `depth` read; its inverse always sends an
    explicit `depth` (`src/core/ControlCommandsModulatorRoutes.cpp:456`), so
    replay stays valid under the tightened bind. Not affected.
  - `modulator.target_set`: FIXED here - `depth` added to the required list
    (`src/core/ControlCommandsModulatorRoutes.cpp:228`).
  - `modulator.formula_set`, `modulator.trigger_set`: registered from the
    tools file, not the two changed files; neither reads `depth`. Not
    affected.

## Other findings

- `rack.macro_target_add` has the same shape: `low`/`high`/`curve` are optional
  with handler defaults 0/1/0 (`src/core/ControlCommandsRackMacros.cpp:97-99`,
  required list at `:268-269`). Not this finding (the title names
  `modulator.target_set`); left unchanged.
- `modulator.create`'s `name` is also not in its schema's required list
  (`src/core/ControlCommandsModulator.cpp:206`, handler refuses empty at
  `:218-223`) - same pattern, different command, left unchanged.
- `modulationRouteFromArgs` (`src/core/ControlModulationSupport.cpp:357`) and
  `instrumentRoute` (`src/core/ControlCommandsModulatorVoices.cpp:193`) still
  clamp depth rather than reject; they are safe only because their handlers
  pre-check the range (`new-p16-41` report noted the same). The new required
  list does not change that.
