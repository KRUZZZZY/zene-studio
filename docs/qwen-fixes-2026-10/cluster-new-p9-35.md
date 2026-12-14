FIXED

# cluster new-p9-35: `plugin.randomise` / `plugin.blend` silently clamp an `amount` outside 0..1

**Decision: REAL.** The two commands document `amount` as 0..1, the schema accepts any number, and the handler
clamped it with `std::clamp`, so `amount: 2` answered `ok` as if it were 1 and wrote values the caller never asked
for, and `amount: -0.5` answered `ok` as a no-op. Both now return `InvalidArgs` and write nothing.

## Evidence (final tree, `bugs/qwen-new-p9-35`)

- **The schema cannot reject it.** `plugin.randomise`'s and `plugin.blend`'s `amount` is `numberProperty()`
  (`src/core/ControlCommandsDeviceParams.cpp:436` and `:442`), which is `{"type": "number"}`
  (`src/core/ControlVocabulary.cpp:80-83`), and the number check is `value.isDouble()` (`src/core/ControlSchema.cpp:49`).
  So `amount: 2` passes `validateArgs` (`src/core/ControlRegistry.cpp:255-259`) and reaches the handler.
- **The documented contract is 0..1.** Both descriptions say so: `src/core/ControlCommandsDeviceParams.cpp:438-440`
  ("by 'amount' (0..1, 0.5 when left out; 1 is fully random)") and `:443-445` ("set 'amount' of the way from slot A's
  value to slot B's (0..1, 0.5 when left out)"). The same text is in the served snapshot
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json:21985-21987`, `"amount": {"type": "number"}`).
- **Defect at the cause.** Before this fix `amountOf` (`src/core/ControlCommandsDeviceParams.cpp:309-320`) refused only
  a non-finite number and then returned `std::clamp(number, 0.0, 1.0)`: an in-range test but an out-of-range value was
  silently rewritten instead of refused. The RED run shows it end to end (`refused.errorKind` 0, expected 3).
- **The fix** is `amountOf` (`src/core/ControlCommandsDeviceParams.cpp:306-322`): a non-finite **or** out-of-range
  number is refused with `InvalidArgs` and a message that names the value and the range; an in-range one is used
  unchanged (no clamp is needed once the range is checked). The schema was deliberately left alone: it is the
  `ControlCommandsSnapshot` canary, and a handler-side range refusal is the established form in this tree -
  `note.flam`'s `'velocity'` does exactly this (`src/core/ControlCommandsNoteTools.cpp:206-220`).
- **Both callers** use the one helper and both return its refusal: `randomise`
  (`src/core/ControlCommandsDeviceParams.cpp:349-350`) and `blend` (`:382-383`). `amountOf` sits in the file's
  anonymous namespace (`:75` … `:415`), so there is no caller outside this file.
- **No undo step on a refusal.** Both refusals happen before `writeValues`/`writeModelsRecorded`
  (`src/core/ControlCommandsDeviceParams.cpp:286-304`), and the regression test proves it: after three refused
  randomise calls, one `control.undo` takes back the parameter write made before them, not a no-op.
- **Siblings, each checked.** `readScale` (`:165-176`) already refuses `editor_scale` outside
  `DeviceOptions::MinEditorScale..MaxEditorScale` with `InvalidArgs`, the same shape as the new `amountOf`;
  `seedOf` (`:324-336`) already refuses a seed outside `0..UINT32_MAX`; `plugin.options`' `latency_override` is
  schema-bounded (`integerProperty(-1, 1 << 20)`, `:453`); `plugin.fold` / `plugin.delta` take no numeric amount.
- **Not on any save or load path.** `amountOf` is reached only by `plugin.randomise` and `plugin.blend`; no
  `saveSettings`/`loadSettings` or project-load code calls it, so old projects load and render exactly as before.

## Regression test

`DeviceToolsChainTest::anAmountOutsideTheRangeIsRefusedNotClamped`
(`tests/src/core/DeviceToolsChainTest.cpp:480-537`), in the existing test file for the area (the randomise/blend
`amount` cases already live in this binary). It asserts, for `plugin.randomise` with `amount` 2.0, 1.5 and -0.5:
`InvalidArgs`, a message naming `amount`, the parameter unchanged, and no undo step; for `plugin.blend` with 2.0 and
-0.5: `InvalidArgs` and Volume unchanged; then that both ends of the range are still taken (blend 1 is B, blend 0 is
A). No `QSKIP`: `tests/CMakeLists.txt:3260-3263` and `:3343-3346` build the `amplifier` module with this target.

The previous case in the same file, `aNonFiniteNumberIsRefusedNotWritten`, ended by asserting the old behaviour
(`"a finite amount above 1 is clamped, not refused"`). That expectation *is* the defect, so the assertion was moved
into the new test with the correct expectation (refused, value unchanged, ends still accepted); it was not dropped.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-35.r1/logs` (abbreviated `LOG` below). Worktree:
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-35` (`WT`). Every build/test
command redirected its output into its log and appended `EXIT=<code>` to it.

| # | Command | EXIT | Log | Note |
|---|---|---|---|---|
| 1 | `cd WT && cmake --build build --target DeviceToolsChainTest -j4` | 0 | `build-1-red.log` | test-only tree (RED stage) |
| 2 | `cd WT/build/tests && ctest -R '^DeviceToolsChainTest$' -V` | **8** | `test-1-red.log` | **RED:** `FAIL! anAmountOutsideTheRangeIsRefusedNotClamped`, `Actual (refused.errorKind): 0`, `Expected (ControlErrorKind::InvalidArgs): 3`, `Loc: [../../tests/src/core/DeviceToolsChainTest.cpp(503)]`; 1 failed of 14 |
| 3 | fix applied; `cd WT && cmake --build build --target DeviceToolsChainTest -j4` | 0 | `build-2-green.log` | |
| 4 | `cd WT/build/tests && ctest -R '^DeviceToolsChainTest$' -V` | **0** | `test-2-green.log` | **GREEN:** 14 passed, 0 failed, 0 skipped |
| 5 | `cd WT && git diff -- src/core/ControlCommandsDeviceParams.cpp > LOG/fix.patch` | 0 | `fix.patch` (31 lines) | product hunks only |
| 6 | `git apply -R LOG/fix.patch` | 0 | | product file back to the buggy version |
| 7 | `cmake --build build --target DeviceToolsChainTest -j4` | 0 | `build-3-reverted.log` | |
| 8 | `cd WT/build/tests && ctest -R '^DeviceToolsChainTest$' -V` | **8** | `test-3-reverted.log` | **RED on the reverted fix:** same failure at `DeviceToolsChainTest.cpp(503)`, `Actual 0`, `Expected 3` |
| 9 | `git apply LOG/fix.patch` | 0 | | fix restored |
| 10 | `cmake --build build --target DeviceToolsChainTest DeviceToolsTest -j4` | 0 | `build-4-reapplied.log` | |
| 11 | `cd WT/build/tests && ctest -R 'DeviceTool' -V` | **0** | `test-4-reapplied.log` | **GREEN:** 2/2 suites; `DeviceToolsTest` 22 passed, `DeviceToolsChainTest` 14 passed, 0 skipped |
| 12 | `cmake --build build --target zene -j4` | 0 | `build-5-zene.log` | the app binary the canary reads |
| 13 | `cd WT/build/tests && ctest -R '^(ControlCommandsSnapshot\|ControlReversibilityTranscript\|ControlDevices\|ControlDeviceDiagnostics)$' --output-on-failure` | **0** | `test-5-canary-family.log` | 4/4: the command snapshot did not move |
| 14 | `FEATURE_CHECK_LOG_DIR=LOG/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT` | **0** | `feature-check-1.log` | fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length: **8 PASS**, `RESULT: PASS` |
| 15 | `python3 .../qwen/submit_check.py WT new-p9-35` (before the commit) | 1 | `submit-check-0-precommit.log` | expected: "nothing committed since the base", "working tree clean", report missing. Gates row already PASS |
| 16 | `git status --short` after 6 and 9 | 0 | — | `M src/core/ControlCommandsDeviceParams.cpp`, `M tests/src/core/DeviceToolsChainTest.cpp` |
| 17 | `python3 .../qwen/submit_check.py WT new-p9-35` (after the commit) | **0** | `submit-check-1-postcommit.log` | `RESULT: PASS - submit`; commits, clean tree, report, tests and gates rows all PASS |
| 18 | `cmp` of `git diff HEAD~1 HEAD -- src/core/ControlCommandsDeviceParams.cpp` with `LOG/fix.patch` | 0 | — | `PATCH_MATCHES_COMMIT`: the patch proved in rows 6-11 is the commit's product diff |

## Test matrix

- **Normal path:** `amount` 0, 0.5 (default) and 1 are taken and apply. Covered by the new test's end-of-range
  assertions (blend 1 → B, blend 0 → A) and by `DeviceToolsTest::settingsAreRandomisedAndBlended`,
  `randomiseKeepsLargeSeeds` and `aRandomiseThatChangesNothingIsAnEmptyUndoStep` (row 11, all PASS).
- **Failure path:** 2.0, 1.5 and -0.5 for `plugin.randomise`, 2.0 and -0.5 for `plugin.blend`: `InvalidArgs`, nothing
  written, no undo step (new test, rows 2/8 show the RED without the fix).
- **Exhaustion:** not applicable - the handler allocates no queue and holds no resource.
- **Reconfiguration:** not applicable - no settings, schema or device option changes; the `plugin.ab` slots the blend
  mixes are untouched by a refusal (asserted).
- **Audio thread:** untouched. `amountOf` runs on the command/UI thread from `ControlRegistry::invoke`; no
  process/render code, no allocation, lock, wait or log added.
- **Platforms:** no new API and no Qt-6-only call; the test uses `QJsonObject`, `QStringLiteral` and `QCOMPARE` as its
  neighbours do. Built and run here with Qt 6.12 / GCC 16.2.1; the Qt 5.15 / MSVC / macOS jobs were not run here.

## Self-check

1. **RED and GREEN.** Row 2: build of the test without the product fix, `ctest` EXIT **8**, failing at
   `DeviceToolsChainTest.cpp:503` with `errorKind` 0 where `InvalidArgs` (3) is required. Row 4 with the fix: EXIT
   **0**, the same case PASS, 14/14. Row 8 repeats the RED with the fix reversed by `git apply -R` (EXIT **8**, same
   line), row 11 the GREEN with it re-applied (EXIT **0**, 2/2 suites).
2. **Deterministic.** No clock, sleep, thread, network or filesystem. Inputs are fixed doubles (2.0, 1.5, -0.5, 0.0,
   1.0) and a fixed seed (7); the device is the `amplifier` loaded in `initTestCase`; the only prior-state
   dependency, the Volume an earlier case left behind, is read with `plugin.param_get` and a different value written,
   so the undo assertion does not depend on test order.
3. **Fix at the cause, complete.** `amountOf` is the single clamp site and has exactly two callers, `randomise` and
   `blend`; both are inside this file and both propagate the refusal. Siblings walked: `readScale` (already a
   `std::isfinite` + range refusal), `seedOf` (already a range refusal, and `seed` is an `integer` in the schema, so
   NaN never reaches it), `plugin.options`' other arguments (booleans by schema, `latency_override` schema-bounded),
   `plugin.fold` and `plugin.delta` (no numeric amount). The schema and the two descriptions are unchanged, so the
   `ControlCommandsSnapshot` canary stays put (row 13, PASS).
4. **No collateral damage.** Saved data: `amountOf` is called only by the two commands and is nowhere on a save,
   load or render path, so projects and their device state round-trip exactly as before. Legitimate callers: the
   documented range is 0..1 and every in-tree caller passes 0.25 (`src/gui/EffectDeviceMenu.cpp:129`), 0.5 (`:239`),
   0.0, 0.5 or 1.0 (tests) - the only callers that passed more than 1 were the ones asserting the clamp, now gone.
   The new check cannot reject a value the contract allows: 0 and 1 are still taken (asserted) and the omitted
   argument still means 0.5 (`toDouble(fallback)`).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED and the code above shows the defect and
   the fix.

## Other findings

- The other randomise/blend cases in `DeviceToolsTestParts1.h` and `DeviceToolsChainTest.cpp` still `QSKIP` when the
  amplifier module is absent. `tests/CMakeLists.txt:3260-3263` and `:3343-3346` add that module to
  `DeviceToolsChainTest` (so this binary is safe), but `DeviceToolsTest` itself has no such dependency. Not changed
  here: it is outside this finding.
