FALSE-POSITIVE

# Cluster new-p16-293: "Automation point drags use inconsistent value scaling"

Finding: `src/gui/editors/AutomationPointEdit.cpp:59,78` (historical lines) - `rangeOf()` exposes the model's
range, the command path applies `scaledValue(toValue)`, the in-place path stores `toValue` directly, and a
drag on a non-unit-range control (e.g. 0-100 to 50) is rejected or stores the wrong value depending on the path.

## Decision

No defect. Both paths store the same stored value, `toValue`; the apparent asymmetry is cancelled by the
command handler. No product code changed. Evidence, all read this session:

1. **The contract is stored units.** `include/AutomationPointEdit.h:56-58` documents `movePoint(..., float
   toValue, ...)` as "the stored value @a toValue (clamped to the control's range)". Callers pass stored
   values: `src/gui/editors/AutomationEditorKeys.cpp:156` reads `getInValue()` and `:164` adds the step to
   it; `src/gui/editors/ItemListAutomationSource.cpp:93` starts from `storedAt(row)` and `:98` converts a
   percent only back into that same stored domain.
2. **In-place path stores `toValue` directly.** `src/gui/editors/AutomationPointEdit.cpp:96`:
   `clip->putValue(TimePos(toTick), toValue, false)`, fed by the same clamped `toValue` (`:127`) as the
   command path (`:134-136` selects the path, both get the identical argument).
3. **Command path pre-scales, handler inverse-scales.** `AutomationPointEdit.cpp:78` sends
   `model->scaledValue(toValue)` as `new_value`. The handler at
   `src/core/ControlCommandsAutomationTools.cpp:199` stores
   `parameter.model->inverseScaledValue(static_cast<float>(value))`. So the command path stores
   `inverseScaledValue(scaledValue(toValue))`.
4. **`scaledValue`/`inverseScaledValue` are exact inverses.** `src/core/AutomatableModel.cpp:569-574`
   (identity for Linear, else `logToLinearScale((value-min)/range)`) and `:577-582` (identity for Linear,
   else `linearToLogScale(min,max,value)`); `include/lmms_math.h:301` raises to `e`, `:317` raises to
   `1/e`. The `Decibel` enum value (`include/AutomatableModel.h:113-118`) falls in the same non-Linear
   branch in both functions, so the pair stays inverse there too. Note the finding's own trigger (0-100,
   a Linear control) is identity in both functions (`AutomatableModel.cpp:571`, `:579`), so both paths
   store 50 even before any inverse cancellation is needed.
5. **No rejection.** `moveRefusal` (`ControlCommandsAutomationTools.cpp:163`) range-checks the wire value
   against `min..max`; `scaledValue(toValue)` for an already-clamped `toValue`
   (`AutomationPointEdit.cpp:127`) maps `[min,max]` into `[min,max]`, so it cannot refuse a value
   `movePoint` accepted.
6. **The storage convention is uniform, and the cited tests prove units, not divergence.** The clip stores
   inverse-scaled values because playback applies `scaledValue`
   (`src/core/ControlCommandsAutomationEdit.cpp:90-94`, `src/core/AutomationClip.cpp:320-322`); the wire
   speaks the model's own unit (`ControlCommandsAutomationSupport.cpp:124` reports
   `value = scaledValue(stored)`; `ControlCommandsAutomationTools.cpp:194` defaults `new_value` to
   `scaledValue(old stored)`). Siblings store the same way: `automation.add_point`
   (`ControlCommandsAutomationEdit.cpp:93-94`), `automation.write_to_end`
   (`ControlCommandsAutomationTools.cpp:258`). `tests/src/core/AutomationWriteToEndTest.cpp:128,142-144`
   asserting `stored == inverseScaledValue(held)` and `tests/src/core/AutomationLanesTest.cpp:618-624`
   asserting `move_point(new_value=high)` stores `inverseScaledValue(high)` pin exactly this convention.

Numeric corroboration (log `01-numeric-sweep.log`, EXIT=0): a float64 replication of the
`lmms_math.h:301/:317` formulas over ranges (0..100, 20..20000, -60..0, -100..100, 0..1, -6..6) gives
`inverseScaled(scaled(x)) == x` with worst relative error 1.06e-12 and `scaled(x)` in range throughout;
for 20..20000, model unit 10010 stores as 15502.9 and scales back to 10010. This replication is
supplementary; the C++ guard test below is the authoritative check on the real code.

