FIXED

Cluster: new-p14-43-port — "Port: rack.macro_set may create several undo steps for one call"

## Verdict evidence

REAL. Two defects in the macro write family each created several journal steps for one call:

1. Forward double-checkpoint (`src/core/RackMacros.cpp:360-364`, before fix): `RackMacros::apply` called `model->addJournalCheckPoint()` explicitly and then `model->setValue(written, false, journalWrites)`, and `AutomatableModel::setValue` (`src/core/AutomatableModel.cpp:508`) checkpoints again when `journal` is true. One `rack.macro_set` driving two parameters therefore pushed 5 journal steps (2 explicit + 2 from setValue + 1 action), measured with temporary journal instrumentation (removed before submission): serials 5,6 for one model and 7,8 for the other, then action serial 9 — all relying on `ControlRegistry::runHandler`'s `mergeCheckpointsSince` (`src/core/ControlRegistry.cpp:554`) to fold them into one visible step. The header contract (`include/RackMacros.h:191-194`) promises "a journal checkpoint of every model it writes" — one per model, not two.

2. Replay journalling (`src/core/ControlRackSupport.cpp:218`, before fix): `writeMacroAssignments` — the undo/redo replay for both `rack.macro_set` and `rack.macro_set_pair` — called `model->setValue(entry.second)` with the default `journal=true`. `ProjectJournal::undo()`/`redo()` run actions with journalling still on, and the GUI's Ctrl+Z (`src/gui/MainWindow.cpp:1793`, `Engine::projectJournal()->undo()` direct) has no registry merge around it. For the pair step (action-only, no object captures) each replayed write pushed a fresh checkpoint: one GUI undo of a pair call left depth 6 where 4 was correct (measured, test-8.log), the extra steps restoring single parameters on later Ctrl+Z presses, and each push also clears the redo stack mid-replay (`src/core/ProjectJournal.cpp:271`). For `rack.macro_set` the fitted-value guard usually masks this because the merged step's object captures were already restored — except when one macro binds the same parameter twice, where the second replay write differs and pushes.

The in-process `control.undo` path masked defect 2 because its own `runHandler` merge folds replay pushes back into one step, which is why the existing suite never saw it.

## Fix

- `src/core/RackMacros.cpp` — removed the explicit `addJournalCheckPoint()`; `setValue(..., journalWrites)` is the one checkpoint per written model (and it is skipped when the fitted value is unchanged, which the explicit call was not).
- `src/core/ControlRackSupport.cpp` — replay writes now pass `journal=false`: `model->setValue(entry.second, false, false)`. `lastTouched` still updates (it does not depend on the journal flag, `src/core/AutomatableModel.cpp:506-518`), matching the pair path's documented behaviour.

Siblings checked: `rack.macro_set_pair` passes `journalWrites=false` already and is unchanged forward; its replay goes through the same `writeMacroAssignments`, now fixed. Direct `RackMacros::apply` callers (tests only) now get exactly one checkpoint per changed model. No other caller of `writeMacroAssignments` exists. No control commands added; nothing on the audio thread touched (macros are control-thread only); old projects unaffected (no persisted format change).

## Round 3: repeated-target undo ordering

QA's round-2 review (`63339df9a6`) added per-call-site `std::reverse` patches and the tests `repeatedTargetRestoresOriginalValue` / `pairRepeatedTargetRestoresOriginalValue`: a macro binding the same parameter twice undid to the intermediate value (50) instead of the original (10). This round replaces those call-site patches with the diagnostic checkpoint's canonicalization inside `applyMacroValue` (`src/core/ControlCommandsRackMacroPair.cpp`, the sole builder shared by `rack.macro_set` and `rack.macro_set_pair`): undo/redo `parameters` collapse to one entry per resolved parameter (chain/effect/parameter identity, as in `sameResolvedParameter`), keeping the first previous and the last written in first-occurrence order. Forward writes and the `writes` JSON report stay per-write and unchanged; the three `std::reverse` call-site patches (one in `ControlCommandsRackMacros.cpp`, two in `ControlCommandsRackMacroPair.cpp`) are removed (and the now-unused `<algorithm>` include in `ControlCommandsRackMacros.cpp`). Repeated-target undo then writes the single original value, order-independent of journal object-capture restore (`src/core/ProjectJournal.cpp:156`). The read-only helpers `macroAppliedChanged`/`macroPairChanged` keep working on the collapsed vectors (undo/redo stay parallel by construction).

