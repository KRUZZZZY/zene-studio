FIXED

gui-1202-session-open-the-undo-history-panel-and--6df5d524a1d5: FIXED. "Undo to Here" now reaches the row it
names. Before this change the panel asked `control.history_jump` for a count of journal steps, and the walk spent
that count on a newer process record - `script.set_memory_budget`'s inverse is a command, and its undo records
itself (the established contract), so the next `control.undo` reversed it instead of going deeper and the project
edit underneath was never undone: measured, track count 4 where 3 was expected, with the panel reporting a
completed undo. The walk now takes the ROW the panel's list is built from (`control.transactions`), passes a
process record by its own recorded inverse, and unwinds the journal down to and including the target row's step.

## Decision and evidence

REAL. The reviewer's send-back is right and my round-1 "FALSE-POSITIVE" was wrong: the budget inverse does work
(the cap comes back), but the required workflow - "click an earlier entry and the project reverts to that state" -
failed whenever a newer process record sat above the entry. I had measured exactly that failure (round-1
`test-1-probe.log`, tracks 4 vs 3) and filed it under "Other findings" instead of fixing it.

The cause, in three places:

* `src/core/ControlCommandsControl.cpp:383-391` - `undoByCommand()` dispatches the recorded inverse "like any other
  call, so its run records its own transaction: a second control.undo then reverses it (the established contract)".
  `src/core/ControlTransactions.cpp:109` appends that record; the record list never pops (`:132-156`). So after one
  undo of a command-inverse record, a fresh record sits on top and the next `control.undo` targets IT.
* `src/core/ControlCommandsHistoryJump.cpp` - the jump was `control.undo` run `steps` times (the `walk()` loop
  the reviewer cites at `:53` of the pre-fix file), i.e. it counted CALLS. One call spent on the budget consumed
  one of the counted steps.
* `src/gui/UndoHistoryPanel.cpp:164-173` (before the change) - `stepsBackTo()` returned the number of retained
  journal steps (or `row + 1`), a count that cannot say "stop at this row", so the walk could not both restore the
  cap and undo the edit below it.

The contract that had to survive: `tests/src/core/ControlRegistryNestingTest.cpp:337-341` and `:364-376`
(one `control.undo` runs a command inverse and records it; a second reverses it; the record list grows each time).
It is untouched: `control.undo` still asks for depth 0 and its reply is unchanged.

## The fix

* `src/core/ControlHistoryWalk.h` (new, 48 lines) - the seam: `control::undoRecordStep(registry, skipNewestRecords)`,
  one undo step on a NAMED record. It is not a `control.undo` argument because the depth is a walk's business, not
  an agent's; the command surface keeps its shape and `control.undo` keeps its one-step meaning.
* `src/core/ControlCommandsControl.cpp:459-468` - `undoLastCommand` takes the skip depth and reads
  `registry.transactionBelow(skipNewestRecords)` instead of `lastTransaction()`; `:632-639` defines the seam
  (`undoRecordStep` calls it with the depth it was given; the `control.undo` handler still passes none, i.e. 0).
  Everything else in it - the irreversible refusal, the eviction refusal, the "unrecorded edit" branch, the copy of
  the record before the inverse re-enters the registry - is unchanged and still runs for every step.
* `include/ControlRegistry.h:277-289` and `src/core/ControlTransactions.cpp:132-138` - `transactionBelow(depth)`
  (0 = newest) and `transactionCount()`, so a walk can name a record and measure the records its own step appended.
* `src/core/ControlCommandsHistoryJump.cpp:80-131` - the record walk. `undoAt()` measures the records a call
  appended; `undoRecordAt()` unwinds a record that names a journal step down to and including that step (so an
  editor edit that left no record is unwound with it, as `control.undo` already did), and dispatches a process
  record's inverse once; `jumpToRecord()` walks down to the named row and stops there. `:133-160` keeps the old
  `steps` path byte for byte and adds the `record` argument (`:170-171`), so every existing caller is unaffected.
* `src/gui/UndoHistoryPanel.cpp:209-219` - "Undo to Here" passes the ROW it selected (`{"record", row}`) instead of
  a journal-step count; `stepsBackTo()` is gone with it. The list already comes from `control.transactions`
  (`:313-320`), so its row index IS the record depth the walk takes.