## Regression guard (characterization, not RED)

There is no product fix to revert, so no RED exists for the reported symptom. Instead a guard pins the
contract and is proven sensitive to both wrong "fixes" the finding/pitfall describe:

- `tests/src/core/AutomationLaneChildrenTest.cpp:482-515`,
  `movePointStoresTheSameStoredValueThroughBothPathsOnALogControl`: a logarithmic model
  (`setRange(20, 20000, 1)`, `setScaleLogarithmic(true)`) behind two clips of the same model - the first
  clip (`control::existingAutomationClip(model) == commandClip`, asserted at `:503`) takes the
  `automation.move_point` command path, the second takes the in-place path. Both are moved by
  `gui::automationedit::movePoint` to the same stored value `inverseScaledValue(10010)`; the test asserts
  both calls succeed, both stored `getInValue()`s equal that stored value (1e-3 relative), and
  `scaledValue(commandStored)` is the requested model unit 10010. Existing file, so no registration
  change is needed (gate row below is PASS).

Mutation proof (mutants applied, built, run, then reverted; never committed):

| Mutant | Build | Run | Result |
| --- | --- | --- | --- |
| Drop `scaledValue()` at `AutomationPointEdit.cpp:78` (`logs/mutant-cmd.patch`) | `05-mutant-cmd-build.log` EXIT=0 | `06-mutant-cmd-test.log` EXIT=1 | `FAIL! ... 'qAbs(commandStored - stored) <= tolerance' returned FALSE` |
| Inverse-scale the in-place `putValue` at `AutomationPointEdit.cpp:96` (`logs/mutant-inplace.patch`) | `07-mutant-inplace-build.log` EXIT=0 | `08-mutant-inplace-test.log` EXIT=1 | `FAIL! ... 'qAbs(inPlaceStored - stored) <= tolerance' returned FALSE` |
| Both reverted (`git apply -R`, each EXIT=0) | `09-reverted-build.log` EXIT=0 | `10-reverted-test.log` EXIT=0 | `PASS ... movePointStoresTheSameStoredValueThroughBothPathsOnALogControl()`, Totals 3 passed |

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-293.r1/logs` (all builds/tests unpiped).

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | python3 numeric sweep of `scaledValue`/`inverseScaledValue` formulas | 0 | `01-numeric-sweep.log` |
| 2 | `cmake --build build --target AutomationLaneChildrenTest -j4` | 0 | `02-build-guard.log` |
| 3 | `ctest -R '^AutomationLaneChildrenTest$' --output-on-failure` (from `build/tests`) | 0 | `03-test-guard-green.log` (1/1 passed) |
| 4 | `./AutomationLaneChildrenTest movePointStoresTheSameStoredValueThroughBothPathsOnALogControl -v2` | 0 | `04-test-guard-slot.log` (`PASS` the new slot) |
| 5 | mutant-cmd build / run | 0 / 1 | `05-mutant-cmd-build.log` / `06-mutant-cmd-test.log` |
| 6 | mutant-inplace build / run | 0 / 1 | `07-mutant-inplace-build.log` / `08-mutant-inplace-test.log` |
| 7 | revert both mutants, rebuild, rerun slot | 0 / 0 | `09-reverted-build.log` / `10-reverted-test.log` |
| 8 | `cmake --build build --target AutomationLanesTest AutomationWriteToEndTest AutomationEditorEditingTest -j4` | 0 | `11-build-family.log` |
| 9 | `ctest -R '^(AutomationLanesTest|AutomationWriteToEndTest|AutomationEditorEditingTest|AutomationLaneChildrenTest)$' --output-on-failure` | 0 | `12-test-family.log` (4/4 passed) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `13-gates.log`, re-run after the report was written `15-gates-post-report.log` (RESULT: PASS, all 8 rows PASS) |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-293` (pre-report run) | 1 | `14-submit-check-pre.log` (expected FAILs: no report/commit yet; gates PASS) |

## Files committed

- `tests/src/core/AutomationLaneChildrenTest.cpp` (new characterization slot, +35 lines)
- `docs/qwen-fixes-2026-10/cluster-new-p16-293.md` (this report)

