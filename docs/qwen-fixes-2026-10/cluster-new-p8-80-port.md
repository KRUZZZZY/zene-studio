FIXED

# Cluster new-p8-80-port — transaction byte cap evicted records before their undo steps

## Verdict: REAL (FIXED)

This branch is `bugs/qwen-new-p8-80-port-port`. The defect is present on the branch base:
`include/ControlReversibility.h:438-458` had `MaxTransactionBytes = 262144` (256 KiB), while the
undo stack's byte budget is `ProjectJournal::DefaultMaxUndoBytes = 16 MiB`
(`include/ProjectJournal.h:111`). The count caps agree (`MaxTransactionRecords = 100`,
`MAX_UNDO_STATES = 100`), but the record list's byte cap was 64 times tighter. A record's
`before` may be a 64 KiB device/track snapshot (`control::StructuralSnapshotLimit` in
`include/ControlStructuralSupport.h:83`), so eight near-cap records (512 KiB) caused the FIFO
trim in `ControlRegistry::trimTransactions()` (`src/core/ControlTransactions.cpp:230-235`) to
evict older records while all eight journal steps were still undoable.

Why this is a defect: `control.undo`, `control.history_jump` and the Undo History panel name a
step through its transaction record (`src/core/ControlHistoryWalk.h`), so a record evicted
before its step makes that undoable step unreachable by those surfaces. The direction that the
existing serial refusal handles (`src/core/ControlCommandsControl.cpp:484-497`) is the
opposite: a step evicted while its record survives. The header's own comment stated the two
lists evict at the same point.

## The fix

- `include/ControlReversibility.h:438-458`: `MaxTransactionBytes` is now `16 * 1024 * 1024`,
  the same budget the undo stack uses (`ProjectJournal::DefaultMaxUndoBytes`), with the
  reasoning and the old 256 KiB failure documented on the constant.
- `src/core/ControlTransactions.cpp:48,53-63`: includes `ProjectJournal.h` and pins the
  relationship with
  `static_assert(control::MaxTransactionBytes >= ProjectJournal::DefaultMaxUndoBytes, ...)`.
  `>=` is the intentional direction: a client may lower the stack budget via
  `control.set_undo_depth` and then gets the typed `EVICTED` refusal on a surviving record;
  the record list may not start tighter than the stack.
- `src/core/ControlTransactions.cpp:271-285`: the `recordTransaction` comment now states both
  caps are the engine's own.
- `docs/A16-REVERSIBILITY.md:243,247`: contract table updated to 16 MiB and the record/step
  eviction rule corrected.

Siblings checked: `trimTransactions()` (`ControlTransactions.cpp:209-235`) still enforces the
same FIFO rule, the "newest record is never dropped" rule and the reported `evicted`/
`capped`/`retained_bytes`/`cap_bytes`/`refused` fields; `extendTopTransaction()` and
`extendForMergedStep()` both go through the same `trimTransactions()`; `serialisedRecordBytes`
remains the one accounting definition; `transactionsReport()` reports the constant dynamically.
No control command, wire field, save format or load path changed. Nothing on the audio thread
changed. Undo remains one honest journal step per command; the record list is audit metadata.

## Test matrix

