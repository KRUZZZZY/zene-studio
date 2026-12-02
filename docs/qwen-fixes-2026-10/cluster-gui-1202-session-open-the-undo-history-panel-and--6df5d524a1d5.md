FALSE-POSITIVE

gui-1202-session-open-the-undo-history-panel-and--6df5d524a1d5: FALSE-POSITIVE. `script.set_memory_budget`
changes the process-wide Lua memory cap and no project state, so undoing it restores that cap and leaves the
song exactly where it was; the extra row the sweep saw is the inverse run, which the registry records by an
explicit, tested contract. Measured this session (no inference): the cap went back to its previous value
(524288 -> 67108864) while the journal depth stayed 1 and the track count stayed 1 — the same track — so
there was nothing in the song for that undo to revert.

## Decision and evidence

REAL was the hypothesis: "Undoing Set Memory Budget does not change the song", with the owner's expectation
that a row in Edit > Undo History reverts the project to that row's state. Both reported symptoms are what
this command must do; neither is a defect.

### 1. The command changes a process bound, never the project

* `src/core/ControlCommandsScript.cpp:366-371` — its own contract: "The budget is a process bound, not project
  state, so its A16 class is the `control.set_undo_depth` precedent: a SNAPSHOT row whose before-state holds
  the previous value and whose inverse is this command with that value, so one `control.undo` restores the
  cap."
* The handler touches only the engine's cap: `engine->setMemoryBudget(bytes)` (`:408`), guarded by
  `changed = previous != bytes` (`:404`) so a repeat records nothing (BUG 12, `:405-407`). It creates no
  journal checkpoint, adds no object to the Song, and its `__transaction` carries nothing but the previous
  budget (`:419-433`: `before.memory_budget`, `inverse = script.set_memory_budget {bytes: previous}`). There
  is no project state in the record to revert.
* The contract table row agrees: `src/core/ControlReversibilityTableSnapshot.cpp:185-188` — "the budget is a
  bound on what a SCRIPT may hold — process state, not project state ...; the inverse restores the CAP, not
  the runs it refused".

So the sweep's first symptom ("the song stays the same") is the command doing exactly what it declares: the
song at that row is the song now, because the row never changed the song. The undo did act — on the only
state the record names.

### 2. "Another entry appeared" is the recorded inverse run, by contract

* `src/core/ControlCommandsControl.cpp:383-391` — `undoByCommand()` dispatches the recorded inverse "like any
  other call, so its run records its own transaction: a second control.undo then reverses it (the established
  contract ...)" (`:389-391`), i.e. `registry.invoke(op, args)` at `:391`.