No product source changed (`git diff --stat` before commit: only the test file). No control command was
added, so the `ControlCommandsSnapshot` canary is untouched. Nothing new runs on the audio thread, and
saved-format/undo behaviour is unchanged: both paths already create one journal checkpoint
(`AutomationPointEdit.cpp:94` in-place; command transaction at
`ControlCommandsAutomationTools.cpp:200,205`), untouched either way.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Not applicable as stated: the verdict is FALSE-POSITIVE and there is no product change to revert
  (`git diff --stat` shows only the test file). The guard passes on unchanged product code
  (`04-test-guard-slot.log` EXIT=0; `10-reverted-test.log` EXIT=0 after mutant reverts) and fails under
  each mutant that would create the reported divergence (`06-mutant-cmd-test.log` EXIT=1 at the
  command leg; `08-mutant-inplace-test.log` EXIT=1 at the in-place leg). So the test catches the exact
  regression the finding describes, in both directions.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It uses no timing at all: two
  clips are seeded synchronously (`putValue` at tick 10), moved synchronously through
  `gui::automationedit::movePoint`, and read back synchronously. The injected values are the fixed
  range/log scale (20..20000) and model unit 10010; the command-vs-in-place branch is selected by clip
  identity, asserted explicitly (`AutomationLaneChildrenTest.cpp:503`).
- **The fix is at the cause and complete: every caller and sibling checked.** No product code changed.
  Checked: both `movePoint` paths and their shared clamped input (`AutomationPointEdit.cpp:72-100,112-137`);
  the header contract (`AutomationPointEdit.h:56-58`); both production callers
  (`AutomationEditorKeys.cpp:156,164,167`; `ItemListAutomationSource.cpp:80,93,98,101`); the command
  handler and its default/range check (`ControlCommandsAutomationTools.cpp:163,194,199`); the sibling
  storage sites (`ControlCommandsAutomationEdit.cpp:90-94`, `ControlCommandsAutomationTools.cpp:258`,
  `ControlAutomationSupport.cpp:124`, `AutomationClip.cpp:212,320-322`); and the scaling definitions
  (`AutomatableModel.cpp:569-582`, `lmms_math.h:301,317`, enum at `AutomatableModel.h:113-118`). All
  agree on stored-vs-wire units.
- **No collateral damage.** No product change: old projects and saved data load exactly as before, no
  limit or check was added, and undo stays one step on both paths (checkpoints cited above, untouched).
  The only committed change is a test slot; the four-test family run passes (`12-test-family.log`
  EXIT=0, 4/4).
- **FALSE-POSITIVE evidence (code/contract).** `include/AutomationPointEdit.h:56-58` (toValue is the
  stored value) + `src/gui/editors/AutomationPointEdit.cpp:78` (command sends `scaledValue(toValue)`) +
  `src/core/ControlCommandsAutomationTools.cpp:199` (handler stores `inverseScaledValue(new_value)`) +
  `src/core/AutomatableModel.cpp:569-582` and `include/lmms_math.h:301,317` (exact inverses, identity
  for the finding's 0-100 Linear example) + in-place `AutomationPointEdit.cpp:96` (stores `toValue`).
  Both paths store `toValue`; the in-C++ guard (`AutomationLaneChildrenTest.cpp:482-515`, passing at
  EXIT=0) demonstrates it on a logarithmic control where scaling is not identity.
- **Gate row.** `feature_check.py` EXIT=0, RESULT: PASS (`13-gates.log`): fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity and file-length all PASS (no new item in the changed file - the new slot has 8 verification
  statements and no other branches).

## Other findings

- The scout brief's suggested guard test mixed the two value domains in one sentence (it described
  moving "to 10010" while asserting stored `== inverseScaledValue(10010)`, and a mutant storing
  "~15503 instead of 10010"). Under the documented contract (`AutomationPointEdit.h:56`) `movePoint`
  takes the stored value, so the committed guard passes `inverseScaledValue(10010)` as `toValue` and
  asserts that stored value on both paths; the drop-`scaledValue` mutant then stores
  `inverseScaledValue(stored)` (~18211 by the sweep) and fails, as logged. The scout's verdict and
  root-cause reading are otherwise confirmed by the code above.
