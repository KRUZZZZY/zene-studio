FIXED

# Cluster new-p8-80-port — transaction record retention follows the undo stack's live steps

## Verdict: REAL (FIXED, round 3)

The finding is real. Round 2 aligned the default numeric limits (`MaxTransactionBytes` = 16 MiB
with `ProjectJournal::DefaultMaxUndoBytes`), but the reviewer correctly found that the two lists
are measured independently: a transaction payload can exceed 16 MiB (automation records store the
point list twice in `ControlAutomationSupport.cpp:440`), and a client can raise the journal budget
with `control.set_undo_depth` (`ProjectJournalBounds.cpp:69-93`). The record list still evicted
records while their journal steps were retained, making those steps unreachable through
`control.undo`, `control.history_jump` and the Undo History panel rows.

## The fix (journal is authoritative)

- `include/ProjectJournal.h:280-285` + `src/core/ProjectJournalBounds.cpp:124-136`: added
  `ProjectJournal::isStepRetained(quint64 serial)`, scanning both the undo and redo stacks.
  `src/core/ProjectJournal.cpp:149` preserves `redo.serial = c.serial` when an undo step moves to
  the redo stack, so retention covers undo and redo.
- `src/core/ProjectJournalBounds.cpp:69-93`: both `setMaxUndoStates()` and `setMaxUndoBytes()` call
  `ControlRegistry::reconcileTransactions()` after `trimUndoStack()`, so a limit change (including
  `control.set_undo_depth`) reconciles the record list immediately.
  `include/ControlRegistry.h:258-262` declares it; `src/core/ControlTransactions.cpp:361-364`
  implements it as a safe no-op when no registry exists.
- `src/core/ControlTransactions.cpp:219-239`: effective record count/byte policy comes from the
  journal's current `maxUndoStates()` / `maxUndoBytes()` (bounded by the journal's own
  `MaxUndoStateLimit` / `MaxUndoByteLimit`); `MaxTransactionRecords` (100) and
  `MaxTransactionBytes` (16 MiB) remain the no-journal fallback.
- `src/core/ControlTransactions.cpp:264-281`: FIFO eviction may drop only records whose non-zero
  step has left journal retention (plus unanchored step-0 records); it never drops the newest
  record.
- `src/core/ControlTransactions.cpp:152-217, 283-306`: generalized `boundRecord(tx, budget,
  capBytes)` allocator. When live-step records exceed the byte policy, `shrinkRecordsToBudget()`
  reduces older live-step records instead of dropping them: before-state is truncated first
  (`beforeWithin`), inverse is kept when it fits or replaced by the `applies: journal`
  `state_not_retained` marker, while command, step serial, class and reversibility flag stay
  intact; the newest record is reduced only if earlier minimal markers cannot absorb the excess.
- `src/core/ControlTransactions.cpp:310-326, 458-475`: `trimTransactions()` runs newest-bound,
  authoritative FIFO eviction and live-record reduction; `transactionsReport()` reports the live
  `cap_records` / `cap_bytes`, honest `retained_bytes`, `evicted`, `capped` and `refused`.
- `include/ControlReversibility.h:433-452`, `docs/A16-REVERSIBILITY.md:242-247`: contract
  comments/table updated to the journal-authoritative policy.

The transaction record is still audit history, not a second undo stack: undo remains one journal
step per command; no control command, wire field, save/load format or audio-thread path changed.

## Test matrix

