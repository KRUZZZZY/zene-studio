FIXED

# Cluster 3052 — Async mastering inserts its undo step out of transaction order

## Verdict and cause

REAL. `mastering.run` answers with an ACK, so the registry records its transaction from the
REPLY, with **no journal step** and `inverse.applies = "journal_later"`
(`src/core/ControlCommandsMasteringRun.cpp:390`, the `journal_later` exemption in
`src/core/ControlRegistry.cpp:660-668`). The run's actual undo step is the ACTION checkpoint
pushed later, when the render child finishes
(`recordMasteringUndo`, `src/core/ControlMasteringSupport.cpp:309-321`).

Before this fix that completion left the record saying `step: 0` and left it BELOW the record
of a command that ran while the render was in flight. `control.undo` reads the NEWEST record
(`src/core/ControlCommandsControl.cpp:465-470`) and compares its step with the journal's top
(`unrecordedJournalTop`, `:414-419`). With another command on top, the run's own step - which
IS the journal's top - was taken back as `undone_command: "unrecorded edit"`
(`:431-444`): no command named, `unrecorded_edit: true`, and the record kept claiming
`step: 0` for the rest of the session, so every later read of the history
(`control.transactions`, the GUI's undo panel) still saw a record that describes no step.

The earlier `SKIPPED-SCOPE` attempt refused the finding because `applies: "journal_later"` is
deliberate. It is - and it is untouched: an in-flight run still has no step and its record
still says `journal_later`, which is what `:434-439` honours. What was missing is the other
half of the same contract: when the step ARRIVES, the record must learn about it.

## The fix

- `include/ControlRegistry.h:261-273`, `src/core/ControlTransactions.cpp:126-161`:
  `ControlRegistry::adoptDeferredStep(commandId, step)` finds the NEWEST record of that
  command still waiting for its step (`step == 0` and `applies == "journal_later"`), gives it
  the serial, rewrites `applies` to `"journal"` (the inverse is an ordinary journal inverse
  once the step exists), re-measures its bytes and moves it to the END of the record list -
  the step it describes is the journal's top, and `control.undo` resolves the top step through
  the newest record. `trimTransactions()` still applies, so the two record caps are unchanged.
- `src/core/ControlMasteringSupport.cpp:307-333`: `recordMasteringUndo` reads the journal's top
  serial BEFORE it pushes the step and, only when the serial really changed, hands it to
  `adoptDeferredStep("mastering.run", step)`. Reading the serial instead of assuming it means
  a push the journal refused (not journalling) is never adopted.
- The ACK, the child process, the inverse closure, the `journal_later` escape in
  `control.undo` and `recordCompletedEdit` (the other async seam) are unchanged.

## Regression test

`tests/src/core/MasteringUndoFailureTest.cpp`, slot `aCompletedRunOwnsTheStepItLeaves`
(helpers `runInterveningEdit` and `completeOneRun`, `:136-191`). The fixture is the ACK's own
payload (`masteringRunInverse(outDir, {}, before, /*createdKnown=*/false)`), an intervening
mutating command that pushes its own journal action through the registry, and the production
completion `completeMasteringRun` driven with a hand-written report file - no child process,
no clock, no sleep. It asserts the record now names the journal's top and is the newest
record, and that `control.undo` answers `undone_command: "mastering.run"` with no
`unrecorded_edit`, takes the run's file back and leaves the intervening command's edit in
place.

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/3052.r1/logs/`)

Red, before the product change (test only):

```
cmake --build build --target MasteringUndoFailureTest -j4                       EXIT=0   build-1.log
cd build/tests && ctest -R "^MasteringUndoFailureTest$" --output-on-failure     EXIT=8   test-1-red.log
   FAIL! aCompletedRunOwnsTheStepItLeaves: top->command "test.mastering_intervening_edit" != "mastering.run"
```

Green, with the fix:

```
cmake --build build --target MasteringUndoFailureTest -j4                       EXIT=0   build-3.log
cd build/tests && ctest -R "^MasteringUndoFailureTest$" --output-on-failure     EXIT=0   test-2-green.log
cmake --build build --target MasteringTest MasteringSequenceTest \
  ControlRegistryNestingTest ControlRegistryObserverTest ControlRegistryFailedEditTest \
  ControlRegistryTest UndoBoundsTest UndoHonestyTest UndoHonestyStateTest -j4    EXIT=0   build-4-family.log
ctest -R "^(MasteringUndoFailureTest|MasteringTest|MasteringSequenceTest|ControlRegistryNestingTest|\
ControlRegistryObserverTest|ControlRegistryFailedEditTest|ControlRegistryTest|UndoBoundsTest|\
UndoHonestyTest|UndoHonestyStateTest)$"                                          EXIT=8   test-3-family.log
   9 of 10 passed. The one failure is MasteringSequenceTest, whose FIRST case fails because its
   document template cannot be written: "the mastering template could not be written to
   /home/kruzzzzy/.cache/MasteringSequenceTest/document-templates/mastering.mpt". `mkdir -p
   /home/kruzzzzy/.cache/MasteringSequenceTest-probe` in this session answers "Read-only file
   system" (EXIT=1), so the failure is the sandbox's read-only ~/.cache, not this change.
cmake --build build --target zene -j4                                           EXIT=0   build-7-zene.log
cd build/tests && ctest -R "^ControlMasteringCommands$" --output-on-failure      EXIT=0   test-6-live-mastering.log
   the real binary: mastering.run -> poll completed -> control.undo takes the files back (14.17 s)
```

Step 4b, the same test with the product hunks reversed and restored:

```
git diff -- include/ControlMasteringSupport.h include/ControlRegistry.h \
  src/core/ControlMasteringSupport.cpp src/core/ControlTransactions.cpp > logs/fix.patch   EXIT=0
git apply -R logs/fix.patch                                                     EXIT=0
cmake --build build --target MasteringUndoFailureTest -j4                       EXIT=0   build-5-red.log
cd build/tests && ctest -R "^MasteringUndoFailureTest$" --output-on-failure     EXIT=8   test-4-red-after-revert.log
git apply logs/fix.patch                                                        EXIT=0
cmake --build build --target MasteringUndoFailureTest -j4                       EXIT=0   build-6-green-again.log
cd build/tests && ctest -R "^MasteringUndoFailureTest$" --output-on-failure     EXIT=0   test-5-green-after-reapply.log
```

Gates (after the commit):

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>          EXIT=0   feature-check-2.log
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length
```

## Test matrix

| path | covered by |
| --- | --- |
| normal: ACK record, intervening command, completion, `control.undo` | `aCompletedRunOwnsTheStepItLeaves` |
| failure: the completion's failed branch records no step, so nothing is adopted | unchanged; `undoReportsACreatedFileItCouldNotRemove`, `undoReportsAFileItCouldNotWriteBack`, `controlUndoReportsTheMasteringFailure` still pass |
| exhaustion: record caps after the move; a refused journal push | `trimTransactions()` runs after the move (code path); `step != stepBefore` guards a refused push (code path) |
| reconfiguration: a second run after a failed one | adoption takes the NEWEST deferred record (loop from the end, `ControlTransactions.cpp:132-142`), so an earlier failed run's record is never written into |
| audio thread | no render/process/play code touched; the adoption runs on the application thread in the child's completion, beside the record bookkeeping that already existed |
| supported platforms | Qt 5/Qt 6-safe containers and `QJsonObject` only; no new API, no platform code |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reversed:
  `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest` **EXIT=8**. Restored:
  `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest` **EXIT=0**.
- **Deterministic.** The seam is `completeMasteringRun`, the exported completion the child's
  `finished()` signal drives in production. The report file is written by the test, the ACK
  payload comes from the product's `masteringRunInverse`, the intervening command pushes its
  own journal action, and the only event-loop call is
  `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` to drain the run's
  deferred `QProcess` deletion. No sleep, no wall clock, no child process, no threads.
- **Cause and completeness.** `recordMasteringUndo` was the only place the run's step is
  pushed (its callers: `completeMasteringRun` and the test), and `adoptDeferredStep` now has
  that one caller. The sibling async record - a take's `note.record_on` step
  (`src/core/ControlCommandsNoteRecord.cpp:143-154`, also `journal_later`) - is unaffected:
  adoption requires the record's own command id, `step == 0` and `applies == "journal_later"`,
  and it is only called from the mastering completion. `recordCompletedEdit` (the other async
  seam, `src/core/ControlTransactions.cpp:110-124`) still appends its own record and is
  untouched.
- **No collateral damage.** The ACK is byte-identical (an in-flight run still has no step and
  `journal_later`), the record count is unchanged (one record per step: the deferred record is
  adopted, not duplicated), no saved format, no project section and no record cap changed. A
  second `control.undo` in the same sequence reports what it reports for any pair of ordinary
  commands (`unrecordedJournalTop`, Q050-214), because the record list is not popped; that
  behaviour is the documented one and is unchanged by this fix.
- **Not an ALREADY-FIXED/FALSE-POSITIVE claim.** n/a: the verdict is FIXED. The earlier
  SKIPPED-SCOPE reasoning is answered above - the async ACK shape it defended (`applies:
  "journal_later"` on a record with no step, `ControlCommandsControl.cpp:434-439`) is
  preserved, and this fix only synchronizes the record once the step exists.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  3052` EXIT=0, `RESULT: PASS - submit` (log `submit-check-1.log`), with every ASK item above
  answered here.

## Other findings

- `MasteringSequenceTest` cannot run in this session: it writes
  `~/.cache/MasteringSequenceTest/document-templates/mastering.mpt`, and `~/.cache` is
  mounted read-only here (`mkdir -p ~/.cache/...` answers "Read-only file system", EXIT=1).
  Six of its cases fail at that first setup step; unrelated to this change and unfixed here.
- A mastering run that FAILS records no step and keeps `step: 0` + `journal_later` +
  `reversible: true`. Its record is below the newest one (the intervening command's), so
  `control.undo` never reaches it while that record exists; left alone rather than adding
  speculative behaviour outside this finding.
