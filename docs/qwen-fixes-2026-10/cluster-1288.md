ALREADY-FIXED

Cluster 1288: undo-depth transaction overstates reversibility.

## Verdict and evidence

The reported defect (a hard-coded `reversible: true` on `control.set_undo_depth`
even when lowering a cap evicts undo steps permanently) does not exist on this
branch. It was fixed by commit `517e017633` ("Fix undo-depth reversibility for
cluster new-p8-84", ancestor of HEAD `956872bb3d`, verified with
`git merge-base --is-ancestor 517e017633 HEAD` -> ANCESTOR_YES). Nothing was
changed in product code for this unit; the existing regression test was run
green, red (negative control), and green again (see Commands).

- `src/core/ControlCommandsUndo.cpp:156` captures `evictedBefore` before the
  caps are applied; `:178` computes `dropped = journal->evictedSteps() -
  evictedBefore`; `:180` computes `const bool reversible = dropped == 0;`;
  `:201` inserts that computed verdict in `__transaction`, not a literal.
  The old code emitted `{"reversible", true}` unconditionally (seen in
  `git show 517e017633`).
- `src/core/ControlCommandsUndo.cpp:181-187` branches the mechanism text on
  the verdict; the irreversible branch names the loss: "…but %1 undo steps
  were dropped; the inverse cannot restore that history, so this change is
  irreversible and control.undo refuses it" with `.arg(dropped)`.
- `src/core/ControlCommandsUndo.cpp:266-270` — the registered description
  promises the conditional behavior: "a change that drops history is recorded
  as irreversible and control.undo refuses it".
- `src/core/ControlReversibilityTableSnapshot.cpp:172` — the contract-table
  row for `control.set_undo_depth` is class Snapshot with table default
  `false`, so the class never overstates reversibility either (commit
  `517e017633` flipped it from `true` to `false`).
- `src/core/ControlCommandsControl.cpp:423-429` (`answerIrreversibleTop`) —
  `control.undo` refuses an irreversible top record with
  `ControlErrorKind::Irreversible` before dispatching any inverse, so the
  false verdict is enforced, not merely reported.
- `src/core/ProjectJournalBounds.cpp:212-232` (`trimUndoStack`) — evictions
  increment the cumulative `m_evicted` counter read by `evictedSteps()`;
  the per-call delta at `ControlCommandsUndo.cpp:178` is therefore correct
  (comparing against zero would misclassify later calls).

Regression coverage already in tree (no new test needed):

- `tests/src/core/UndoBoundsTest.cpp:290-311`
  (`loweringCapAfterEvictionsCannotBeUndone`) asserts `dropped > 0` (:300),
  record `reversible == false` (:307), and `control.undo` failing with
  `ControlErrorKind::Irreversible` leaving the cap at 1 (:308-310).
- `tests/src/core/UndoBoundsTest.cpp:216-249`
  (`setUndoDepthRecordsAnUndoableCapChange`) — the no-drop side: record
  reversible at :237 and `control.undo` restoring the caps at :244-247.
- `tests/src/core/UndoBoundsTest.cpp:316-322`
  (`undoDepthContractDoesNotPromiseUnconditionalReversibility`) asserts the
  table default is `false`.

Sibling consistency: `src/core/ControlCommandsUndoHistory.cpp:131-150`
(`project.set_undo_history`) uses the same `dropped == 0` pattern with a
mechanism naming the dropped snapshot count; its test family
(`UndoHistoryPersistenceTest`, 13 passed) and `ReversibilityContractTest`
pass unchanged (test-4 log).

## Commands run (EXIT codes; logs in the run logs folder)

All build/test logs are new numbered files under
`/home/kruzzzzy/.config/kads/zene/state/runs/1288.r1/logs/`.

