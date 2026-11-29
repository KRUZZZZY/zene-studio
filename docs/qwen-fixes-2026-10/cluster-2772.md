FIXED

# Cluster 2772: deleting a nonexistent template recorded an irreversible transaction

Finding (Luna patrol, BUG 11, `src/core/ControlCommandsControllerTemplates.cpp`, historical line 293): when
`removeTemplate` returns false, the handler still succeeded and attached an irreversible transaction even though no
file changed. The consequence: `control.undo` after such a no-op answered `irreversible` and the caller's previous
real edit stayed applied.

## Decision: REAL

- Before the fix, `registerControllerTemplateDelete`'s handler attached `__transaction` whatever
  `ControllerSurface::removeTemplate()` returned (`src/core/ControlCommandsControllerTemplates.cpp:293-317` pre-fix;
  the payload sat at the old `:299`). `ControllerSurface::removeTemplate` is `return QFile::remove(...)`
  (`src/core/ControllerSurface.cpp:212-215`): on a name the store does not hold it returns false and touches nothing,
  so the call changed no file.
- The registry records a step for every successful mutating call that is not `changedNothing`
  (`src/core/ControlRegistry.cpp:519-533`). `changedNothing` returns early when the reply carries `__transaction`
  (`:338`), and its snapshot branch only understood `changed: false` (`:321-327` pre-fix). So the no-op's record was
  written, and `recordTransactionOf` downgrades a claim with no journal step to `reversible: false`
  (`ControlRegistry.cpp:609-631`).
- `control.undo` reads the NEWEST record first: `answerIrreversibleTop` returns the typed `irreversible` failure for a
  non-reversible top (`src/core/ControlCommandsControl.cpp:422-428`, used at `:466`), so the journal was never touched
  and the real edit behind the no-op stayed in place.
- Reproduced before any product change: `test-2-red.log` (EXIT 8), assertion at
  `tests/src/core/ControllerSurfaceTest.cpp:722`: `lastTransaction()->command` was `controller.template_delete`,
  expected `transport.set_tempo`. The same failure with the product change reverted is `run-7-direct-red.log`
  (TEST_EXIT=1) and `test-7-red-temphome.log` (CTEST_EXIT=8).

## The fix

Two parts; each was necessary, and the RED run above shows the second one is not optional.

1. `src/core/ControlCommandsControllerTemplates.cpp:299-317` - the handler attaches the transaction only when
   `removed` is true. A name the store does not hold removed no file, so there is no change to describe. The reply is
   unchanged (`name`, `removed: false`, `count`), which is the documented contract
   (`:276-279`) the GUI reads (`src/gui/ControllerTemplateMenu.cpp:111-116`, `reportNotRemoved`).
