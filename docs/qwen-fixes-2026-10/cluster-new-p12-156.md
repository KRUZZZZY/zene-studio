FIXED

# Cluster new-p12-156 — the environment-loaded model path was absent from the controls and from saves

Verdict: **FIXED**. The finding is real on this branch (`34b5e30a2`): the constructor of
`NeuralAmpEffect` started a load for `LMMS_NAM_MODEL` without recording the path in the controls,
and every reader of "which model is loaded" reads the controls, not the constructor's request.
The product change is one call site; the regression is in the NeuralAmp area test that already
compiles the effect, its controls and the real `.nam` loader
(`tests/src/plugins/NeuralAmpModelLoadTest.cpp`).

## Evidence for REAL (the code before this fix)

- `plugins/NeuralAmp/NeuralAmpEffect.cpp:81-87` (before): the constructor read `LMMS_NAM_MODEL` and
  called the *effect's* `setModelPath()`, which only fills the worker's request slot
  (`m_pendingPath` / `m_hasPending`, `NeuralAmpEffect.cpp:120-137`). It never wrote
  `NeuralAmpControls::m_modelPath`.
- `plugins/NeuralAmp/NeuralAmpEffect.cpp:114-117`: `NeuralAmpEffect::modelPath()` returns
  `m_controls.modelPath()` — the controls record, which stayed empty.
- `plugins/NeuralAmp/NeuralAmpControls.cpp:40-44`: `saveSettings()` writes `m_modelPath` as the
  `model` attribute, so a project saved after an environment load stored an empty path.
- `plugins/NeuralAmp/NeuralAmpControlDialog.cpp:49`: the dialog seeds its path field with
  `controls->modelPath()`, so the field came up blank while the model was audibly loaded.
- Reproduction this session: with the fix reverted, the new tests report
  `Actual (effect.modelPath()): ""` against the requested `.nam` path after the load had already
  completed (status "loaded B") — see `test-9-red-reverted-final.log` below.

## The fix

`plugins/NeuralAmp/NeuralAmpEffect.cpp:82-87`:

```cpp
	const QByteArray envPath = qgetenv("LMMS_NAM_MODEL");
	if (!envPath.isEmpty())
	{
		// Record the default in the controls as well as start the load: modelPath() and project saving
		// read the controls, so a path kept only as a load request leaves both empty.
		m_controls.setModelPath(QString::fromLocal8Bit(envPath));
	}
```

`NeuralAmpControls::setModelPath()` (`NeuralAmpControls.cpp:61-65`) is exactly "store the path and
ask the effect to (re)load it", so the environment default now takes the same route the dialog's
Load button takes (`NeuralAmpControlDialog.cpp:108`). No new API, no new function, no header change.

## Regression

`tests/src/plugins/NeuralAmpModelLoadTest.cpp`:

- `EnvModelPath` (`:153-168`): sets `LMMS_NAM_MODEL` for the lifetime of the case and restores the
  previous value, so an early assertion cannot leave the default model active for later cases.
- `theEnvironmentModelIsRecordedInTheControlsAndSaved` (`:323-343`, normal path): sets the variable
  to the existing fixture `B.nam`, constructs the effect, and requires, synchronously,
  `effect.modelPath() == controls->modelPath() == the requested path` and the saved
  `model` attribute to be that same path; then it requires the worker to actually load `B`
  (status "loaded B"), so recording the path cannot have replaced starting the load.
- `anEnvironmentModelThatFailsToLoadIsStillRecorded` (`:347-360`, failure path): the variable names
  a missing file; the request is still recorded and saved (the path is what the dialog shows and
  what the project keeps), and the status settles on `load failed`.

Both were red before the fix and green after it (exits below). The test target also keeps the
existing cases green, including `loadingASettingWithoutAModelClearsTheLoadedModel`, which proves a
project setting without a `model` attribute still overrides and clears an environment default.

