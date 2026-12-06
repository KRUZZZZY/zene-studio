FIXED

# Cluster 4039: Failed handlers can leave unrecorded project changes

4039: FIXED

## Decision: REAL

- `src/core/ControlRegistry.cpp` `ControlRegistry::runHandler` (before the fix, around line 503) called
  `journal->mergeCheckpointsSince(serialBefore)` on every exit, so everything a handler pushed became one undo
  step whether or not it succeeded. The `step` it then took (`produced != serialBefore`) could also be coalesced
  into the previous command's step (`coalesceStepOf`).
- `changed` needs `countsAsChangedResult(...)` (`src/core/ControlRegistry.cpp:392-396`), and that is
  `result.ok` (script.run is the one documented exception). A failed call is therefore never recorded
  (`recordsItsOwnStep`, `:376`).
- The result: a mutating handler that writes and then returns a failure, or throws (`runHandlerGuarded` turns a throw
  into a failure), leaves its partial change in the project. The journal also keeps an undo step that no transaction
  describes, and the caller is told the command failed. RED shows it for an action step, a real model write (the song
  tempo stays 150, expected 140), a throwing handler, a failed call after a successful one, and a failed nested call.

The earlier SKIPPED-SCOPE note said that rolling back "means undoing model writes the registry never made". The
journal already holds the before-state of every object in the step, and the closures for every action. So the merged
step is exactly the inverse of what the failed handler did, and the registry can take it back without changing any
handler.

## Fix (at the cause, 3 product files)

- `include/ProjectJournal.h` / `src/core/ProjectJournalStructural.cpp`: new `ProjectJournal::rollBackTopStep()`.
  It pops the newest step and restores its objects (`restoreStep`, the same order `undo()` uses). Then it runs the
  step's undo actions in reverse push order, drops the redo capture, and reports `Change::Undo`.
  `undo()` itself was unsafe here for two reasons:
  - it `continue`s past a step that restores nothing (`src/core/ProjectJournal.cpp:162`), which would undo the
    unrelated step below;
  - it pushes a redo entry for an edit that, as far as the caller knows, never happened.
- `src/core/ControlRegistry.cpp`: new helper `settledStepSerial()`. It runs after the merge and before coalescing,
  and is called from `runHandler` in place of `journal->topStepSerial()`. If a **mutating** call left a step
  (`produced > serialBefore`) and does not count as changed, it rolls that one step back and returns `serialBefore`.
  After that, step is 0, nothing coalesces and nothing is recorded.
  - Unchanged: a successful call, a non-mutating wrapper, `script.run`'s documented "error but kept its step" case
    (still decided by the same `countsAsChangedResult`), and a handler that moved the stack down (control.undo:
    `produced < serialBefore`, left exactly as before).
- Siblings checked:
  - The lock refusal (`lockedOut`) returns before the handler runs, so it pushes nothing.
  - A nested failing call rolls back only its own merged window. The enclosing mutating call keeps its step and its
    one record (test 5).
  - `rollbackBounceEdit` (`src/core/RenderQueueBounce.cpp:92`) already takes its own step back inside the handler,
    so `produced == serialBefore` and there is no second rollback.
