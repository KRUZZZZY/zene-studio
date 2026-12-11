FIXED

# cluster new-p20-30 - a nested edit without a descriptor could escape reversibility checks

## Verdict evidence

REAL, reproduced and fixed.

- `src/core/ControlRegistry.cpp:399` (pre-fix): `foldsIntoEnclosingStep` counted a nested
  edit only when its `result` contained `__transaction`. A changed mutating child with no
  descriptor returned `changed=true` (a journal step was pushed) but did not increment
  `m_foldedNestedRecords`, so `markFoldedNestedChanges` saw `folded == foldedBefore` and
  left the outer record's `reversible:true` intact.
- `control.undo` (`src/core/ControlCommandsControl.cpp:387`, `undoByCommand`) dispatches a
  record whose inverse `applies` is `command` without touching the journal, so the outer
  record claimed reversibility while the child's change stayed in place after undo.

Fix (smallest, at the cause):

- `foldsIntoEnclosingStep` now counts every changed nested mutation
  (`mutating && changed && enclosedByMutating`), descriptor or not; the `result` parameter
  and its `__transaction` test are gone.
- `markFoldedNestedChanges`: when the outer handler supplied no descriptor at all, it now
  stamps an empty `{before, inverse}` descriptor carrying `reversible:false` and the folded
  mechanism, so `recordTransactionOf` records `irreversible` instead of re-deriving a
  journalled-true-inverse claim that covers a step whose inverse does not undo the child.
  The `covers_nested` whole-session checkpoint (`script.run`, Q050-044) still exempts the
  stamp, unchanged.

No audio-thread, realtime, registration or control-command changes; behaviour outside this
case is unchanged.

## Regression test

`ControlRegistryFailedEditTest::foldedUndescribedNestedChangeIsNotClaimedReversible`
(tests/src/core/ControlRegistryFailedEditTest.cpp): a mutating outer whose inverse is
`applies:command` runs a mutating child that pushes a journal action but returns no
`__transaction`. It asserts the single record is `reversible:false`, names the folded
mechanism, and that `control.undo` refuses typed `irreversible`.