## Evidence run this session

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-156.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-156`.
`LOGS` below is that log folder; cwd is the worktree root unless a step says `build/tests`.

| # | Command | Exit | Log / result |
|---|---|---|---|
| 1 | `cmake --build build --target NeuralAmpModelLoadTest -j4` (before any change) | 0 | `build-0-baseline.log` |
| 2 | `cd build/tests && ctest -R NeuralAmpModelLoadTest --output-on-failure` | 0 | `test-0-baseline.log`, `1/1 ... Passed` |
| 3 | `cmake --build build --target NeuralAmpModelLoadTest -j4` (test added, first compile) | 2 | `build-1-red.log`: `error: 'saveSettings' is protected within this context` — the test called it through `EffectControls*`; corrected to cast to `NeuralAmpControls*` (product untouched) |
| 4 | `cmake --build build --target NeuralAmpModelLoadTest -j4` | 0 | `build-2-red.log` |
| 5 | `cd build/tests && ctest -R NeuralAmpModelLoadTest --output-on-failure` (RED, no product fix) | 8 | `test-1-red.log`: `FAIL! theEnvironmentModelIsRecordedInTheControlsAndSaved` and `FAIL! anEnvironmentModelThatFailsToLoadIsStillRecorded`, `Actual (effect.modelPath()): ""`, `Totals: 9 passed, 2 failed, 0 skipped` |
| 6 | `cmake --build build --target neuralamp NeuralAmpModelLoadTest -j4` (fix applied) | 0 | `build-3-green.log` |
| 7 | `cd build/tests && ctest -R NeuralAmpModelLoadTest --output-on-failure` (GREEN) | 0 | `test-2-green.log`, `100% tests passed out of 1` |
| 8 | `cd build/tests && ctest -R NeuralAmpModelLoadTest -V` | 0 | `test-3-green-verbose.log`, `Totals: 11 passed, 0 failed, 0 skipped` |
| 9 | `cd build/tests && ctest -R NeuralAmp --output-on-failure` (first family attempt) | 8 | `test-4-green-family.log`: 7 tests `Not Run` — their executables (`nam_harness`, `NeuralAmpWavInputTest`, `NeuralAmpProfileArgumentsTest`, `NeuralAmpAllocProbeArgumentsTest`, `NeuralAmpHarnessBlockCount`) were never built in this tree; a setup artifact, fixed in step 10 |
| 10 | `cmake --build build --target nam_harness nam_profile rt_alloc_probe NeuralAmpWavInputTest NeuralAmpProfileArgumentsTest NeuralAmpAllocProbeArgumentsTest NeuralAmpHarnessBlockCount -j4` | 0 | `build-6-family-bins.log` |
| 11 | `cd build/tests && ctest -R NeuralAmp --output-on-failure` | 0 | `test-7-green-family.log`, 8/8 passed |
| 12 | `git diff -- plugins/NeuralAmp/NeuralAmpEffect.cpp > LOGS/fix.patch` | 0 | `fix.patch` (product hunk only, 1 call site) |
| 13 | `git apply -R LOGS/fix.patch` | 0 | `reverse-apply.log` |
| 14 | `cmake --build build --target neuralamp NeuralAmpModelLoadTest -j4` (fix reverted) | 0 | `build-8-red-reverted-final.log` |
| 15 | `cd build/tests && ctest -R NeuralAmpModelLoadTest -V` (RED again, test kept) | 8 | `test-9-red-reverted-final.log`: both new cases `FAIL!`, `Actual (effect.modelPath()): ""`, `Totals: 9 passed, 2 failed, 0 skipped` |
| 16 | `git apply LOGS/fix.patch` | 0 | `reapply.log` |
| 17 | `cmake --build build --target neuralamp NeuralAmpModelLoadTest -j4` | 0 | `build-9-green-restored-final.log` |
| 18 | `cd build/tests && ctest -R NeuralAmpModelLoadTest -V` (GREEN restored) | 0 | `test-10-green-restored-final.log`, `Totals: 11 passed, 0 failed, 0 skipped` |
| 19 | `cd build/tests && ctest -R NeuralAmp --output-on-failure` | 0 | `test-11-green-family-final.log`, 8/8 passed |
| 20 | `FEATURE_CHECK_LOG_DIR=LOGS/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-2.log`, `RESULT: PASS` (all 8 rows PASS) |
| 21 | `git diff --check` | 0 | no whitespace errors |


`fix.patch` ends with a `DIFF_EXIT=0` line because the exit code was appended to the same
file by the logging redirect; `git apply` and `git apply -R` both accepted it (exit 0 in
steps 13 and 16), and the reversal was proven by the red run in step 15.

Steps 1-8 are the first test revision; steps 12-19 were re-run against the final revision of the
test (the assertion on the recorded path now runs synchronously, before the worker wait — see
Self-check 2). `test-8-green-final-verbose.log` is the green run of that final revision before the
reverse-patch round (`Totals: 11 passed, 0 failed, 0 skipped`, exit 0).

## Collateral damage, realtime, undo, registration

- **Old projects and saves are unchanged.** `NeuralAmpControls::saveSettings` (`:40-44`) and
  `loadSettings` (`:46-52`) are untouched; a project element with a `model` attribute loads the
  same model as before and one without it still clears the effect
  (`loadingASettingWithoutAModelClearsTheLoadedModel`, green in every run above). The only new data
  written is the path an environment load actually used — the case the finding reports.
- **Every caller and sibling checked.** `NeuralAmpEffect::setModelPath` has three callers:
  the constructor (`NeuralAmpEffect.cpp:86`, this fix), `NeuralAmpControls::setModelPath`
  (`NeuralAmpControls.cpp:61-65`, dialog Load/Browse) and `NeuralAmpControls::loadSettings`
  (`:46-52`, project load). The last two already record the path in the controls; the constructor
  now goes through the same controls setter, so all three agree. `LMMS_NAM_MODEL` is read only at
  `NeuralAmpEffect.cpp:81` (searched with the fff tools over the worktree); `nam_harness` takes its
  model from the command line, so nothing else depends on the old behaviour.
- **Realtime.** No audio-path code is touched. `processImpl` (`NeuralAmpEffect.cpp:329-373`) is
  byte-identical: it stores `m_audioActive`, loads the published pointer and runs the model — no
  allocation, lock, wait or log. The changed line runs once, in the constructor, on the thread that
  creates the effect.
- **Undo and commands.** No undo step, command, command registry, reversibility table or
  `ControlCommandsSnapshot` canary is touched (`git diff --stat` is the two files below).
- **Registration.** Both changed files are already registered product/new files:
  `tests/fork-sources.txt:1613` (`plugins/NeuralAmp/NeuralAmpEffect.cpp`) and `:3353`
  (`tests/src/plugins/NeuralAmpModelLoadTest.cpp`). No new file, so no ledger entry; the
  registration gate and `all-sources-reproduce` both pass (`gates-2.log`).
- **Gates.** `feature_check.py` = `RESULT: PASS`, exit 0: fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in
  your files") and file-length ("no new item in your files"). The test file is 484 lines, under the
  500-line limit; the new functions (`EnvModelPath` ctor/dtor and two test slots) are straight-line,
  CCN well under 10.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.**
   Reverted: `git apply -R LOGS/fix.patch` → exit 0, rebuild exit 0
   (`build-8-red-reverted-final.log`), `ctest -R NeuralAmpModelLoadTest -V` → **exit 8**
   (`test-9-red-reverted-final.log`, both new cases `FAIL!`, `Actual (effect.modelPath()): ""`).
   Restored: `git apply LOGS/fix.patch` → exit 0 (`reapply.log`), rebuild exit 0
   (`build-9-green-restored-final.log`), same command → **exit 0**
   (`test-10-green-restored-final.log`, `Totals: 11 passed, 0 failed, 0 skipped`). The first RED
   run, before any product change existed, is `test-1-red.log`, also exit 8.
2. **The test is deterministic.** The two assertions the fix turns on are plain string comparisons
   taken synchronously from the constructor and from `saveSettings` — no clock is read and nothing
   is measured. `LMMS_NAM_MODEL` is injected by `EnvModelPath`, which restores the previous value in
   its destructor (so no ordering dependency between cases). The only waiting is the file's existing
   `waitFor` helper, used after the synchronous assertions to observe that the effect's own worker
   (the production async path, not a test hook) settled on `loaded B` / `load failed`; it asserts a
   status string, never a duration. No `QSKIP`/`QEXPECT_FAIL` and no sleeps of the test's own;
   the verbose runs report `0 skipped`.
3. **The fix is at the cause and complete.** The cause is "the constructor recorded the load
   request but not the model path". All three `setModelPath` callers were walked (above); the two
   existing ones went through `NeuralAmpControls::setModelPath`/`loadSettings`, which store the
   path, and the constructor now joins them. `NeuralAmpEffect::modelPath()`
   (`NeuralAmpEffect.cpp:114-117`) and the dialog (`NeuralAmpControlDialog.cpp:49`) read that one
   record, so both the blank dialog and the empty save are fixed by the same line, and the load
   itself is still started through the unchanged effect path.
4. **No collateral damage.** No limit or check was added; `saveSettings`/`loadSettings` and the
   effect's loading/threading behaviour are untouched, and the saved attribute keeps its existing
   name and meaning. Round-trip: the attribute written after an environment load is the exact path
   the constructor was given, which `loadSettings` feeds back through `setModelPath`
   (`NeuralAmpControls.cpp:46-52`); the empty-attribute project case still clears the model
   (`loadingASettingWithoutAModelClearsTheLoadedModel`, green in every run). The eight-test
   `NeuralAmp` family passes with the fix in place (`test-11-green-family-final.log`, exit 0).
5. **ALREADY-FIXED / FALSE-POSITIVE** — not the verdict here; FIXED is proven by the red/green
   runs in 1. No claim rests on unrun checks.

## Other findings

- `plugins/NeuralAmp/NeuralAmpEffect.cpp:79` says the `LMMS_NAM_MODEL` default is "used by the
  headless harness", but the harness (`plugins/NeuralAmp/tests/nam_harness.cpp`) takes its model
  from the command line and never reads the variable (fff search over the worktree). The comment
  is stale; not fixed here.
- `plugins/NeuralAmp/tests/CMakeLists.txt` builds `nam_harness`, `nam_profile` and `rt_alloc_probe`
  as `EXCLUDE_FROM_ALL`, so a plain tree build leaves 7 of the 8 `ctest -R NeuralAmp` tests
  `Not Run` (step 9 above). Building the targets makes them pass; not fixed here.

## Files committed

- `plugins/NeuralAmp/NeuralAmpEffect.cpp`
- `tests/src/plugins/NeuralAmpModelLoadTest.cpp`
- `docs/qwen-fixes-2026-10/cluster-new-p12-156.md`