Round-3 commands (logs in the r3 run log folder):

- QA base with only its reverse patches reverted (`git apply -R qa-reverse.patch`): `./RackMacrosTest repeatedTargetRestoresOriginalValue pairRepeatedTargetRestoresOriginalValue > .../r3/logs/test-2.log 2>&1` EXIT=2 — both FAIL, actual 50 expected 10 (`RackMacrosTestParts1.h(468)` / `(440)`).
- With canonicalization: build EXIT=0 (`build-3.log`); `./RackMacrosTest repeatedTargetRestoresOriginalValue pairRepeatedTargetRestoresOriginalValue oneMacroSetIsOneUndoStep oneMacroPairIsOneUndoStep > .../r3/logs/test-3.log 2>&1` EXIT=0.
- Full family EXIT=0 (`test-4.log`); `zene` rebuild EXIT=0 (`build-8.log`); family re-run EXIT=0 (`test-8.log`); gates EXIT=0, all PASS (`gates-1.log`).
- Honest RED for this round: a plain revert of the round-3 delta restores QA's reverse patches, which also pass, so RED was proven against the QA parent (`423492fdda`): product files checked out at that base, rebuild EXIT=0 (`build-6.log`), `./RackMacrosTest repeatedTargetRestoresOriginalValue pairRepeatedTargetRestoresOriginalValue > .../r3/logs/test-6.log 2>&1` RED_EXIT=2 (actual 50, expected 10, both tests). GREEN after re-applying the fix: GREEN_EXIT=0 (`test-7.log`).

## Regression tests

Added to `tests/src/core/RackMacrosTest.cpp` / `RackMacrosTestParts2.h`:

- `oneMacroSetIsOneUndoStep` — one `rack.macro_set` driving two parameters: depth +1 forward, and GUI-direct `journal->undo()`/`redo()` move depth by exactly one with correct macro/parameter values, including a second undo after redo.
- `oneMacroPairIsOneUndoStep` — the pair sibling on the same direct path: depth +1 forward, exactly one step undone/redone with correct values, no phantom steps.

Commands and EXIT codes (logs in the run log folder):