* `src/core/ControlTransactions.cpp:109` — every recorded call appends to the record list (as opposed to
  `lastTransaction()`'s single newest, `:126-129`), and `control.transactions` never pops (`:132-156`), so an
  undo appends a row.
* The contract is asserted by a regression test, not just a comment:
  `tests/src/core/ControlRegistryNestingTest.cpp:337-341` (the contract stated) and `:364-376` (one
  `control.undo` runs the inverse and the record list grows to 2, a second `control.undo` reverses the inverse
  and it grows to 3). Weakening that test is out of bounds for this job, and `UndoBoundsTest::`'s sibling row
  (`tests/src/core/UndoBoundsTest.cpp:211-249`) pins the same shape for `control.set_undo_depth`.

### 3. "The list showed entries but also said 0 steps to undo" is two different things, both honest

* The summary line is the journal depth: `src/gui/UndoHistoryPanel.cpp:60-70` renders `depth` from
  `control.undo_depth`, read in `refresh()` at `:314-317`.
* The rows are the command record: `:329-336` builds them from `control.transactions` (newest first), and the
  panel's own note says so (`:201-204`: "The list shows edits made through commands ... An edit made directly
  in an editor is undone by Undo too, but it is not listed here"), as does `docs/KNOWN-LIMITATIONS.md:739-744`
  ("depth ... from `control.undo_depth` ... and the command record newest first").
* A session in which only process-bound commands ran therefore has rows and 0 journal steps by construction.
  With 0 steps to undo there is no project step in that session for any row to revert — the sweep's
  expectation could not have been met by any entry it could have picked there.

## What I measured this session (a temporary probe, removed again)

I added two probe slots to `tests/src/gui/UndoHistoryPanelTest.cpp`, built, ran them, and then removed them
with `git checkout -- tests/src/gui/UndoHistoryPanelTest.cpp`; the tree carries no probe now.

`probePanelJump` drove the sweep's own flow — a `track.add` (one journal step), then a budget change, then the
panel's list, the Set Memory Budget row selected, the "Undo to Here" button clicked with `QTest::mouseClick`
(log `test-7-panel-probe.log`, `TEST_EXIT=0`):

```
before rows 2 top "Set Memory Budget" summary "1 step(s) to undo, 0 to redo - kept within 100 steps and 16 MB
  (0.0 KB held); 0 step(s) evicted by the bound" depth 1 tracks 1
after  rows 3 top "Set Memory Budget" summary "1 step(s) to undo, 0 to redo - ..." depth 1 tracks 1
  budget 67108864 was 67108864 set 524288
```

Read: the click restored the cap (was set to 524288, is back to 67108864 — the value before the command), the
track count and the journal depth did not move (nothing in the song was at stake), and one row was appended
(the inverse run). That is all three of the sweep's observations, reproduced exactly.

`probeUndoWalk` drove `control.undo` directly to show what each undo targets (log `test-6-probe-measured.log`,
`TEST_EXIT=0`):

```
start depth 1 tracks 1 budget 524288 records 2
undo 0 ok undone "script.set_memory_budget" restored_by "script.set_memory_budget" class "snapshot" depth 1 tracks 1 budget 67108864 records 3
undo 1 ok ... budget 524288 records 4
undo 2 ok ... budget 67108864 records 5
undo 3 ok ... budget 524288 records 6
```

Read: the first undo restores the cap and does not touch the song; each further undo flips the cap (the
second-undo contract above) and appends a record. No project state is involved at any point.

## Commands run, with their exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-open-the-undo-history-panel-and--6df5d524a1d5.r1/logs`.

| # | command | exit |
|---|---|---|
| 1 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-1-probe.log 2>&1; echo EXIT=$?` | 0 |
| 2 | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure > logs/test-1-probe.log 2>&1; echo EXIT=$?` | 8 — the first probe's own assertion (it asserted the track comes back, which it does not; that is the measurement) |
| 3 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-2-probe.log 2>&1` | 0 |
| 4 | `ctest -R UndoHistoryPanelTest ... > logs/test-2-probe.log 2>&1` — run from the worktree root by mistake | 97 (0 tests found; discarded, redone as #5) |
| 5 | `cd build/tests && ctest -R UndoHistoryPanelTest --output-on-failure > logs/test-2b-probe.log 2>&1` | 0 |
| 6 | `cd build/tests && ./UndoHistoryPanelTest probeUndoWalk > logs/test-3-probe-direct.log 2>&1` | 0 |
| 7 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-feature-check.log 2>&1; echo EXIT=$? >> ...` | 0 — `RESULT: PASS`, all eight rows PASS |
| 8 | `git checkout -- tests/src/gui/UndoHistoryPanelTest.cpp` (probe removed) | 0 |
| 9 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-3-restored-tree.log 2>&1; echo EXIT=$? >> ...` | 0 |
| 10 | `cd build/tests && ctest -R UndoHistory --output-on-failure > logs/test-4-family-restored-tree.log 2>&1; echo EXIT=$? >> ...` | 8 — two family executables were not built yet in this tree ("Not Run"), see #11 |
| 11 | `cmake --build build --target UndoHistoryPersistenceTest UndoHistoryOptionsTest -j4 > logs/build-4-family-targets.log 2>&1; echo EXIT=$? >> ...` | 0 |
| 12 | `cd build/tests && ctest -R UndoHistory --output-on-failure > logs/test-5-family-full.log 2>&1; echo EXIT=$? >> ...` | 0 — 3/3 passed |
| 13 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-5-probe-rebuild.log 2>&1; ... ./UndoHistoryPanelTest probeUndoWalk > logs/test-6-probe-measured.log 2>&1` | BUILD_EXIT=0, TEST_EXIT=0 |
| 14 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-6-probe2-rebuild.log 2>&1; ... ./UndoHistoryPanelTest probePanelJump > logs/test-7-panel-probe.log 2>&1` | BUILD_EXIT=0, TEST_EXIT=0 |
| 15 | `cmake --build build --target UndoHistoryPanelTest -j4 > logs/build-7-restored.log 2>&1; ctest -R "UndoHistory\|ControlRegistryNesting\|UndoBounds\|ScriptMemoryBudget" ...` | BUILD_EXIT=0, TEST_EXIT=8 (three core executables not built yet, see #16) |
| 16 | `cmake --build build --target ControlRegistryNestingTest UndoBoundsTest ScriptMemoryBudgetTest -j4 > logs/build-8-contract-tests.log 2>&1` | 0 |
| 17 | `cd build/tests && ctest -R "UndoHistory\|ControlRegistryNesting\|UndoBounds\|ScriptMemoryBudget" --output-on-failure > logs/test-9-family-contracts-green.log 2>&1; echo TEST_EXIT=$? >> ...` | 8 — `ControlRegistryNestingTest`, `UndoBoundsTest`, `UndoHistoryPersistenceTest`, `UndoHistoryOptionsTest`, `UndoHistoryPanelTest` PASS; `ScriptMemoryBudgetTest` fails on `aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` (pre-existing on this machine, see Other findings) |

Procedure step 4b was not run: there is no product change to reverse, so `git diff` on product files is empty
and the patch round-trip has nothing to apply. Step 3 of "This run" (a regression test for a change) does not
apply either, for the same reason; the probe above is the measurement, and it is removed.

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: this report changes no product file — no file under `src/`, `include/` or `plugins/` was touched,
  and the only added file is this report. There is no fix, so there is no red/green pair to show; the
  measurement that supports the verdict is the probe in "What I measured" (build 0, run 0, outputs quoted). A
  test asserting this by-design behaviour already exists in two places
  (`ControlRegistryNestingTest::undoThroughACommandInverseRecordsTheInverseRun`,
  `UndoBoundsTest::setUndoDepthRecordsAnUndoableCapChange`), and I ran both: PASS in
  `test-9-family-contracts-green.log`.
* **The test is deterministic: no wall-clock timing, sleeps or races.** The probe drove commands directly and
  clicked a `QPushButton` with `QTest::mouseClick`; the only timing in the panel is its 500 ms refresh timer
  (`src/gui/UndoHistoryPanel.cpp:240-244`), which `refresh()` at construction does not depend on. The budget
  values are the declared constants `ScriptEngine::MinMemoryBudgetBytes` / `MaxMemoryBudgetBytes`, and the
  probe restored the starting budget by the atomic setter.
* **The fix is at the cause and complete: every caller and sibling checked.** No fix. The sibling family the
  finding's root cause names — process-bound SNAPSHOT commands whose inverse is the command itself
  (`control.set_undo_depth`, `control.set_undo_coalescing`, `project.set_undo_history`,
  `script.set_memory_budget`) — is uniform in the contract table
  (`src/core/ControlReversibilityTableSnapshot.cpp:172-188`) and in the inverse dispatch
  (`src/core/ControlCommandsControl.cpp:383-391`), so the behaviour the sweep saw is not specific to this one
  command; nothing in the finding is left half-checked.
* **No collateral damage.** Nothing changed: no project format, no record, no schema, no limit. Old projects
  and saved data load exactly as before because the tree is byte-identical to the branch tip (only this
  documentation file is added).
* **ALREADY-FIXED / FALSE-POSITIVE evidence.** Given above with file:line: the command's contract
  (`src/core/ControlCommandsScript.cpp:366-371`), the handler that touches only the cap (`:401-434`), the A16
  row (`src/core/ControlReversibilityTableSnapshot.cpp:185-188`), the recorded inverse run
  (`src/core/ControlCommandsControl.cpp:383-391`, `src/core/ControlTransactions.cpp:109`, asserted by
  `tests/src/core/ControlRegistryNestingTest.cpp:364-376`), and the panel's two sources
  (`src/gui/UndoHistoryPanel.cpp:60-70`, `:314-317`, `:329-336`). Measured, not read: the cap was restored and
  the song was untouched (`test-7-panel-probe.log`, `test-6-probe-measured.log`).
* **GUI harness / screenshot.** Not required: no file under `src/gui` changed. The panel was still exercised
  through its real widgets in the probe (list row selected, "Undo to Here" clicked), and that run is the
  evidence quoted above.
* **The checks themselves.** `submit_check.py` on this worktree: `RESULT: PASS - submit`, `EXIT=0` — every
  item PASS, including "tests added or changed - claim-only closure" (log `logs/submit-1.log`).
  `feature_check.py` after the report commit: `RESULT: PASS`, all eight rows PASS, `EXIT=0`, 1 changed file
  (log `logs/gates-2-feature-check-after-commit.log`).

## Other findings

1. **The panel's "Undo to Here" cannot walk past a command-inverse record** — measured in this session, and
   the reason I looked so hard at this cluster. With one journal step under a budget record, selecting the
   journal row and clicking "Undo to Here" undoes the budget instead and appends a record; the track is still
   there (`logs/test-1-probe.log`, the probe's own final assertion failed: tracks 4, expected 3, depth
   unchanged). `control.undo` can never reach the journal below such a record because each inverse run is
   recorded on top of the list and the next undo targets it
   (`src/core/ControlCommandsControl.cpp:383-391`), while `stepsBackTo()` counts journal steps
   (`src/gui/UndoHistoryPanel.cpp:164-173`). Fixing it means changing the second-undo contract that
   `tests/src/core/ControlRegistryNestingTest.cpp:368-376` asserts, which this job forbids; it needs a contract
   decision (NEEDS-CONTEXT territory), so it is reported, not changed. It is a different defect from this
   finding: the finding's own flow has no project step to revert.
2. **The list and the summary measure different things and nothing marks the difference** — rows come from the
   command record and the "N step(s) to undo" line from the journal
   (`src/gui/UndoHistoryPanel.cpp:60-70`, `:329-336`), so a session of process-bound commands shows rows beside
   "0 steps to undo" (measured: `test-7-panel-probe.log`, rows 2, "1 step(s) to undo" for the one journal
   step). Honest, but the row does not say it is a session setting; a future finding may want a marker.
3. **`ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails on this machine**
   (`tests/src/core/ScriptMemoryBudgetTest.cpp:265`): `realloc(nullptr, SIZE_MAX)` returned non-null here, so
   the allocator never refused. It fails on the untouched tree too (log
   `logs/test-9-family-contracts-green.log`), is unrelated to this finding, and is not weakened or skipped.