| path | coverage |
|---|---|
| normal | `Undo|Reversib` family 29/29 pass (`logs/test-8-family-final.log`, EXIT 0), including `UndoBoundsTest`, `ReversibilityContractTest`, `ReversibilityRecordBoundsTest` |
| failure / refusal | `ReversibilityRecordBoundsTest` 7/7 passes (`logs/test-8-family-final.log`); oversized command-id refusal and boundary inverse behavior preserved |
| exhaustion (large payloads, default 16 MiB) | new `TransactionRecordBudgetTest::largeAutomationRecordsAreReducedNotEvicted` (`tests/src/core/TransactionRecordBudgetTest.cpp:210-243`): 3 large automation-shaped records (~18 MiB total, point list in both `before.points` and `inverse.points_before`) against 3 retained tempo steps; asserts count 3, evicted 0, retained <= cap, each command/step/reversible/inverse-journal descriptor survives, and before-state truncation happened |
| raised journal budget | new `raisedJournalBudgetCarriesTheRecordsWithIt` (`:248-280`): `control.set_undo_depth {steps:200, bytes:64MiB}`, 4 large automation records (~24 MiB); asserts `cap_bytes == 64 MiB`, `cap_records == 200`, all 4 records remain with retained bytes > old 16 MiB and <= 64 MiB, evicted 0 |
| reconfiguration / lowering | new `loweringJournalLimitsReconcilesRecords` (`:284-321`): direct `setMaxUndoStates(1)` reconciles stale records away, retains the live step's record and one undo restores tempo; direct `setMaxUndoBytes(1)` reconciles stale record away and keeps the newest live-step record with command and reversible flag |
| existing coverage retained | `TransactionRecordBudgetTest::largeBeforeStatesDoNotEvictRecordsAheadOfTheirSteps` (8 × 64 KiB records) still passes; related `ControlRegistryTest`, `ControlRegistryFailedEditTest`, `ProvenanceSectionTest`, `SessionCheckpoint*`, `RackAddChainUndoTest` 7/7 pass (`logs/test-9-related.log`, EXIT 0) |
| audio thread | not touched: journal/registry work is UI/agent-side; no allocation, lock, wait or log added to any render/play path |
| platform | C++20, no platform-specific or Qt-6-only API; plain QtTest regression with explicit payload sizes and injected caps |