Siblings and callers checked: `control.undo` (depth 0 - `CustomAccessTest::theHistoryIsWalkedInOneGo` and
`ControlRegistryNestingTest` pass), `control.redo` and the jump's positive `steps` path (untouched, same tests),
`control.set_undo_depth` / `project.set_undo_history` / `browser.tag.*` (same command-inverse shape, so the same
walk reaches a project edit behind them), the panel's double-click (same lambda as the button) and the panel's
undo/redo buttons (unchanged). The walk holds no pointer into the record list across an undo: it copies the
`step` it needs first, exactly as `control.undo` copies the record before its inverse re-enters the registry.

## The regression test (retained, deterministic)

`tests/src/gui/UndoHistoryPanelTest.cpp:336` `aJumpReachesTheProjectEditBehindAProcessRecord()` - drives the real
widgets: a `track.add` (one journal step), then a `script.set_memory_budget` (the process record on top), opens the
panel, selects the first row that names a journal step (asserted to be BELOW the budget row), clicks the
"Undo to Here" button with `QTest::mouseClick`, then requires the track to be gone, the journal depth back, the cap
restored, and captures the panel with the product's own `window.screenshot` (`:372`). No sleeps, no timers, no
wall-clock: the budget values are `ScriptEngine::MinMemoryBudgetBytes` / `MaxMemoryBudgetBytes` and the assertion is
on state, not timing. `tests/src/gui/UndoHistoryPanelTest.cpp:379`
`aJumpOnAProcessRecordLeavesTheOlderProjectEditAlone()` is the other side (the row the sweep clicked): the cap comes
back, the project edits BELOW that row stay.

RED/GREEN, run from `build/tests`, copied from the logs:

| step | command | exit |
|---|---|---|
| RED (test first, fix not written) | `cmake --build build --target UndoHistoryPanelTest -j4` (log `build-1-red.log`) then `ctest -R UndoHistoryPanelTest --output-on-failure` (log `test-1-red.log`) | build 0, test **8** - `Actual tracks().size(): 4`, `Expected tracksBefore: 3`, `UndoHistoryPanelTest.cpp(341)` |
| GREEN | `cmake --build build --target zene UndoHistoryPanelTest -j4` (`build-2-green.log`, `build-3-green-test.log`) then `ctest -R UndoHistoryPanelTest --output-on-failure` (`test-2-green.log`) | build 0, test **0** |
| 4b red: product patch reversed | `git diff -- include/ControlRegistry.h src/core/ControlTransactions.cpp src/core/ControlCommandsControl.cpp src/core/ControlCommandsHistoryJump.cpp src/core/ControlHistoryWalk.h src/gui/UndoHistoryPanel.cpp > logs/fix.patch; git apply -R logs/fix.patch` (both 0) then rebuild (`build-5-reversed.log`) and `ctest -R UndoHistoryPanelTest` (`test-4-reversed-red.log`) | patch 0/0, build 0, test **8** - same assertion, `UndoHistoryPanelTest.cpp(368)` |
| 4b green: patch re-applied | `git apply logs/fix.patch` (0) then rebuild (`build-6-reapplied.log`) and `ctest -R UndoHistoryPanelTest` (`test-5-reapplied-green.log`) | patch 0, build 0, test **0** |

## Family and gates

