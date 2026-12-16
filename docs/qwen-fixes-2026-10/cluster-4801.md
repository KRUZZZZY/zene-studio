FIXED

# Cluster 4801: Removing a modulator reports an unusable inverse

## Verdict and evidence (REAL)

- Before the fix, `src/core/ControlCommandsModulator.cpp:294-302` (in `registerRemove`)
  called `transactionPayload(modulatorJson(captured, index), "modulator.create",
  {{"modulator", modulatorId(index)}}, true, ...)`. The recorded inverse therefore
  named `modulator.create` with only a `modulator` id argument.
- That replay cannot work: `modulator.create`'s args schema is `layerSchema()`
  (`src/core/ControlCommandsModulator.cpp:128-140` - name/shape/steps/attack/rate/
  phase/unipolar/active, no `modulator` property), and its handler also refuses an
  empty name (`src/core/ControlCommandsModulator.cpp:217-223`). Replaying the
  reported inverse is rejected before/at the handler, and even a valid create
  would append a routeless modulator at the end, not restore the captured routes
  at the captured index.
- The real inverse already exists and is honest: `recordRemoval`
  (`src/core/ControlCommandsModulator.cpp:75-89`) captures the modulator by value
  and its undo step re-inserts it at its own index, routes included. That step is
  what `control.undo` unwinds; `control.undo` takes no arguments
  (`src/core/ControlCommandsControl.cpp:523`, `:539` - empty args schema), so the
  correct reported inverse is `control.undo` with `{}`.

## Fix

- `src/core/ControlCommandsModulator.cpp:294-302`: the `modulator.remove`
  transaction now reports `control.undo` with `QJsonObject{}` instead of
  `modulator.create` with only an id, and the mechanism text says replaying
  `control.undo` runs the recorded step that re-inserts name, source and every
  route at its own index. No new command was added (the snapshot canary is
  untouched), no handler, schema, saved-data or audio-thread behaviour changes;
  only the reported inverse descriptor in the transaction record changes.
- Siblings checked and left consistent: `modulator.create` reports
  `modulator.remove` with `{{"modulator", id}}`, which is valid for remove's
  schema (`src/core/ControlCommandsModulator.cpp:252-258`); `modulator.rate_set`
  reports a full `rateSetInverse` (`:310-323`); route inverses in
  `src/core/ControlCommandsModulatorRoutes.cpp` (`target_set`/`depth_set`/
  `per_sample_set`/`target_remove`, lines 269-477) already replay against their
  own schemas, including the 4802 `target_remove` fix. This was the only
  modulator transaction naming an inverse its own schema refuses.

## Regression test