2. `src/core/ControlRegistry.cpp:317-327` - new `snapshotReportsNoChange(reply)` helper, and `changedNothing`
   (`:336-346`) uses it for the snapshot class. The rule now recognises the two words a snapshot handler has for "the
   change did not happen": `changed: false` (the existing BUG 12 rule, `script.set_memory_budget`, kept exactly as it
   was) and `removed: false` (a delete's own word). Without this part the registry synthesises its own honest
   "this command recorded no inverse or snapshot" irreversible record for the no-op, and the undo is blocked just the
   same.

No new control command, no result-schema change and no description change, so `controller.commands_list`,
`tools/mcp-zene-control/zene_control/commands_snapshot.json` and the canary are untouched. Note that ctest runs this
test binary with `ZENE_CONTROL_CHECK_RESULTS=1` (`build/tests/CTestTestfile.cmake`), so any reply carrying an undeclared
field would be turned into a `Refused`; adding a `changed` key to the reply was therefore not an option, which is why
the registry's existing no-op rule was extended instead.

## Regression test

`tests/src/core/ControllerSurfaceTest.cpp:663-729` `DeletingATemplateThatDoesNotExistRecordsNoUndoStep()`, in the
registered test file for the controller surface (it already had the throwaway-working-directory pattern the template
store needs, `:577-586`). It runs in a `QTemporaryDir` working directory, so it reads nothing under the real user config
dir. In order:

- negative control: a delete that DOES remove a file (`:690-697`) still records its one irreversible transaction;
- the real edit: `transport.set_tempo` to a value different from the current one, one Song checkpoint (`:699-710`);
- the no-op: `controller.template_delete` of a name the store does not hold, `removed: false` (`:712-717`);
- the assertion: the newest transaction is still the tempo record, with the same step serial (`:719-723`), and one
  `control.undo` reports `undone: true`, `undone_command: transport.set_tempo` and restores the tempo (`:724-728`).

Determinism: no sleeps, no wall clock, no threads. The only timing element in this path is the undo-coalescing window,
and `transport.set_tempo`'s contract row does not coalesce (`src/core/ReversibilityTableLive.cpp:80`, a literal row
with no coalesce target), so nothing depends on it. The tempo value is injected (current tempo, shifted to a
different one) and the store is a fresh temporary directory.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/2772.r1/logs/`. All builds/tests were run in the worktree or in
`build/tests`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Baseline build (HEAD) | `cmake --build build --target ControllerSurfaceTest -j4` | 0 | `build-1-baseline.log` |
| Baseline run (HEAD) | `ctest -R '^ControllerSurfaceTest$' --output-on-failure` | 8 | `test-1-baseline.log`: 16 passed, 1 failed - `TemplatesSaveListReadAndApply` (`:496`, pre-existing: `~/Documents` is read-only here) |
| RED build (test added, no product change) | `cmake --build build --target ControllerSurfaceTest -j4` | 0 | `build-2-red.log` |
| **RED run** | `ctest -R '^ControllerSurfaceTest$' --output-on-failure` | **8** | `test-2-red.log`: `DeletingATemplateThatDoesNotExistRecordsNoUndoStep` FAIL, `:722`, Actual `controller.template_delete`, Expected `transport.set_tempo` |
| GREEN build | `cmake --build build --target zene ControllerSurfaceTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `ctest -R '^ControllerSurfaceTest$' --output-on-failure` | 8 | `test-3-green.log`: 17 passed, 1 failed (the pre-existing `:496` one); the new test PASSES |
| 4b: save product diff | `git diff -- src/core/ControlCommandsControllerTemplates.cpp src/core/ControlRegistry.cpp > .../logs/fix.patch` | 0 | `4b-1-save-patch.log` (81 lines) |
| 4b: revert product code | `git apply -R .../logs/fix.patch` | 0 | `4b-2-revert.log` |
| 4b: rebuild reverted | `cmake --build build --target zene ControllerSurfaceTest -j4` | 0 | `build-4-reverted.log` |
| 4b: run reverted | `ctest -R '^ControllerSurfaceTest$' --output-on-failure` | 8 | `test-4-reverted.log`: the new test FAILS |
| 4b: re-apply | `git apply .../logs/fix.patch` | 0 | `4b-3-reapply.log` |
| 4b: rebuild restored | `cmake --build build --target zene ControllerSurfaceTest -j4` | 0 | `build-5-restored.log` |
| 4b: run restored | `ctest -R '^ControllerSurfaceTest$' --output-on-failure` | 8 | `test-5-restored.log`: the new test PASSES |
| 4b round 2: revert | `git apply -R .../logs/fix.patch` | 0 | `4b-4-revert2.log` |
| 4b round 2: rebuild | `cmake --build build --target zene ControllerSurfaceTest -j4` | 0 | `build-6-reverted2.log` |
| **4b round 2: RED run** | `HOME=<log dir>/scratch-home ctest -R '^ControllerSurfaceTest$' --output-on-failure` | **8** | `test-7-red-temphome.log`: 17 passed, 1 failed - only the new test, at `:722` |
| **4b round 2: RED, single test** | `./ControllerSurfaceTest DeletingATemplateThatDoesNotExistRecordsNoUndoStep` | **1** | `run-7-direct-red.log`: `Totals: 2 passed, 1 failed` |
| 4b round 2: re-apply | `git apply .../logs/fix.patch` | 0 | `4b-5-reapply2.log` |
| 4b round 2: rebuild | `cmake --build build --target zene ControllerSurfaceTest -j4` | 0 | `build-7-restored2.log` |
| **4b round 2: GREEN run** | `HOME=<log dir>/scratch-home ctest -R '^ControllerSurfaceTest$' --output-on-failure` | **0** | `test-8-green-temphome.log`: `100% tests passed out of 1` |
| **4b round 2: GREEN, single test** | `./ControllerSurfaceTest DeletingATemplateThatDoesNotExistRecordsNoUndoStep` | **0** | `run-8-direct-green.log`: `Totals: 3 passed, 0 failed` |
| Family build | `cmake --build build --target ControlRegistryTest ControlRegistryNestingTest ControlSurfaceReferenceTest ControlSuccessPathsTest ReversibilityContractTest ReversibilityUndoTest UndoHonestyTest ScriptMemoryBudgetTest ControlResultSchemaTest ControllerSurfaceTest -j4` | 0 | `build-8-family.log` |
| Family run | `HOME=<log dir>/scratch-home ctest -R '^(ControllerSurfaceTest\|ControlRegistryTest\|ControlRegistryNestingTest\|ControlSurfaceReferenceTest\|ControlSuccessPathsTest\|ReversibilityContractTest\|ReversibilityUndoTest\|UndoHonestyTest\|ScriptMemoryBudgetTest\|ControlResultSchemaTest)$' --output-on-failure` | 8 | `test-9-family.log`: 9 of 10 pass; see below |
| GUI path build | `cmake --build build --target ControllerTemplateMenuTest -j4` | 0 | `build-9-guitest.log` |
| GUI path run | `HOME=<log dir>/scratch-home ctest -R '^ControllerTemplateMenuTest$' --output-on-failure` | 0 | `test-10-guitest.log`: 1/1 Passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (before the commit, 3 changed files) and `gates-2-final.log` (on the committed tree, 4 changed files): eight rows PASS, `RESULT: PASS` |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 2772` | 0 | `submit-check-1.log`, `submit-check-2-final.log`: five PASS rows, `RESULT: PASS - submit` |

Why the writable `HOME` in round 2: `TemplatesSaveListReadAndApply` writes a real template under
`ConfigManager::userPresetsDir()`, i.e. `~/Documents/Zene Studio/...`, and `~/Documents` is read-only on this box (the
failure is recorded at HEAD in `test-1-baseline.log`, and in
`docs/qwen-fixes-2026-10/cluster-new-p12-56.md`). A temporary `HOME` gives the binary the writable documents
directory a normal developer/CI machine has; it changes no test and no product code. Round 1 (`test-4-reverted.log`,
`test-5-restored.log`) and the default-`HOME` runs (`test-2-red.log`, `test-3-green.log`) are reported as they are,
with the pre-existing failure visible.

### The one family failure, `ScriptMemoryBudgetTest`

`ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion()` fails at
`tests/src/core/ScriptMemoryBudgetTest.cpp:265`: `ScriptMemoryState::allocate(&system, nullptr, 0, SIZE_MAX)` returns
non-null here. It calls the allocator counter directly - no registry, no `changedNothing`, no transaction - and it is
the same pre-existing failure recorded in `docs/qwen-fixes-2026-10/cluster-new-p16-34.md` (which measured it failing
with that cluster's fix reverted and applied). The six other slots in that binary, including
`settingTheBudgetItAlreadyHasRecordsNoUndoStep()` (the `changed: false` half of `changedNothing`), pass.

## Self-check

Each ASK item from `submit_check.py`, answered with the evidence above.

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Yes, measured on a
   rebuilt tree each time. Reverted: `4b-4-revert2.log` REVERT_EXIT=0, `build-6-reverted2.log` BUILD_EXIT=0,
   `test-7-red-temphome.log` CTEST_EXIT=8 (only the new test fails, at `:722`) and `run-7-direct-red.log` TEST_EXIT=1.
   Restored: `4b-5-reapply2.log` REAPPLY_EXIT=0, `build-7-restored2.log` BUILD_EXIT=0,
   `test-8-green-temphome.log` CTEST_EXIT=0, `run-8-direct-green.log` TEST_EXIT=0. An earlier identical cycle is
   `test-4-reverted.log` / `test-5-restored.log`, and the first RED (test only, no product change) is
   `test-2-red.log`.
2. **Deterministic: no wall-clock timing, sleeps or races (name the seam or injected values).** Yes. The test uses no
   sleep, no thread and no clock. The seam is `ControlRegistry::lastTransaction()` plus `control.undo`; the injected
   values are the tempo (the current tempo, shifted to a different one) and the template name; the store is a fresh
   `QTemporaryDir` set as the working directory with a `qScopeGuard` restore. The undo-coalescing window is the only
   clock in this code path and `transport.set_tempo` has no coalesce target (`src/core/ReversibilityTableLive.cpp:80`),
   so no grouping depends on time.
3. **The fix is at the cause and complete: every caller and sibling checked.** Cause: the handler described a change
   that did not happen, and the registry's no-op rule could not see the delete's own word for "nothing happened".
   Callers of `controller.template_delete`: the GUI menu (`src/gui/ControllerTemplateMenu.cpp:130`, `:181-182`, driven
   by `test-10-guitest.log`), the generic command list (`src/gui/CommandLists.cpp:250`), the MCP bridge and
   `tools/crashbot/scenarios/controller-templates-0001.json` - all read `removed`/`name`/`count`, which are unchanged,
   so none of them needs a change. `changedNothing` has exactly one caller
   (`ControlRegistry.cpp:526-527`) and no new call path was added. Siblings in the same command file:
   `controller.template_save` always writes a file (a real change; untouched), `controller.template_list` is
   non-mutating (untouched), `controller.template_apply` is untouched (its own `bound: 0` case is under Other
   findings). Siblings of the registry rule: every other command that reports a boolean `removed` reports `true` on
   success (`chord.remove`, `ControlCommandsChordEdit.cpp:152`; `track.visibility_set_remove`,
   `ControlCommandsTrackFolderSets.cpp:327` after a `not_found` refusal; `ControlCommandsMixerRoutes.cpp:277`, `:341`;
   `ControlCommandsPatcher.cpp:157`), and the many commands whose `removed` is a name or a count are ignored because
   `snapshotReportsNoChange` requires a boolean. `changed: false` keeps exactly its previous meaning.
4. **No collateral damage.** No file format, project schema or save/load path changes; the reply keeps its declared
   fields and types (checked because ctest sets `ZENE_CONTROL_CHECK_RESULTS=1` for this binary: `test-8-green-temphome.log`
   passes with the check on). A delete that removes a file records exactly the record it recorded before. No limit or
   check was added, so no other caller can be refused. `ControlCommandsSnapshot` and the canary do not move: no command
   was added and no schema or description changed (`gates-1.log` PASS on `no-tautology`, `doc-figures` and both
   ratchets).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the pre-fix behaviour is
   measured in `test-2-red.log` on this branch.

Extra items the check asks for a fix job:

- **Sibling commands in the command files I changed** - the checker lists the twelve `controller.*` ids; they live in
  three files, and only the four template verbs are in a file this change touches:
  - `controller.template_delete` (fixed), `controller.template_save`, `controller.template_list`,
    `controller.template_apply` - `src/core/ControlCommandsControllerTemplates.cpp`. `template_save` always writes a
    file, so it is always a real change and still records; `template_list` is non-mutating; `template_apply` is
    untouched (its `bound: 0` case is under Other findings and is not this finding).
  - `controller.map`, `controller.unmap` (`src/core/ControlCommandsControllerMap.cpp`), `controller.feedback`,
    `controller.soft_takeover`, `controller.surface_state` (`src/core/ControlCommandsController.cpp`) and
    `controller.script_start`, `controller.script_stop`, `controller.script_state`
    (`src/core/ControlCommandsControllerScripts.cpp`): none of them replies with a `removed` field at all (the only
    mention of the word in that group's other files is a comment, `ControlCommandsControllerMap.cpp:147`), so the new
    `snapshotReportsNoChange` branch cannot fire for them and no handler of theirs was touched. The first five are
    covered by `ControlSurfaceReferenceTest` and `ControllerSurfaceTest`, both green in `test-9-family.log`.
- **Realtime / undo / commands**: nothing was added on the audio path - both edits are control-thread code (a
  command handler and the registry's record bookkeeping); no allocation, lock, wait, log or signal was added. Undo
  stays one honest step: the no-op now records no step at all, and a real change still records exactly one.
- **Registration**: no new files (`tests/fork-sources.txt` and `tests/upstream-modifications.txt` unchanged). The two
  product files are already fork-owned sources in `tests/fork-sources.txt`; the changed test path is under `tests/`,
  which `tests/no-upstream-regression-gate.sh` allows by its own rule. `fork-sources` and
  `all-sources-reproduce` both PASS in `gates-1.log`.
- **Portability**: no Qt API added beyond `QJsonValue::isBool()` / `toBool()` (Qt 5.15 and Qt 6) and a lambda; no
  platform-specific path logic.

## Other findings

- `controller.template_apply` still attaches an irreversible transaction when `bound` is 0 (a saved template whose
  every target is gone), although that call changes no project state either - the same shape as this finding, in the
  sibling verb (`src/core/ControlCommandsControllerTemplates.cpp:254-268`). Not fixed here: it is outside this
  finding's scope, and the existing `ATemplateThatBindsNothingLeavesTheProjectClean` test only asserts the project's
  modified flag.
- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` (`tests/src/core/ControllerSurfaceTest.cpp:496`) fails on this
  box because `~/Documents` is read-only; it fails identically at HEAD (`test-1-baseline.log`) and with the fix, and
  passes under a writable `HOME` (`test-8-green-temphome.log`).
- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion()` fails on this box's allocator
  (`test-9-family.log`, `ScriptMemoryBudgetTest.cpp:265`); pre-existing, unrelated to this change (the test calls
  `ScriptMemoryState::allocate` directly).