| path | coverage |
|---|---|
| normal | the 28 `Undo|Reversib` ctest targets pass (`logs/test-12-family-final.log`, EXIT 0), including `ReversibilityContractTest::transactionRecordStatesItsBounds` |
| failure / refusal | `UndoBoundsTest::anEvictedStepIsNeverSilentlyUndone` still passes: lowering the stack byte budget leaves the typed `EVICTED` refusal (`logs/test-12-family-final.log`) |
| exhaustion (the defect) | new file `tests/src/core/TransactionRecordBudgetTest.cpp` (registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`): `largeBeforeStatesDoNotEvictRecordsAheadOfTheirSteps` (`:99-151`) makes 8 tempo steps (all still on the journal stack), records 8 records each carrying a 64 KiB `state_xml`, and asserts count 8, evicted 0, capped false, each record at least `StructuralSnapshotLimit`, retained bytes <= cap, and `MaxTransactionBytes >= DefaultMaxUndoBytes` |
| reconfiguration | existing `UndoBoundsTest::theByteBudgetEvictsAndIsReported`, `loweringCapAfterEvictionsCannotBeUndone` and `anEvictedStepIsNeverSilentlyUndone` still pass (`logs/test-12-family-final.log`) |
| boundary fixture | `ReversibilityRecordBoundsTest` updated (`tests/src/core/ReversibilityRecordBoundsTest.cpp:117-151`) to reach the now-16 MiB cap efficiently by sizing growing batches from measured per-point bytes; all 7 cases pass (`logs/test-5b-record-bounds.log`, EXIT 0) |
| audio thread | not touched: `ControlRegistry` handlers/trimming run on the UI/agent thread; the change is a constexpr value, a comment and a compile-time assertion |
| platform | C++20 `constexpr int` 16,777,216 fits 32-bit `int`; no platform-specific or Qt-6-only API added; plain QtTest regression |

The regression test is deterministic: no sleeps, clocks, timers or threads. It writes eight
explicit transaction structs through the public `ControlRegistry::recordTransaction` seam with
step serials read from `ProjectJournal::topStepSerial()`, after eight real tempo commands.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-80-port.r2/logs/`.
`ctest` was always run from `build/tests`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build / run (initial test placed in UndoBoundsTest) | `cmake --build build --target UndoBoundsTest -j4` then `ctest -R '^UndoBoundsTest$' --output-on-failure` | 0 / **8** | `build-1-red.log`, `test-1-red.log` (`Actual 3`, `Expected 8`) |
| GREEN build / run (first form) | `cmake --build build --target zene UndoBoundsTest ReversibilityContractTest -j4` then `ctest -R '^UndoBoundsTest$' --output-on-failure` | 0 / **0** | `build-2-green.log`, `test-2-green.log` |
| header includers rebuild | `cmake --build build --target UndoBoundsTest BatchFreezeTest ClipImportFileTest ClipLinkTest ControlBrowserCommandsTest ControlChainPresetTest ControlChordCommandsTest ControlChordWriteTest ControlGrooveCommandsTest ControlLinkCommandsTest ControlModulatorCommandsTest ControlNoteScaleVerbsTest ControlProjectArchiveTest ControlProjectMediaTest ControlRecordingRoutesTest ControlRenderJobTest ControlSampleOperatorTest ControlSampleStereoTest ControlSurfaceReferenceTest SlicerTSliceControlsTest XyPadPairTest SampleClipStretchTest -j4` | 0 | `build-3-header-family.log` |
| family attempts before all targets were built | `cd build/tests && ctest -R 'Undo|Reversib' --output-on-failure -j4` | 8 / 8 | `test-3-family.log` (Not Run), `test-4-family.log` (`ReversibilityRecordBoundsTest` failed on 4000-point guard) |
| family targets build | `cmake --build build --target ControlArmReversibilityTest MidiClipLinkedNoteToolsUndoTest MasteringUndoFailureTest ReversibilityRecordBoundsTest ReversibilityUndoTest ReversibilityUndoDeviceTest RevisionRestoreCreatedFileUndoTest UndoHistoryPersistenceTest UndoHistoryOptionsTest DeviceAbUndoTest MidiBindingUndoTest NoteNoOpEditUndoStepTest UndoHonestyTest UndoHonestyStateTest DeviceMovesUndoTest ScriptDawRemovalUndoTest ScriptDawModelUndoStepTest SampleEditorUndoKeyTest AutomationLaneUndoOrderGuiTest UndoHistoryPanelTest PluginGestureUndoTest PianoRollUndoKeyTest ControlSessionRecordLandUndoTest ControlNoteNoOpUndoTest -j4` | 0 | `build-4-family-targets.log` |
| record-bounds fixture build, first attempt | `cmake --build build --target ReversibilityRecordBoundsTest -j4` | 2 | `build-5-record-bounds.log`: `qBound<qint64>` overload ambiguity |
| record-bounds fixture build | `cmake --build build --target ReversibilityRecordBoundsTest -j4` | 0 | `build-5b-record-bounds.log` |
| record-bounds run | `ctest -R '^ReversibilityRecordBoundsTest$' --output-on-failure` | **0** | `test-5b-record-bounds.log`: 7 passed, 0 failed |
| 4b patch (product files only) | `git diff -- include/ControlReversibility.h src/core/ControlTransactions.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| 4b revert (first test file form) | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b RED build/run (first form) | `cmake --build build --target zene UndoBoundsTest -j4` then `ctest -R '^UndoBoundsTest$' --output-on-failure` | 0 / **8** | `build-6-reverted.log`, `test-6-red-reverted.log` (`Actual 3`, `Expected 8`) |
| 4b reapply (first form) | `git apply .../logs/fix.patch` | 0 | — |
| 4b GREEN build/run (first form) | `cmake --build build --target zene UndoBoundsTest ReversibilityContractTest ReversibilityRecordBoundsTest -j4` then `ctest -R '^UndoBoundsTest$' --output-on-failure` | 0 / **0** | `build-7-restored.log`, `test-7-green-restored.log` |
| move regression to its own file after file-length gate failure | new `tests/src/core/TransactionRecordBudgetTest.cpp`, UndoBoundsTest restored to HEAD, registered in CMake/fork-sources/all-sources | — | `gates-1.log` showed `NEW: new file over 500 lines: tests/src/core/UndoBoundsTest.cpp (508)` |
| new test target configure/build, first attempt | `cmake --build build --target zene TransactionRecordBudgetTest -j4` | 2 | `build-9-newtest.log`: Makefile regenerated, then `No rule to make target 'TransactionRecordBudgetTest'` (stale make target list in the same invocation) |
| new test target build | `cmake --build build --target TransactionRecordBudgetTest -j4` | 0 | `build-10-newtest.log` |
| new test GREEN run (fix still applied) | `cd build/tests && ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **0** | `test-9-newtest-green.log` |
| 4b revert (final test) | `git apply -R .../logs/fix.patch` | 0 | — |
| 4b RED build | `cmake --build build --target zene TransactionRecordBudgetTest -j4` | 0 | `build-11-reverted.log` |
| 4b RED run (final test) | `cd build/tests && ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **8** | `test-10-red-reverted.log`: `Actual 3`, `Expected 8`, `Loc: TransactionRecordBudgetTest.cpp(124)` |
| 4b reapply (final) | `git apply .../logs/fix.patch` | 0 | — |
| 4b GREEN build (final; includes all 22 header includers + 24 family targets) | `cmake --build build --target zene TransactionRecordBudgetTest UndoBoundsTest <header/family targets listed above> -j4` | 0 | `build-12-restored-final.log` |
| 4b GREEN run (final test) | `cd build/tests && ctest -R '^TransactionRecordBudgetTest$' --output-on-failure` | **0** | `test-11-green-restored.log` |
| final family run | `cd build/tests && ctest -R 'Undo|Reversib' --output-on-failure -j4` | **0** | `test-12-family-final.log`: 28/28 passed |

## Self-check

- **Regression test fails without the product fix and passes with it:** final test
  `TransactionRecordBudgetTest::largeBeforeStatesDoNotEvictRecordsAheadOfTheirSteps()`: after
  `git apply -R .../logs/fix.patch` (EXIT 0) and rebuild (EXIT 0), `ctest -R '^TransactionRecordBudgetTest$'`
  gave EXIT 8 (`Actual 3`, `Expected 8`, `test-10-red-reverted.log`). After `git apply .../logs/fix.patch`
  (EXIT 0) and rebuild (EXIT 0), the same run gave EXIT 0 (`test-11-green-restored.log`). The patch
  contains only `include/ControlReversibility.h` and `src/core/ControlTransactions.cpp`, no tests.
- **Deterministic:** no wall-clock timing, sleeps, timers or races in the new test. It injects eight
  transaction structs directly and reads deterministic journal serials.
- **At the cause and complete:** the root cause is the 64× cap mismatch; it is fixed at the constant and
  pinned by a compile-time assertion. All callers of `trimTransactions` (`recordTransaction` and
  `extendTopTransaction`/`extendForMergedStep`) use the same cap and accounting. The opposite-direction
  refusal for a lowered stack budget remains unchanged.
- **No collateral damage:** no project/save format changed; no new check rejects a caller. The only
  existing test fixture affected by raising the cap was updated to build enough automation points for the
  larger cap while keeping all its assertions; `ReversibilityRecordBoundsTest` (7 passed, EXIT 0) and the
  full 28-test `Undo|Reversib` family pass.
- **Realtime / undo / commands:** no audio-thread code changed; no control command added; undo remains
  one honest step per command; the record list is not a second undo stack.
- **Registration and gates:** new test registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`,
  `tests/all-sources.txt`; `include/ControlReversibility.h` is already in `tests/fork-sources.txt`, and
  `src/core/ControlTransactions.cpp` already has a `tests/upstream-modifications.txt` entry.
  `python3 .../qwen/feature_check.py <worktree>` after staging gave EXIT 0, `RESULT: PASS`, every row
  PASS (`logs/gates-2.log`). The earlier unstaged run `gates-1.log` (EXIT 1) failed only on
  `file-length` for the former test location, which was resolved by moving the regression to its own
  file. Submit-check results are in the session logs.

## Other findings

- Historical documents (`docs/reports/SESSION-API-PROOF-TRANSCRIPT-2026-09-15.md`,
  `docs/INDEPENDENT-NOTES-READ.md`) still quote the old `cap_bytes: 262144`; they are dated records and
  were not rewritten.
- A `control.transactions` reply can now carry up to ~6.4 MiB in the shipped configuration (100 records at
  the 64 KiB per-command cap); no reply-size limit exists and none was added here.