- Realtime: the journal and registry run only on the UI/agent side ("Neither the bounds nor the merge touch the audio
  thread", `include/ProjectJournal.h`). No audio-thread code changed. No control command was added. Undo stays one
  honest step: a failed call leaves no step, and the step below is untouched (test 4).
- Saved data: nothing in the file format or load path changed.

## Regression test

`tests/src/core/ControlRegistryFailedEditTest.cpp` (new, registered in `tests/CMakeLists.txt`,
`tests/fork-sources.txt` and `tests/all-sources.txt`) covers:
`failedActionEditIsRolledBack`, `failedModelWriteIsRolledBack`, `throwingHandlerAfterWriteIsRolledBack`,
`earlierStepSurvivesFailedEdit`, `nestedFailedEditIsRolledBackOuterKept`, and `succeededEditKeepsItsStep` (control
case). It is deterministic: no timing, sleeps or threads.

Test matrix:
- normal path: test 6.
- failure: tests 1 and 2.
- exception: test 3.
- stack below a failure: test 4.
- nesting: test 5.
- script.run failure: unchanged branch, covered by the existing family run.
- audio thread: not involved.
- platform: plain Qt/C++20, no platform API.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4039.r1/logs`)

| Step | Command | EXIT |
|---|---|---|
| regen build system | `cmake --build build --target cmake_check_build_system -j4` (build-2-regen.log) | 0 |
| RED build (test only, product unchanged) | `cmake --build build --target ControlRegistryFailedEditTest -j4` (build-3.log) | 0 |
| RED run | `cd build/tests && ctest -R '^ControlRegistryFailedEditTest$' --output-on-failure` (test-1-red.log) | 8 |
| GREEN build, every target including the header in the family | `cmake --build build -j4 --target zene ControlRegistryTest ... JournalBeginGuardTest` (build-4-green.log, 28 targets) | 0 |
| GREEN run | `cd build/tests && ctest -R '^ControlRegistryFailedEditTest$' --output-on-failure` (test-2-green.log) | 0 |
| family | `cd build/tests && ctest -R 'ControlRegistry\|Undo\|Journal\|ControlEventHub\|ControlSuccessPaths\|ScriptRun\|SessionCheckpoint\|RenderQueue' -j4 --output-on-failure` (test-3-family.log): 28/30 passed; ControlSuccessPathsTest and ControlSuccessPaths failed, both pre-existing (see below) | 8 |
| 4b revert | `git diff -- include/ProjectJournal.h src/core/ControlRegistry.cpp src/core/ProjectJournalStructural.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build -j4 --target zene ControlRegistryFailedEditTest ControlSuccessPathsTest` (build-6-red.log) | 0 |
| 4b RED run | `cd build/tests && ctest -R '^ControlRegistryFailedEditTest$' --output-on-failure` (test-4-red.log): `Totals: 3 passed, 5 failed`; e.g. `FAIL! failedActionEditIsRolledBack() '!flag' returned FALSE. (the failed call's change was left in the project)` | 8 |
| unrelated failures without the fix | `cd build/tests && ctest -R '^(ControlSuccessPathsTest\|ControlSuccessPaths)$' --output-on-failure` (test-5-red-successpaths.log): the same `QDir().mkpath(...) returned FALSE` / template-write / midiexport failures | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build -j4 --target zene ControlRegistryFailedEditTest ControlSuccessPathsTest` (build-7-green.log) | 0 |
| 4b GREEN run | `cd build/tests && ctest -R '^ControlRegistryFailedEditTest$' --output-on-failure` (test-6-green.log); `-V` rerun (test-6-green-verbose.log): `Totals: 8 passed, 0 failed` | 0 |
| gates (test file untracked) | `python3 .../feature_check.py <worktree>` (gates-1.log): fork-sources / all-sources-reproduce FAIL because the recipe is `git ls-files` | 1 |
| gates (after `git add` of the test) | same (gates-2.log): every row PASS, `RESULT: PASS` | 0 |

## Round 2: a bound evicted part of a failed call's window (review: not-fixed)

**Point raised:** `ProjectJournal::trimUndoStack()` (`src/core/ProjectJournalBounds.cpp`) runs after EVERY push
(e.g. `addJournalAction`, `src/core/ProjectJournal.cpp:327`), and the count cap can be 1
(`setMaxUndoStates`, `:69`). So a handler that pushes two checkpoints under a cap of 1 (or a tight byte budget) lost
the first one before `runHandler` merged the window (`src/core/ControlRegistry.cpp`, `mergeCheckpointsSince`). The
rollback, and the undo of a SUCCESSFUL call, then restored only the surviving part. Confirmed: RED
`failedEditUnderCountCapIsRolledBackWhole` gives `tempo is 150 after the failed call, was 140`.

**Fix:** an eviction hold covers a mutating call's in-flight steps until the call is settled.
- `ProjectJournal::holdEvictionAfter(serial)` / `releaseEvictionHold(previousFloor)` (`include/ProjectJournal.h`,
  `src/core/ProjectJournalBounds.cpp`):
  - While a hold is open, `trimUndoStack()`'s FIFO stops at the first step whose serial is above the floor. Steps at
    or below it (everything from before the call) are evicted exactly as before.
  - Holds nest, and the lowest floor wins.
  - Closing the last hold re-applies both bounds once, to the settled stack, under a `StackChangeNotice`.
- `EvictionHold` (RAII, `src/core/ControlRegistry.cpp`): opened in `runHandler` for a mutating call right after
  `serialBefore` is taken. It is released after the merge, the failed-call rollback and coalescing, so the bounds
  then apply to the one step the call left. The destructor releases it on any other exit.
- Siblings:
  - The byte loop's "keep the newest step" rule is unchanged, and so is `setMaxUndoStates`/`setMaxUndoBytes`
    trimming outside a call.
  - `control.set_undo_depth` lowering the cap inside its own call still evicts every older step at once: its window
    is empty, so nothing is held.
  - Non-mutating wrappers take no hold. Each mutating command they run takes its own.
  - `Engine::s_projectJournal` is created once (`src/core/Engine.cpp:71`), so the held pointer is the one `runHandler`
    already used.
- Bounded overshoot: during one call the stack can exceed the cap by that call's own pushes, the same amount a
  single merged step holds. It is trimmed when the call settles.
- Successful calls under a tight bound change too. They now keep their whole window, so their one undo restores
  everything (`succeededEditUnderCountCapUndoesWhole`). Before, that undo was a partial step. `evictedSteps()` no
  longer counts in-flight checkpoints that were merged away anyway.

**New regression cases** in `tests/src/core/ControlRegistryFailedEditTest.cpp`. Each handler first writes the song
tempo (a journalled model write, checked to push a step), then pushes a flag action, so that is two journalled
changes:
- `failedEditUnderCountCapIsRolledBackWhole`: `setMaxUndoStates(1)`, fails. Both changes are restored, no step
  above `serialBefore` remains, there is no redo entry and there is no transaction.
- `failedEditUnderByteBudgetIsRolledBackWhole`: the same under `setMaxUndoBytes(1)`.
- `succeededEditUnderCountCapUndoesWhole`: cap 1, succeeds, and one `undo()` restores both changes.

The bounds are restored in `cleanup()` even when an assertion fails.

### Round 2 commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/4039.r2/logs`)

| Step | Command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build -j4 --target ControlRegistryFailedEditTest` (build-1-red.log) | 0 |
| RED run | `cd build/tests && ctest -R '^ControlRegistryFailedEditTest$' -V` (test-1-red.log): `Totals: 8 passed, 3 failed` | 8 |
| GREEN build, `zene` + 27 family targets including every includer in the family | `cmake --build build -j4 --target zene ControlRegistryTest ... JournalBeginGuardTest` (build-2-green.log) | 0 |
| GREEN run | `ctest -R '^ControlRegistryFailedEditTest$' -V` (test-2-green.log): `Totals: 11 passed, 0 failed` | 0 |
| family | `ctest -R 'ControlRegistry\|Undo\|Journal\|ControlEventHub\|ControlSuccessPaths\|ScriptRun\|SessionCheckpoint\|RenderQueue' -j4 --output-on-failure` (test-3-family.log): 28/30, only the two known environmental failures (ControlSuccessPathsTest, ControlSuccessPaths; they fail without the fix too, round 1 test-5-red-successpaths.log) | 8 |
| 4b revert | `git diff -- include/ProjectJournal.h src/core/ControlRegistry.cpp src/core/ProjectJournalBounds.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build -j4 --target zene ControlRegistryFailedEditTest` (build-3-red.log) | 0 |
| 4b RED run | `ctest -R '^ControlRegistryFailedEditTest$' -V` (test-4-red.log): `Totals: 8 passed, 3 failed`: the three cap cases, `tempo is 150 ..., was 140` | 8 |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build -j4 --target zene ControlRegistryFailedEditTest` (build-4-green.log) | 0 |
| 4b GREEN run | `ctest -R '^ControlRegistryFailedEditTest$' -V` (test-5-green.log): `Totals: 11 passed, 0 failed` | 0 |
| gates | `python3 .../feature_check.py <worktree>` (gates-1.log): every row PASS | 0 |

Round-2 delegation: Sonnet wrote the three cap cases and ran RED. Haiku ran the green build, the related tests and
the 4b revert/reapply proof. I designed and wrote the eviction hold, reviewed the test, ran the gates, and wrote the
report and the commit. DeepSeek was not used: the remaining work was smaller than a request.

## Self-check

- **Fails with the product change reverted, passes with it:** after `git apply -R logs/fix.patch` (EXIT 0) and a
  rebuild (build-6-red.log, EXIT 0), `ctest -R '^ControlRegistryFailedEditTest$'` gave EXIT 8 (`Totals: 3 passed,
  5 failed`, test-4-red.log). After `git apply logs/fix.patch` (EXIT 0) and a rebuild (build-7-green.log, EXIT 0), the
  same run gave EXIT 0 (`Totals: 8 passed, 0 failed`, test-6-green-verbose.log).
- **Deterministic:** no clock, sleep, timer or thread. The seams are commands registered on the live
  `ControlRegistry`, whose handlers push `ProjectJournal::addJournalAction` closures over local flags or call
  `Song::tempoModel().setValue` (a journalled write, and the test checks it pushed a step). The assertions read only
  the flags, the model value, `topStepSerial()`, `undoDepth()`, `canRedo()` and `transactions()`.
- **At the cause and complete:** the rollback is in the one place every control call passes through
  (`ControlRegistry::runHandler`), right after the merge and before coalescing and recording, so it covers every
  client (socket, Lua, menus) and every handler with no per-handler change. Siblings checked:
  - `countsAsChangedResult` is reused, so script.run's kept-on-error step is still decided by the same rule.
  - Non-mutating wrappers are excluded.
  - A handler that moved the stack down (`produced < serialBefore`, control.undo) is untouched.
  - A nested failing call rolls back only its own window (test 5).
  - The `lockedOut` refusal pushes nothing.
  - `rollbackBounceEdit` already rolls itself back, so `produced == serialBefore` and there is no double rollback.
  - `rollBackTopStep` follows `undo()`'s restore order but touches only the top step and leaves no redo entry.
  - Header and definition changed together. All 28 family targets plus `zene` were rebuilt (build-4-green.log, EXIT 0),
    and 28/30 of the family passed. The 2 failures also fail without the fix (test-5-red-successpaths.log, EXIT 8).
- **No collateral damage:** no load, save or file-format code changed, and no limit or check was added. Behaviour
  changes only for a mutating call that both failed and left a step, which is exactly the bug. Successful calls are
  untouched (test 6 and the family run).
- **Round 2 (bounded journal):** with only the round-2 product diff reverted, the three cap cases fail
  (test-4-red.log, EXIT 8, `8 passed, 3 failed`). Reapplied, all 11 pass (test-5-green.log, EXIT 0). They are
  deterministic: the bounds are set explicitly (`setMaxUndoStates(1)` / `setMaxUndoBytes(1)`), with no timing. The
  hold adds no limit. It only defers an existing eviction until the call is settled, so no other caller is refused.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable. The verdict is FIXED, and the evidence that the bug is
  real is RED test-4-red.log, e.g. `failedModelWriteIsRolledBack`: tempo 150, expected 140.

## Notes

- A rollback reaches the event hub as an `undo` journal event, following its `edit` event
  (`src/core/ControlEventHub.cpp:59`), so a client that tracks state from events sees the project go back.
- The handler's first push had already cleared the redo stack (`ProjectJournal::addJournalCheckPoint` →
  `m_redoCheckPoints.clear()`), so a failed call still loses whatever redo history the user had. That was already
  true before this fix. Keeping it would need staging pushes, which is a design change outside this bug.
- Concurrency: the registry and journal are single-threaded (UI thread). TSan is not run on this box, and no thread
  is added.

Delegation: Sonnet wrote the regression test, registered it, and ran the RED build and run. Haiku made three runs:
the first full-build attempt (refused by the guard, EXIT=97), the named-target green build plus the family run, and
the 4b revert/reapply build-and-run proof. I diagnosed the bug, designed and wrote the fix, reviewed the test (and
removed one fragile `canRedo` comparison), ran the gates, wrote the report and made the commit.

## Other findings

- `src/core/RenderQueueBounce.cpp:94` `rollbackBounceEdit` rolls back with `journal->undo()`. That leaves a redo
  entry for the failed bounce, and if the step restored nothing it can `continue` to the step below. It could use
  `rollBackTopStep()`. Not changed here.
- `ControlSuccessPathsTest` (`controllerFeedbackTakeoverAndTemplates`, `failedBuiltInDocument*`: `QDir().mkpath`
  returns FALSE) and `ControlSuccessPaths` (midiexport / MIDI import filter not loadable) fail on this box with and
  without the fix. They look like sandbox and plug-in environment problems; not investigated.