| # | Command | EXIT | Result |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target UndoBoundsTest -j4 > .../build-1.log 2>&1` | 0 | Built. |
| 2 | `ctest -R UndoBoundsTest -V > .../test-1-baseline.log 2>&1` (from `build/tests`) | 0 | 16 passed, incl. `loweringCapAfterEvictionsCannotBeUndone`, `setUndoDepthRecordsAnUndoableCapChange`, `undoDepthContractDoesNotPromiseUnconditionalReversibility`. |
| 3 | Negative control: temporarily restore the old hard-coded `reversible: true` (`src/core/ControlCommandsUndo.cpp:180` and `:201`), rebuild (`build-2-negative-control.log`), rerun (`test-2-negative-control-red.log`) | build 0, test **8** | RED: `FAIL! ... Compared values are not the same — Actual (record.value("reversible").toBool()): 1, Expected (false): 0 — Loc: [../../tests/src/core/UndoBoundsTest.cpp(307)]`; Totals: 15 passed, 1 failed. This is the procedure step 4b proof that the test catches the defect. |
| 4 | `git checkout -- src/core/ControlCommandsUndo.cpp`, rebuild (`build-3-restored.log`), rerun (`test-3-restored-green.log`) | 0 / 0 | GREEN: 16 passed, 0 failed. |
| 5 | `cmake --build build --target UndoHistoryPersistenceTest ReversibilityContractTest -j4 > .../build-4-siblings.log 2>&1` | 0 | Built siblings. |
| 6 | `ctest -R 'UndoHistoryPersistenceTest\|ReversibilityContractTest' -V > .../test-4-siblings.log 2>&1` | 0 | Both families pass (13 + contract slots). |
| 7 | `python3 .../feature_check.py <worktree> > .../gates-1.log 2>&1` | 0 | RESULT: PASS (all 8 gates; 0 changed files at that point). |

No product files were changed for this verdict: the step-3 edit was reverted
with `git checkout` before any commit, and `git diff` is empty. Procedure
step 4b's patch-file dance (`git diff > fix.patch && git apply -R`) is not
applicable to a claim-only ALREADY-FIXED closure — there is no fix of mine to
revert — so the negative control above (restore the reported defective
behavior, observe RED at the exact assertion, restore, observe GREEN) is the
equivalent evidence, recorded with both exit codes.

## Self-check

- Regression test FAILS with the defect restored and PASSES with correct
  code: negative control above — test exit 8 (`UndoBoundsTest.cpp:307`,
  Actual 1 vs Expected false) with `reversible: true` hard-coded; exit 0
  (16 passed) restored. No product change is claimed.
- Deterministic: no sleeps, wall-clock or races in the regression slot.
  `loweringCapAfterEvictionsCannotBeUndone` uses `shipCaps()`, `setWindow(0)`
  (coalescing off), `distinctSteps(2, 140)` (two tempo steps that cannot
  coalesce), then `control.set_undo_depth {steps: 1}`. The `dropped > 0`
  precondition is asserted (:300) before the verdict is read.
- At the cause / complete: the fix lives in the handler itself
  (`ControlCommandsUndo.cpp:178-201`), covering both caps through one delta.
  The registry additionally downgrades a no-step journal claim
  (`ControlRegistry.cpp:662-668`) and `stampContract` refuses an
  irreversible-class claim (`:694-701`); neither path can re-introduce the
  overstatement for this command (class Snapshot, applies=command keeps the
  handler's per-call verdict).
- No collateral damage: caps are not persisted project state (wire-visible
  JSON only); no saved data changes; old projects load exactly as before.
  No limit or check was added in this unit.
- ALREADY-FIXED evidence: file:line citations above, plus commit
  `517e017633` in this branch's history and the RED/GREEN runs.
- Realtime: no product change; nothing new runs on the audio thread.
- Undo honesty: a drop-eviction cap change records `reversible: false` and
  `control.undo` refuses typed (`ControlCommandsControl.cpp:427-428`) rather
  than restoring only the caps; a no-drop change stays one honest undo step
  (`UndoBoundsTest.cpp:244-247`).

## Other findings

- Pre-existing, out of scope for this finding (noted by the scout, confirmed
  by reading): in `handleSetUndoDepth` (`ControlCommandsUndo.cpp:158-173`) the
  steps cap is applied before the bytes cap is validated, so a refused bytes
  value would return `capRefused` with no transaction despite the steps cap
  (and any eviction it caused) already applied. Through the wire this is
  currently unreachable: `dispatch` schema-validates both args against the
  declared ranges (`ControlRegistry.cpp:255-259`, schema at
  `ControlCommandsUndo.cpp:272-275`) before the handler runs, and the journal
  setters enforce the same ranges (`ProjectJournalBounds.cpp:71`, `:86`).
  A direct in-process `invoke` still goes through the same validation. Left
  unchanged: this unit's scope is the reversibility verdict only.
