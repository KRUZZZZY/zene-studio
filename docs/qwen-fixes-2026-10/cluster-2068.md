FALSE-POSITIVE

# Cluster 2068: `range.delete` with ripple `all` "uses separate undo checkpoints"

## Verdict

The finding is accurate about the code in isolation and wrong about the outcome. `deleteRange` does push two
journal checkpoints: `beginEdit` for the covered tracks (`src/core/ControlCommandsRange.cpp:121`) and
`rippleOthers` for the rippled others (`src/core/ControlCommandsRange.cpp:244`). That is not an undo defect,
because the command registry folds every checkpoint a handler pushes into one step before the call returns.
One `control.undo` restores the covered tracks and the others together, so the arrangement is never left
half-restored.

## Evidence

- `src/core/ControlRegistry.cpp:487` records `serialBefore = journal->topStepSerial()` before the handler runs.
- `src/core/ControlRegistry.cpp:541` calls `journal->mergeCheckpointsSince(serialBefore)` after it, for every
  mutating command, `range.delete` included.
- `src/core/ProjectJournal.cpp:367-426` (`mergeCheckpointsFrom`) merges the window into ONE `CheckPoint`. For
  each object the earliest capture wins, which is the state before the command. Its two callers are
  `mergeCheckpointsSince` (`:430`) and the registry. `ProjectJournal.cpp:283-309` explains why N objects in a
  single checkpoint are one Ctrl+Z.
- The comment at `src/core/ControlCommandsRange.cpp:238` ("checkpointed into the same step as the delete") and
  the file header (`:25-28`, "ONE undo step") state the contract.
- Collecting both track sets into one `addUndoStep` would change nothing observable. It would only duplicate
  what the registry already guarantees, and it would diverge from the many other commands that checkpoint in
  several places.

## Test (characterisation, passes with the product code unchanged)

`tests/src/core/RangeEditsTest.cpp`, case `rippleAllDeleteIsOneUndoStep`. It sets ripple `all`, creates a second
track with a clip at 3 bars and runs `range.delete` over 1-2 bars of the first track. Both tracks are checked
after the delete (the gap is closed on the other track), then a single `control.undo` must restore both. It
passes. No product code changed, so there is no red/green pair and step 4b does not apply. The case is kept as
a guard on the contract the finding doubts.

## Commands

See the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/2068.r1/logs/` (`build-2.log`, `test-2.log`,
`test-red-1.log`):

- `cmake --build build --target RangeEditsTest -j4` (`build-2.log` ends "Built target RangeEditsTest", with
  `RangeEditsTest.cpp.o` compiled). The binary lists `rippleAllDeleteIsOneUndoStep()` in
  `./RangeEditsTest -functions`. The EXIT code was relayed by the build helper, not read by me from a log.
- `cd build/tests && ctest -R RangeEditsTest --output-on-failure` -> `100% tests passed out of 1`
  (`test-2.log`, `test-red-1.log`). The EXIT code was likewise not read by me.
- `python3 .../feature_check.py <worktree>` -> EXIT=0, `RESULT: PASS`, all 8 gates PASS (`gates-1.log`).

## Self-check

- **Red/green with the fix reverted:** not applicable. The verdict is FALSE-POSITIVE and there is no product
  change, so there is no fix to revert. The test passes on the unchanged product code (ctest `100% tests passed`,
  `test-2.log`; the build helper reported EXIT=0 for both build and test).
- **Deterministic:** yes. No timers, sleeps or threads. It drives `range.set`, `range.delete` and `control.undo`
  through `ControlRegistry::invoke` on fixed tick values (`Bar = 192`) and compares clip spans.
- **Cause and siblings:** no fix was made. The only caller of `rippleOthers` is `deleteRange`
  (`ControlCommandsRange.cpp:258`). Every other range edit goes through `beginEdit` (`:105`), and the registry
  merge (`ControlRegistry.cpp:541`) applies to all of them equally.
- **Collateral damage:** none. No product file, saved-data format or limit was touched.
- **FALSE-POSITIVE contract:** `ControlRegistry.cpp:487` (mark) and `:541` (`mergeCheckpointsSince`), plus
  `ProjectJournal.cpp:367-426` (`mergeCheckpointsFrom`, earliest capture per object wins, one `CheckPoint`
  pushed). Undo behaviour was also confirmed by the test.

No skips were added to the test, and the new case has CCN 1.

## Delegation

Haiku built `RangeEditsTest` and ran its ctest family. I read the logs and listed the test functions in the
built binary myself, to confirm that the new case was compiled in.