- Build test (first RED attempt, pair test not yet written): `cmake --build build --target RackMacrosTest -j4 > .../logs/build-2.log 2>&1` EXIT=0; `./RackMacrosTest oneMacroSetIsOneUndoStep` (from `build/tests`) EXIT=0 — the macro_set-only assertion passed pre-fix, as predicted by the fitted-value guard analysis.
- RED (pair, pre-fix): `./RackMacrosTest oneMacroPairIsOneUndoStep > .../logs/test-8.log 2>&1` EXIT=1 — `FAIL! ... Actual (journal->undoDepth()): 6 Expected (before): 4` at `RackMacrosTestParts2.h(409)`.
- Fix applied; build EXIT=0 (`build-9.log`); `./RackMacrosTest oneMacroSetIsOneUndoStep oneMacroPairIsOneUndoStep > .../logs/test-9.log 2>&1` EXIT=0.
- Full family with fix: `ctest -R '^RackMacrosTest$' --output-on-failure > .../logs/test-10.log 2>&1` (from `build/tests`) EXIT=0.
- Procedure 4b RED proof: `git diff -- src/core/RackMacros.cpp src/core/ControlRackSupport.cpp > .../logs/fix.patch` EXIT=0; `git apply -R .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-11.log`); `./RackMacrosTest oneMacroPairIsOneUndoStep > .../logs/test-11.log 2>&1` RED_EXIT=1 (depth 6 vs 4 again). Then `git apply .../logs/fix.patch` EXIT=0; rebuild EXIT=0 (`build-12.log`); `./RackMacrosTest oneMacroPairIsOneUndoStep > .../logs/test-12.log 2>&1` GREEN_EXIT=0.
- `cmake --build build --target zene -j4 > .../logs/build-13.log 2>&1` EXIT=0; family re-run EXIT=0 (`test-13.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` EXIT=0 — all PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

No wall-clock timing in the tests: coalescing window set to 0, depths read synchronously from the journal.

## Self-check

- RED/GREEN with exit codes: product change reverted via `git apply -R fix.patch` (EXIT=0), rebuild EXIT=0, `./RackMacrosTest oneMacroPairIsOneUndoStep` RED_EXIT=1 (`test-11.log`: depth 6 vs expected 4); patch re-applied (EXIT=0), rebuild EXIT=0, same command GREEN_EXIT=0 (`test-12.log`). Neither test uses `QSKIP`/`QEXPECT_FAIL`. Round 3: RED against the QA parent base (`423492fdda`) RED_EXIT=2 for both repeated-target tests (`test-6.log` in r3 logs: actual 50, expected 10), GREEN_EXIT=0 with the canonicalization (`test-7.log`); the intermediate revert of only the round-3 delta correctly passed, since it restores QA's reverse patches (`test-5.log`).
- Deterministic: no sleeps or wall-clock reads. The coalescing window is set to 0 (`control.set_undo_coalescing`), and all assertions read journal depth/values synchronously after each call. Window arithmetic uses the fixture's exact binary-representable values (0..100 / -100..100 parameters).
- Cause and siblings: both macro write paths fixed — forward checkpointing in `RackMacros::apply` and replay journalling in `writeMacroAssignments` (shared by `rack.macro_set` and `rack.macro_set_pair`). Every caller of `RackMacros::apply` (only `applyMacroValue`, `src/core/ControlCommandsRackMacroPair.cpp:60`, plus tests) and of `writeMacroAssignments` (only the two macro handlers) was checked; the pair's `journalWrites=false` forward behaviour is unchanged.
- No collateral damage: no persisted format change, no new limits or checks; `lastTouched` behaviour preserved (independent of the journal flag); full `RackMacrosTest` family passes (`ctest -R '^RackMacrosTest$'` EXIT=0) and `zene` rebuilds EXIT=0.
- Verdict is FIXED (not ALREADY-FIXED/FALSE-POSITIVE), so the code-citation item does not apply; evidence is above.
- Sibling commands in `ControlCommandsRackMacros.cpp` / `ControlCommandsRackMacroPair.cpp`: `rack.macro_set` and `rack.macro_set_pair` are the only handlers that call `applyMacroValue`/`writeMacroAssignments`, and both go through the canonicalized builder now — consistent. `rack.macro_add`, `rack.macro_remove`, `rack.macro_target_add`, `rack.macro_target_remove` mutate the macro list/targets but never build a `MacroRestore` or replay parameter writes (their undo steps call `addMacro`/`removeMacro`/`addTarget`/`removeTarget`/`insertMacro`/`insertTarget`); unaffected by the parameter-collapse and by round 2's replay-journalling fix. `rack.add_chain`, `rack.get_state`, `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`, `rack.layer_zone_add`, `rack.layer_zone_remove`, `rack.layer_zone_set`, `rack.layers` live in other files (`ControlCommandsRack.cpp`, `ControlCommandsRackLayers.cpp`, zones) and share no code with this change beyond the untouched `resolveRack*` helpers; unaffected. The full `RackMacrosTest` family (which covers macro add/remove/target add/remove refusals and state reporting) passes EXIT=0.

## Other findings

- (Round 2's repeated-target note is now fixed — see "Round 3" above; QA's tests cover it.)