Determinism: no wall-clock timing, sleeps, timers or threads. Tests drive real tempo commands to
create steps, inject explicit automation-shaped transaction records through the public
`ControlRegistry::recordTransaction` seam, and set journal caps explicitly.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-80-port.r3/logs/`.
`ctest` was always run from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| initial RED compile (test referenced new API before it existed) | `cmake --build build --target TransactionRecordBudgetTest -j4` | 2 | `build-1-red.log` |
| RED build (product code still round 2) | `cmake --build build --target TransactionRecordBudgetTest -j4` | 0 | `build-2-red.log` |
| RED run | `ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **8** | `test-1-red.log`: `largeAutomationRecordsAreReducedNotEvicted` count 2 vs 3; `raisedJournalBudgetCarriesTheRecordsWithIt` cap_bytes 16777216 vs 67108864; `loweringJournalLimitsReconcilesRecords` count 3 vs 1 |
| GREEN build | `cmake --build build --target TransactionRecordBudgetTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **0** | `test-2-green.log` |
| family build | `cmake --build build --target zene TransactionRecordBudgetTest UndoBoundsTest ReversibilityContractTest ReversibilityRecordBoundsTest ReversibilityUndoTest ReversibilityUndoDeviceTest ControlRegistryFailedEditTest ControlRegistryTest ControlRegistryCommandCountTest ControlRegistryDisplayTest RackAddChainUndoTest ControlArmReversibilityTest UndoHonestyTest UndoHonestyStateTest ControlRegistryNestingTest ControlRegistryObserverTest UndoHistoryPanelTest UndoHistoryPersistenceTest UndoHistoryOptionsTest ProvenanceSectionTest SessionCheckpointTest SessionCheckpointBudgetTest SessionCheckpointRedoTest -j4` | 0 | `build-4-family.log` |
| family run (before building 3 late targets) | `ctest -R 'Undo|Reversib|ControlRegistry|ProvenanceSectionTest|SessionCheckpoint' --output-on-failure -j4` | 8 | `test-3-family.log`: 36 passed, 3 Not Run (unbuilt) |
| family targets build with missing 3 | `cmake --build build --target ... (same list plus ControlRegistryCommandCountTest, ControlRegistryDisplayTest, RackAddChainUndoTest)` | 0 | `build-5-family-all.log` |
| family run | same ctest command | 8 | `test-4-family.log`: 38/39 passed; only `ControlRegistryCommandCountTest` failed 941 vs 940 (unrelated, see Other findings) |
| 4b patch (product files only) | `git diff -- include/ControlReversibility.h include/ControlRegistry.h include/ProjectJournal.h src/core/ControlTransactions.cpp src/core/ProjectJournal.cpp src/core/ProjectJournalBounds.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b RED build | `cmake --build build --target zene TransactionRecordBudgetTest -j4` | 0 | `build-6-reverted.log` |
| 4b RED run | `ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **8** | `test-5-red-reverted.log`: `Totals: 3 passed, 3 failed` (the three new failures above) |
| 4b reapply | `git apply .../logs/fix.patch` | 0 | — |
| 4b GREEN build | `cmake --build build --target zene TransactionRecordBudgetTest -j4` | 0 | `build-7-restored.log` |
| 4b GREEN run | `ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **0** | `test-6-green-restored.log` |
| final header/family rebuild | `cmake --build build --target zene ... (all family targets listed above) -j4` | 0 | `build-8-final-targets.log` |
| final new test | `ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **0** | `test-7-newtest-final.log` |
| final `Undo|Reversib` family | `ctest -R 'Undo|Reversib' --output-on-failure -j4` | **0** | `test-8-family-final.log`: 29/29 passed |
| final related tests | `ctest -R '^ControlRegistryFailedEditTest$|^ControlRegistryTest$|^ProvenanceSectionTest$|^SessionCheckpointTest$|^SessionCheckpointBudgetTest$|^SessionCheckpointRedoTest$|^RackAddChainUndoTest$' --output-on-failure -j4` | **0** | `test-9-related.log`: 7/7 passed |

## Self-check

- **Regression test fails without the product change and passes with it (exit codes):** after
  `git apply -R .../r3/logs/fix.patch` (EXIT 0) and rebuild (EXIT 0),
  `ctest -R '^TransactionRecordBudgetTest$'` gave EXIT 8 with 3 failed (`test-5-red-reverted.log`);
  after `git apply .../fix.patch` (EXIT 0) and rebuild (EXIT 0), the same command gave EXIT 0
  (`test-6-green-restored.log`). The patch holds only the six product files, no tests.
- **Deterministic:** yes — no clock, sleeps, timers, threads or wall-clock values. The test injects
  payloads of explicit sizes through `ControlRegistry::recordTransaction`, creates journal steps
  with real `transport.set_tempo` commands, and sets caps explicitly with `setMaxUndoStates`/
  `setMaxUndoBytes` / `control.set_undo_depth`.
- **Fix at the cause and complete:** the cause was record retention consulting an independent
  constant instead of journal retention. `isStepRetained` covers both undo and redo (redo now keeps
  its serial); both journal limit setters reconcile records; every trim caller (`recordTransaction`,
  `extendTopTransaction`, `adoptDeferredStep`, cap setters, `transactionExtension` via
  `trimTransactions`) uses the same policy; `transactionsReport` reports the live caps and honest
  accounting. `control.undo`, `control.history_jump`, coalescing, deferred step adoption and the
  boundary allocator all continue through the same record list.
- **No collateral damage / old projects:** no project file, save format, loader, control command or
  wire field changed; no new limit rejects other callers. Existing 29-test `Undo|Reversib` family
  and 7 related tests pass. Lowered caps still produce typed `EVICTED` refusal
  (`UndoBoundsTest::anEvictedStepIsNeverSilentlyUndone`).
- **Realtime / undo / commands:** no audio-thread path changed; no control commands added; undo is
  still one honest journal step per command; transaction records remain audit metadata.
- **Registration and gates:** no new product file was added this round; modified product files
  already carry their `tests/fork-sources.txt` / `tests/upstream-modifications.txt` registrations;
  the regression test is in the existing registered `tests/src/core/TransactionRecordBudgetTest.cpp`.
  `python3 .../qwen/feature_check.py <worktree>` after staging gave EXIT 0, `RESULT: PASS`, every
  row PASS (`logs/gates-1.log`).
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; verdict is FIXED. RED evidence above shows the
  remaining bug was real on this branch.

## Other findings

- `ControlRegistryCommandCountTest::commandCountIsTheMeasuredSurface` fails in this build with
  actual 941 vs expected 940 (`logs/test-4-family.log`). This change adds no control command or
  registration; not investigated here (outside this bug).
- `docs/reports/SESSION-API-PROOF-TRANSCRIPT-2026-09-15.md` and `docs/INDEPENDENT-NOTES-READ.md`
  quote the dated old `cap_bytes: 262144`; left as historical records.
- The optional duplicate automation point copy in `ControlAutomationSupport.cpp:440` was not
  changed; correctness relies on generalized payload reduction, not on deduplication.