`cmake --build build --target zene` then
`ctest -R "UndoHistory|ControlRegistryNesting|UndoBounds|CustomAccess|ReversibilityContract|ControlCommandsSnapshot" --output-on-failure`
(`build-7-zene.log` BUILD_EXIT=0, `test-6-final-family.log` TEST_EXIT=**0**, 8/8 passed): ControlRegistryNestingTest,
ReversibilityContractTest, UndoBoundsTest, UndoHistoryPersistenceTest, UndoHistoryOptionsTest, CustomAccessTest,
UndoHistoryPanelTest and ControlCommandsSnapshot - the canary is unmoved (no command id added or removed).

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`: `RESULT: PASS`, all eight rows PASS,
`EXIT=0` (`gates-2.log`). The first run (`gates-1.log`, EXIT=1) failed `fork-sources` and `all-sources-reproduce`
because the new header was missing from the generated whole-tree manifest; I re-derived `tests/all-sources.txt` with
the recipe in its own header (`rederive.log`, EXIT=0, 1 line added) - a hand-edit would have been the wrong fix.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Proven in 4b:
  reversed patch, rebuild, `ctest -R UndoHistoryPanelTest` → `TEST_EXIT=8` (`test-4-reversed-red.log`, `Actual 4`,
  `Expected 3` at `UndoHistoryPanelTest.cpp(368)`); re-applied patch, rebuild → `TEST_EXIT=0`
  (`test-5-reapplied-green.log`). The first RED, written before any product code changed, is `test-1-red.log`
  (`TEST_EXIT=8`).
* **The test is deterministic: no wall-clock timing, sleeps or races.** It drives commands and clicks the button
  directly; the only timer in the panel is its 500 ms refresh (`src/gui/UndoHistoryPanel.cpp:224-228`), which the
  construction-time `refresh()` does not wait on, and no assertion depends on it. Budget values are the declared
  constants; no random or injected clock is involved.
* **The fix is at the cause and complete: every caller and sibling checked.** `control.undo`'s handler passes no
  depth (unchanged one-step behaviour and reply); the jump's `steps`/redo paths are untouched; the panel's row
  argument is the record depth it already lists. The same walk now also reaches a project edit behind
  `control.set_undo_depth`, `project.set_undo_history` and every other command-inverse record, because the
  mechanism is the record list, not a command id. All eight family tests pass (above), including the contract test
  for the second-undo behaviour that this fix deliberately preserves.
* **No collateral damage: old projects and saved data still load as before; no limit or check was added.** Nothing
  serialised changed: no project format, no journal, no record field, no save path. The walk adds no bound and no
  refusal - an irreversible record still stops it where it stands, typed. `control.history_jump {steps: -2}`
  behaves exactly as before (`CustomAccessTest::theHistoryIsWalkedInOneGo` passes), and the no-active-history path
  (`reached == 0`) simply reports how far it got.
* **ALREADY-FIXED / FALSE-POSITIVE:** not claimed this round. The behaviour was missing on this branch: the RED run
  above shows the track surviving the click with the product files at their pre-fix state.
* **Realtime:** nothing was added to a render, play or mixer path. The change is an undo walk driven by a dialog,
  on the UI thread; no allocation, lock, wait or log was added to audio-thread code.
* **Screenshot (the changed GUI entry point, in use):** `gui-1202-undo-history-after-jump.png` in the log folder,
  `sha256=6b26da0d277bf069b0482b577a69f06210da370651d233618d562322413db33d`. It is taken by the product's own
  `window.screenshot` (`window=active`) from inside the regression test, after the button was clicked, so it shows
  the state the interaction left: the rows, the summary line and the panel. Driver:
  `ctest -R UndoHistoryPanelTest --output-on-failure` from `build/tests` (`test-2-green.log`, TEST_EXIT=0); the
  test prints the capture path (`capturePanel`, `UndoHistoryPanelTest.cpp:86`).
* **The checks themselves.** `submit_check.py` on this worktree: `RESULT: PASS - submit`, `EXIT=0`, every item PASS
  including "tests added or changed - tests/src/gui/UndoHistoryPanelTest.cpp" (log `submit-1.log`);
  `feature_check.py` after the fix: `RESULT: PASS`, all eight rows PASS, `EXIT=0` (`gates-2.log`).

## Other findings

1. **`control.history_jump`'s args schema gained the optional `record` property** (`ControlCommandsHistoryJump.cpp:170-171`).
   The id/group canary is unmoved (`ControlCommandsSnapshot` passes, 8/8), but the offline MCP snapshot
   `tools/mcp-zene-control/zene_control/commands_snapshot.json` still carries the old args schema and description.
   Regenerating it needs a live instance (`snapshot_commands.py --socket`); the id ratchet it feeds compares ids
   only, and previous fixes left the same kind of drift with a note. Not regenerated here.
2. **`ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails on this machine**
   (`tests/src/core/ScriptMemoryBudgetTest.cpp:265`): `realloc(nullptr, SIZE_MAX)` returned non-null, so the
   allocator never refused. It fails with the fix in place (`test-3-family.log`) exactly as it failed in round 1 on
   the untouched tree (`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-open-the-undo-history-panel-and--6df5d524a1d5.r1/logs/test-9-family-contracts-green.log`),
   and the failing call is `ScriptMemoryState::allocate` alone, which this diff does not touch. Not weakened, not
   skipped.
3. **The panel's summary and its rows still measure different things** (journal depth vs command record,
   `src/gui/UndoHistoryPanel.cpp:60-70`, `:313-320`). That is why a session of process-only commands shows rows
   beside "0 steps to undo". Honest, but a row does not say it is a session setting; a later finding may want a
   marker. Not changed here.
