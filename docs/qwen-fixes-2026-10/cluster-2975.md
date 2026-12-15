ALREADY-FIXED

# Cluster 2975 — a failed Lua script leaves edits with no transaction record

The finding's premise ("returns an error immediately when `runFile()`/`runString()` fails, and only adds the transaction payload on success") does not match this branch.

## Evidence (file:line, this branch at 8e48d6bd35)
- `src/core/ControlCommandsScript.cpp:293-356` (`scriptRun`): the failure path (`result != Ok`, :336-349) runs after `engine->processCommands()` and `finishScriptCheckpoint`, and when `checkpoint.pushed` it adds `__transaction` (`scriptTransaction(checkpoint)`, :346) to the failed result and says in the message that the edits made before failing are ONE undo step (:344).
- `src/core/ControlRegistry.cpp:392-396` (`countsAsChangedResult`): a failed `script.run` that left a journal step and carries `__transaction` counts as a change, so `recordCall` -> `recordTransactionOf` (:602-672) records it (reversible snapshot, `control.undo` restores the pre-script project).
- The reply never carries `__transaction` for ANY command: `control::finishResult` strips it (`src/core/ControlSchema.cpp:245`; tests/src/core/ControlResultSchemaTest.cpp:116). The transaction lives in the registry's record, which is what the finding asks for ("report ... undo information"). Adding a result object to a typed error would change the closed wire error contract, so it is not done.
- The fix landed in commit 471a1c3409 ("record failed script checkpoint transaction", cluster Q050-044), an ancestor of HEAD (`git merge-base --is-ancestor 471a1c3409 HEAD` -> 0), with test `SessionCheckpointTest::aFailedScriptStepIsRecordedAboveAnIrreversibleCommand` (tests/src/core/SessionCheckpointTest.cpp:341): script does `zene.command('track.add', ...)` then `error(...)`; asserts the edit stays, the `script.run` record is `reversible`, and one `control.undo` restores the exact project. Sibling `aScriptThatFailsHalfWayStillLeavesOneUndoStep` covers the same path.

## Commands (logs in the run log folder)
- `cmake --build build --target zene SessionCheckpointTest -j4 > logs/build-1.log` -> EXIT=0
- `cd build/tests && ctest -R SessionCheckpointTest --output-on-failure > logs/test-1.log` -> EXIT=0 (1/1 passed); `-V` run (logs/test-2.log) shows `PASS : SessionCheckpointTest::aFailedScriptStepIsRecordedAboveAnIrreversibleCommand()`.
- Mutation proving the existing test catches the bug (temporary edit, restored with `git checkout`; diff saved as logs/fix.patch): `countsAsChangedResult` changed to `return result.ok;`. `cmake --build ... > logs/build-2.log` EXIT=0; `ctest -R SessionCheckpointTest` (logs/test-3.log) EXIT=8, 2 FAILED slots: `aScriptThatFailsHalfWayStillLeavesOneUndoStep` and `aFailedScriptStepIsRecordedAboveAnIrreversibleCommand` (the failed script's edit is taken back and no record is left). Restored, rebuilt (logs/build-3.log, EXIT=0), `ctest` (logs/test-4.log) EXIT=0.
- No product change was made; the commit holds only this report.

## Self-check
- Red/green: the pre-existing test fails with the fix reverted (test-3.log EXIT=8, 2 slots FAILED) and passes with it (test-4.log EXIT=0); see Commands. No new test was added (claim-only closure; the existing regression covers the finding exactly).
- Deterministic: the test drives `ControlRegistry::invoke` with inline Lua and an in-process journal; no timers, sleeps or threads. Wall-clock is not involved.
- Cause/completeness: the cause (failure path dropping the transaction) is handled in ControlCommandsScript.cpp:342-347 plus ControlRegistry.cpp:392-396; the only other path into `scriptRun` is the same handler for `path` and `source` (`runWithBudget`, :211-235), so both runFile and runString failures share it.
- Collateral: no product change in this session, so saved projects and other callers are unchanged.
- ALREADY-FIXED evidence: ControlCommandsScript.cpp:336-349, ControlRegistry.cpp:392-396, ControlSchema.cpp:245 (reply strips `__transaction` by design for every command), commit 471a1c3409 (ancestor of HEAD).

Delegation: DeepSeek ran the first build + `ctest` (build-1/test-1/test-2). Haiku was unavailable. The mutation red/green runs were done by me because DeepSeek's logs landed in a read-only/hidden path I could not read back.

## Other findings
None.