`tests/src/core/ControlModulatorCommandsTest.cpp`,
`removeInverseIsReplayableUndoRestoringModulatorAndRoutes`: creates two
modulators, binds Gain (depth 0.35, per_sample) and Panning (-0.2) to the first,
removes the first, then asserts the recorded transaction is reversible, its
inverse op is `control.undo` with empty args, replaying that inverse through the
registry succeeds with `undone_command == "modulator.remove"`, and the layer is
restored exactly - count 2, First back at index 0 with Second at 1, rate 2 Hz
triangle source, both routes with their depths/per_sample, runtime entry count 2.
Deterministic: synchronous registry calls only, no sleeps, timers or races.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4801.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ControlModulatorCommandsTest -j4 > logs/build-1-red.log 2>&1` | 0 |
| RED test | `ctest -R '^ControlModulatorCommandsTest$' --output-on-failure > logs/test-1-red.log 2>&1` (from `build/tests`) | 8 - `FAIL! removeInverseIsReplayableUndoRestoringModulatorAndRoutes() Actual (inverseOp): "modulator.create" Expected: "control.undo"` at ControlModulatorCommandsTest.cpp(611); 17 passed, 1 failed |
| GREEN build | `cmake --build build --target ControlModulatorCommandsTest -j4 > logs/build-2-green.log 2>&1` | 0 |
| GREEN test | `ctest -R '^ControlModulatorCommandsTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 (1/1 passed) |
| 4b diff | `git diff -- src/core/ControlCommandsModulator.cpp > logs/fix.patch` | 0 |
| 4b reverse-apply | `git apply -R logs/fix.patch > logs/proof-reverse.log 2>&1` | 0 |
| 4b RED build | `cmake --build build --target ControlModulatorCommandsTest -j4 > logs/build-3-proof-red.log 2>&1` | 0 |
| 4b RED test | `ctest -R '^ControlModulatorCommandsTest$' --output-on-failure > logs/test-3-proof-red.log 2>&1` | 8 |
| 4b restore | `git apply logs/fix.patch > logs/proof-reapply.log 2>&1` | 0 |
| 4b GREEN build | `cmake --build build --target zene ControlModulatorCommandsTest -j4 > logs/build-4-proof-green.log 2>&1` | 0 |
| 4b GREEN test | `ctest -R '^ControlModulatorCommandsTest$' --output-on-failure > logs/test-4-proof-green.log 2>&1` | 0 |
| family build | `cmake --build build --target ControlSuccessPathsTest ModulationLayerTest -j4 > logs/build-5-family.log 2>&1` | 0 |
| family test | `ctest -R '^ControlModulatorCommandsTest$\|^ControlSuccessPathsTest$\|^ModulationLayerTest$' --output-on-failure > logs/test-5-family.log 2>&1` | 8 - see note below |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-4801 > logs/gate-1-feature-check.log 2>&1` | 0 - RESULT: PASS (all 8 rows PASS, complexity/file-length "no new item in your files") |
| gates re-run with report | same command `> logs/gate-2-feature-check.log 2>&1` (5 changed files) | 0 - RESULT: PASS |

Family note (honest): in `test-5-family.log`, `ModulationLayerTest` passed and
`ControlModulatorCommandsTest` passed (including the new slot), but
`ControlSuccessPathsTest` failed 3 slots unrelated to this change:
`controllerFeedbackTakeoverAndTemplates` (could not write a template under
`~/Documents/Zene Studio/presets/controller-templates/`,
ControlSuccessPathsTest.cpp(239)) and `failedBuiltInDocumentKeepsCurrentSession` /
`failedBuiltInDocumentSaveKeepsCurrentSession` (`QDir().mkpath(...)` returned
FALSE, lines 514/551). A solo re-run (`test-6-successpaths-rerun.log`, EXIT 8)
failed identically, while its modulator slot `modulatorTargetRemove()` passed.
None of those paths is touched by this diff (a single transaction-string change
in `modulator.remove`); they are pre-existing environment/filesystem failures in
this worktree session and are listed under Other findings, not hidden.

## Self-check

- RED/GREEN proven: the new test fails without the product change (EXIT 8, both
  the initial RED and the 4b patch-reversal RED) and passes with it (EXIT 0,
  initial GREEN and 4b GREEN). No test was weakened; no skip/xfail added.
- Deterministic: synchronous command-registry calls, no wall-clock, sleeps,
  threads or races.
- The fix is at the cause and complete: the only unusable inverse was
  `modulator.remove`'s; every sibling modulator/route inverse was checked
  against its target schema and already replays (see Fix above).
- No collateral damage: no handler, schema, persistence or saved-data change;
  old projects load exactly as before. The only observable change is the
  transaction record's inverse descriptor for `modulator.remove`, which is
  stripped from the wire result by the registry. No new command, limit or
  check was added, so no legitimate caller can be newly refused.
- Realtime/undo: nothing on the audio thread changed; undo stays one honest
  step - the recorded `recordRemoval` step is unchanged and now correctly
  named by the report.
- Sibling commands (submit-check list, each checked against its own schema):
  `modulator.create` reports `modulator.remove` {modulator} - valid
  (Modulator.cpp:254-255); `modulator.remove` is the fixed command
  (Modulator.cpp:295-297, now `control.undo` {}); `modulator.rate_set` reports
  `rateSetInverse` with every field it writes (Modulator.cpp:310-323, :383);
  `modulator.get_state` is read-only and records no transaction
  (Modulator.cpp:190-192); `modulator.target_set` reports `target_remove`
  {modulator,target} (Routes.cpp:270-272); `modulator.depth_set` reports itself
  with the previous depth (Routes.cpp:336-340); `modulator.per_sample_set`
  reports itself with the previous switch (Routes.cpp:395-399);
  `modulator.target_remove` reports `target_set`/`instrument_target_set` with
  the captured address, depth and per_sample (Routes.cpp:454-477);
  `modulator.instrument_target_set` reports `target_remove` {modulator,target}
  (Voices.cpp:241-244); `modulator.voice_set` reports itself with the previous
  per_voice/trigger (Voices.cpp:132-138, schema at :154-158);
  `modulator.formula_set` and `modulator.trigger_set` insert no
  `__transaction` at all - `editModulator` records one undo step and returns
  plain state (Tools.cpp:111-128, handlers :130-162, registration :168-179), so
  the registry's empty-transaction path applies and neither claims a false
  create-style inverse; unchanged by this fix. All are consistent with the fix:
  none names an inverse its own schema refuses, and only `modulator.remove`
  needed the `control.undo` form because a whole modulator plus its routes at
  a fixed index is more than any single create/bind call can replay.
- ALREADY-FIXED / FALSE-POSITIVE check: not applicable - the verdict is FIXED
  (REAL). The pre-fix code at Modulator.cpp:294-302 is cited above; there was
  no prior fix on this branch.
- Registration: `src/core/ControlCommandsModulator.cpp` is already in
  `tests/fork-sources.txt`; the changed test file's existing
  `tests/upstream-modifications.txt` entry gains the cluster-4801 reason; this
  report is registered in `tests/fork-sources.txt` in the same commit.
- Gates: `feature_check.py` EXIT 0, RESULT PASS (`gate-1-feature-check.log`
  before this report, `gate-2-feature-check.log` with it, and re-run again
  after the Self-check sibling additions as `gate-3-feature-check.log`).

## Other findings

- `ControlSuccessPathsTest` fails 3 non-modulator slots in this environment
  (controller template write under `~/Documents/Zene Studio/...` does not exist;
  `mkpath` of the cache/document-templates location returns FALSE) - EXIT 8 in
  both `test-5-family.log` and the solo re-run `test-6-successpaths-rerun.log`.
  Unrelated to cluster 4801; not fixed here.