The test initially lived in `ControlRegistryNestingTest.cpp`; that file was already at 497
code lines (limit 500, not in the baseline), so +40 lines regressed the file-length ratchet
(gates-1.log, gates-2.log, both EXIT=1, file-length FAIL "new file over 500 lines ... (537)").
It was moved, unchanged in assertions, to `ControlRegistryFailedEditTest.cpp` (399 -> 439
lines), the other registry bookkeeping suite. No gate or baseline was touched.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-30.r1/logs`.

RED (test before fix, in the nesting suite first):
- `cmake --build build --target ControlRegistryNestingTest -j4` (build-3.log) EXIT=0
- `ctest -R ControlRegistryNestingTest --output-on-failure` (test-red-1.log) EXIT=8 -
  `foldedUndescribedNestedChangeIsNotClaimedReversible() '!record.value(...reversible...).toBool()' returned FALSE`

GREEN after the fix:
- `cmake --build build --target ControlRegistryNestingTest -j4` (build-4.log) EXIT=0
- `ctest -R ControlRegistryNestingTest --output-on-failure` (test-green-1.log) EXIT=0

4b proof (product-only revert/reapply, final test location):
- `git diff -- src/core/ControlRegistry.cpp > .../fix.patch` EXIT=0; `git apply -R .../fix.patch` EXIT=0
- rebuild (build-revert3.log) EXIT=0; `ctest -R ControlRegistryFailedEditTest` (test-red-3.log) EXIT=8 -
  the new test FAILs on `reversible`, all 11 others pass
- `git apply .../fix.patch` EXIT=0; rebuild incl. `zene` (build-reapply3.log) EXIT=0
- `ctest -R "ControlRegistryFailedEditTest|ControlRegistryNestingTest|ControlRegistryTest|ReversibilityUndoTest|ReversibilityContractTest|ScriptDawModelUndoStepTest"` (test-green-4.log) EXIT=0, 6/6 passed

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-3.log) EXIT=0 - RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS)

An earlier sibling build named a non-existent `ScriptRunTest` target (make exit 2,
build-siblings.log); the real suite is `ScriptDawModelUndoStepTest`, built and run above.

## Round 2 re-verification (r2 session)

The fix commit `e67bbc40cc` was already on this branch from round 1; round 2 re-ran the
whole proof against this run's log folder (`.../runs/new-p20-30.r2/logs`), product code
unchanged:

- `cmake --build build --target ControlRegistryFailedEditTest ControlRegistryNestingTest ControlRegistryTest ReversibilityUndoTest ReversibilityContractTest ScriptDawModelUndoStepTest -j4` (verify-build-1.log) EXIT=0
- `git diff e67bbc40cc^ e67bbc40cc -- src/core/ControlRegistry.cpp > .../r2/logs/fix.patch` EXIT=0; `git apply -R .../r2/logs/fix.patch` EXIT=0
- rebuild (build-red.log) EXIT=0; `ctest -R ControlRegistryFailedEditTest --output-on-failure` from `build/tests` (test-red.log) EXIT=8 - only `foldedUndescribedNestedChangeIsNotClaimedReversible` FAILs (`reversible` returned TRUE), other 11 pass
- `git apply .../r2/logs/fix.patch` EXIT=0; rebuild incl. `zene` (build-green.log) EXIT=0
- `ctest -R "ControlRegistryFailedEditTest|ControlRegistryNestingTest|ControlRegistryTest|ReversibilityUndoTest|ReversibilityContractTest|ScriptDawModelUndoStepTest" --output-on-failure` (test-green.log) EXIT=0, 6/6 passed
- `python3 .../feature_check.py <worktree>` (gates.log) EXIT=0 - RESULT: PASS
- `python3 .../submit_check.py <worktree> new-p20-30` (submit-check.log) EXIT=0 - PASS, no FAIL

## Self-check

- ZENE_FEATURE_PROOF: `docs/qwen-fixes-2026-10/cluster-new-p20-30.md` exists, first line `FIXED`.
- ZENE_FEATURE_TEST: regression test exists, fails without the fix (EXIT=8, r1 test-red-3.log and r2 test-red.log) and passes with it (EXIT=0, r1 test-green-4.log and r2 test-green.log). Deterministic - a journal flag action, no timing, sleeps or races.
- ZENE_FEATURE_REG: `src/core/ControlRegistry.cpp` and `tests/src/core/ControlRegistryFailedEditTest.cpp` are both already registered (tests/fork-sources.txt; fork-sources gate PASS in r2 gates.log). No new files, no header changes.
- ZENE_FEATURE_GATES: feature_check.py EXIT=0, RESULT: PASS (r1 gates-3.log, r2 gates.log). No gate, assertion or ratchet weakened; the file-length regression was avoided by test placement, not by editing the gate or baseline.
- ZENE_FEATURE_RED: revert run EXIT=8 (r2 test-red.log), reapply run EXIT=0 (r2 test-green.log); both recorded above with commands.
- ZENE_FEATURE_SCOPE: diff is `src/core/ControlRegistry.cpp` (foldsIntoEnclosingStep + markFoldedNestedChanges) and the one new test. No control commands added, nothing on the audio thread, undo stays one honest step (the record now refuses instead of pretending). Siblings checked: `recordCall`'s wrapper path (`enclosedByWrapper`, held nested records) and the `covers_nested` exemption both consume the same count and were exercised by the passing NestingTest/ScriptDawModelUndoStepTest family in r2 test-green.log.
- Mach-O/x86_64-lipo gate skipped: this is a Windows/NEON macOS CI leg unrelated to this Linux change; not run here.
- Collateral: no saved-data format, limit or check changed; the only new behaviour is that a record which previously claimed reversibility for a folded undescribed nested change now honestly reports irreversible. No other callers legitimately exceed anything new - no limit was added.

## Other findings

None.
