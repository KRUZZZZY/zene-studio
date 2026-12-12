FIXED

# cluster new-p15-161 — Snapshot pruning discarded the snapshot a merged edit needs

## The finding and the code it names

The finding: with the saved-history step limit at 1, a command that pushes two object
checkpoints in one edit has its first checkpoint's snapshot pruned away by the second
push; the merge then keeps the *earliest* checkpoint's snapshot — now empty — and the
command ends up with ONE undo step that carries no snapshot although the edit captured
one (`src/core/ProjectJournalSnapshots.cpp`, historical lines 158-173).

What the code does on this line (`docs/UNDO-HISTORY-PERSISTENCE.md` §2 "How it works"):

- one edit captures the project **once**: `ProjectJournal::beginEdit()`
  (`src/core/ProjectJournalSnapshots.cpp:54`) takes `m_pendingSnapshot` and every step
  the edit pushes is handed that same capture
  (`snapshotForObjectStep()`, `src/core/ProjectJournalSnapshots.cpp:81-94`);
- both merge paths keep the **earliest** copy: `mergeCheckpointsFrom()`
  (`src/core/ProjectJournal.cpp:411-414`) takes `at(depth).snapshot`, the first step of
  the window, and `coalesceTopStepIntoPrevious()`
  (`src/core/ProjectJournalBounds.cpp:148`) discards the newer step and keeps the older
  one — "earliest capture wins", the same rule as the object captures;
- `trimUndoStack()` prunes on **every push**
  (`src/core/ProjectJournalBounds.cpp:208`), and `pruneSnapshots()`
  (`src/core/ProjectJournalSnapshots.cpp:158`) dropped every step below the newest
  `keep` — so with `keep == 1` the second push of an edit dropped the FIRST step's
  reference. The state itself stayed alive in the second step, so the drop freed
  nothing, but the merge only looks at the first step and found `nullptr`.

Verdict: **REAL**. Reproduced before the fix (RED run below): the merged step was
`{"saved_steps":0,"dropped_oldest":1,...}` instead of `saved_steps:1` — the edit was
undone-able in the session but the history it had captured was not saved.

## The fix (one file, `src/core/ProjectJournalSnapshots.cpp`)

`pruneSnapshots()` no longer resets a step's snapshot when a **newer step still holds
the very same capture** (`src/core/ProjectJournalSnapshots.cpp:168-194`). Such a reset
frees no memory (the `shared_ptr` is alive one step above), and it is exactly the
earliest copy a merge keeps, so skipping it restores the contract without weakening the
bound:

- the bound is still `planPersist(...)`: only the newest `keep` steps' snapshots are
  kept, and memory is still bounded by the same states (nothing kept alive that was not
  already alive);
- with persistence OFF (`capturing == false`) every snapshot is still dropped and its
  size set to -1 (`:172-177`) — the contract `aSettingThatDropsSnapshotsIsNotReversible`
  and cluster-new-p10-66 rely on;
- steps whose states are distinct (the ordinary case, and every loaded step) are dropped
  exactly as before;
- no allocation, lock, wait or log was added: the new work is pointer comparisons in a
  loop over a stack that holds at most `keep`-bounded steps. `pruneSnapshots()` runs from
  the journal's push/trim path on the control/GUI thread, never the audio thread.

Why not "defer pruning until after the merge" as the finding suggests: the merge is the
caller's (`ControlRegistry::runHandler` calls `mergeCheckpointsSince()` **after**
`endEdit()`, `src/core/ControlRegistry.cpp:504`), so a deferral inside the journal could
only postpone to `endEdit()` — before the merge — or to the next push, which would leave
every command's older snapshots in memory between commands (the bound would stop holding
exactly where it matters). The identity test fixes the reported case at the cause and
cannot keep a state alive that the bound wanted gone.

Honest limit, unchanged and not a regression: when TWO commands with **distinct**
captures coalesce (`coalesceTopStepIntoPrevious`) and the earlier capture was already
pruned, the surviving step still has no snapshot. That state is not recoverable from
what is left in the stack, and substituting the later capture would make the persisted
undo restore the wrong pre-gesture state, so the save keeps reporting the step as
`dropped_oldest` (honest) instead of storing a wrong snapshot.

## The regression test

`tests/src/core/UndoHistoryOptionsTest.cpp`, slot
`aMergedStepKeepsTheSnapshotItsEditCaptured` (a fourth case in the file, and in its
header comment). It is deterministic:

- the real policy (`project.set_undo_history on`, `settings.set undohistory/steps 1`),
  the real capture (`Song::captureUndoSnapshot`), the real merge
  (`mergeCheckpointsSince`) and the real save (`project.save`);
- only the command is simulated, by the same public journal sequence
  `ControlRegistry::runHandler` performs: `beginEdit()`, two `addJournalCheckPoint()`
  pushes, `endEdit()`, `mergeCheckpointsSince(serialBefore)`;
- no wall clock, no sleep, no thread, no coalescing window: the window cannot make this
  flaky because the merge is called directly, as the dispatcher calls it.

It asserts the merged step is ONE step and that the save writes ONE `<z:undostep`
(`saved_steps == 1`). Without the fix the save reports `saved_steps:0,
dropped_oldest:1`; with it, 1.

## Commands and exit codes (copied from the logs)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-161.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-161`.

| step | command | exit |
| --- | --- | --- |
| RED build (test only, no product change yet) | `cmake --build build --target UndoHistoryOptionsTest -j4 > logs/build-1-red.log 2>&1` | 0 (`build-1-red.log` `EXIT=0`) |
| RED run | from `build/tests`: `ctest -R "^UndoHistoryOptionsTest$" --output-on-failure > logs/test-1-red.log 2>&1` | **8** — `FAIL! UndoHistoryOptionsTest::aMergedStepKeepsTheSnapshotItsEditCaptured() ... saved_steps:0, dropped_oldest:1`; `Totals: 5 passed, 1 failed` |
| GREEN build | `cmake --build build --target zene UndoHistoryOptionsTest -j4 > logs/build-2-green.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| GREEN run | `ctest -R "^UndoHistoryOptionsTest$" --output-on-failure > logs/test-2-green.log 2>&1` | 0 (`100% tests passed out of 1`, `CTEST_EXIT=0`) |
| family build | `cmake --build build --target UndoBoundsTest UndoHistoryPersistenceTest UndoHistoryOptionsTest SessionCheckpointTest SessionCheckpointBudgetTest UndoHonestyTest UndoHonestyStateTest UndoHistoryPanelTest -j4 > logs/build-3-family.log 2>&1` | 0 (`EXIT=0`) |
| family run | from `build/tests`: `ctest -R "^(UndoBoundsTest\|UndoHistoryPersistenceTest\|UndoHistoryOptionsTest\|SessionCheckpointTest\|SessionCheckpointBudgetTest\|UndoHonestyTest\|UndoHonestyStateTest\|UndoHistoryPanelTest)$" --output-on-failure > logs/test-4-family.log 2>&1` | 0 — `100% tests passed out of 8`, `EXIT=0` |

### 4b — the test catches the bug (product change reverted and restored)

| step | command | exit |
| --- | --- | --- |
| patch of the product file | `git diff -- src/core/ProjectJournalSnapshots.cpp > logs/fix.patch` | 0 (`GIT_DIFF_EXIT=0`, `logs/proof-3b-diff.log`) |
| revert | `git apply -R logs/fix.patch` | 0 (`GIT_APPLY_REVERSE_EXIT=0`, same log) |
| rebuild | `cmake --build build --target UndoHistoryOptionsTest -j4 > logs/build-7-red3.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| run without the fix | `ctest -R "^UndoHistoryOptionsTest$" --output-on-failure > logs/test-8-red3.log 2>&1` | **8** — the same assertion, `saved_steps:0` |
| restore | `git apply logs/fix.patch` | 0 (`GIT_APPLY_EXIT=0`, `logs/proof-3c-reapply.log`) |
| rebuild | `cmake --build build --target zene UndoHistoryOptionsTest -j4 > logs/build-8-green4.log 2>&1` | 0 (`BUILD_EXIT=0`) |
| run with the fix | `ctest -R "^UndoHistoryOptionsTest$" --output-on-failure > logs/test-9-green4.log 2>&1` | **0** — `100% tests passed out of 1` |

The same round was run once more before the final shape of the loop was settled
(`logs/proof-1-diff.log`, `build-4-red2.log`, `test-5-red2.log` EXIT=8,
`proof-2-reapply.log`, `build-5-green2.log`, `test-6-green2.log` EXIT=0); the table
above is the final product code that is committed.

### Gates

`PYTHONPATH=$TMP/lizard-site FEATURE_CHECK_LOG_DIR=<logs>/gates-1 python3
/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — exit 0,
`logs/feature-check-1.log` (re-run after the commit as `logs/feature-check-2.log`,
gates-2, 3 changed files):

```
feature-check kads-new-p15-161 (base 34b5e30a2, 2 changed files; logs in .../logs/gates-1)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

`lizard` (the complexity gate's tool) is **not installed** in this image
(`python3 -m lizard` → `No module named lizard`; `~/.local` is read-only for pip), so
without help the ratchet rows pass vacuously (`the script exits 2, prints no REGRESSION
line`). To measure them for real the wheel was installed into a scratch dir under the run
folder and the gate ran with `PYTHONPATH` pointing at it. Measured on the final files
(`logs/lizard-4-csv-final.log`): `ProjectJournal::pruneSnapshots` NLOC 27, **CCN 9**
(was CCN 5 — target is ≤ 10, and it is not in the over-target list of
`logs/gates-1/complexity.log`, which scanned 29106 functions), and the new test slot
CCN 1. `tests/src/core/UndoHistoryOptionsTest.cpp` is 229 lines (the file was 184).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** `logs/test-8-red3.log`: `CTEST_EXIT=8`, the assertion
  `report...saved_steps == 1` returned FALSE with `saved_steps:0, dropped_oldest:1`;
  `logs/test-9-green4.log`: `CTEST_EXIT=0`, `100% tests passed out of 1`. The exact
  commands are in the 4b table above (`git apply -R` → rebuild → run → `git apply` →
  rebuild → run).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
  injected values it uses).** It uses no clock at all. The policy bounds are set
  explicitly (`undohistory/steps = 1`), the capture is the real
  `Song::captureUndoSnapshot()` via the real `UndoHistory` policy, and the coalescing
  window is bypassed by calling `mergeCheckpointsSince(serialBefore)` directly — the same
  call `ControlRegistry::runHandler` makes — so neither the 400 ms window nor scheduling
  can change the outcome. Single-threaded, in-process, `QTEST_GUILESS_MAIN`.
- **The fix is at the cause and complete: every caller and sibling of what you changed
  was checked and stays consistent.** Callers of `pruneSnapshots()`: `trimUndoStack()`
  (`src/core/ProjectJournalBounds.cpp:208`, after every push) and
  `applySnapshotPolicy()` (`include/ProjectJournal.h:311`, the setting change). Both go
  through the same function and are unchanged in behaviour except for the case fixed
  here. The two merge paths read the same value and are consistent with "earliest
  capture wins": `mergeCheckpointsFrom()` (`src/core/ProjectJournal.cpp:413`) and
  `coalesceTopStepIntoPrevious()` (`src/core/ProjectJournalBounds.cpp:148-173`, keeps the
  older step). `stepSnapshots()`/`planPersist()` — what a save keeps — are untouched, so
  a save still keeps at most `keepSteps` steps (the merged-step test and
  `theCapsDropTheOldestAndAnOversizeStepIsReported` both pass). `pushLoadedStep()` gives
  every loaded step its own snapshot, so those are still dropped exactly as before. The
  `capturing == false` branch still drops every snapshot and sets `snapshotBytes = -1`
  (`aSettingThatDropsSnapshotsIsNotReversible` passes). `savedSnapshotCount()` (the
  reversibility of `project.set_undo_history`,
  `src/core/ControlCommandsUndoHistory.cpp:72-81`) can only count the same or more
  snapshots inside an edit window, which no setting change can run in. The unchanged
  distinct-captures coalescing case is described under "Honest limit" above.
- **No collateral damage: old projects and saved data still load as before, and any limit
  or check you added does not hit other callers that legitimately exceed it.** No reader,
  writer, format or file-name change: the patch only stops a `shared_ptr` reset that
  freed nothing. A step without a snapshot, a single-push command, a load and persistence
  off all take exactly the old path. The bound still drops every state the newest `keep`
  steps do not hold, so no other caller sees its limit relaxed: the only extra reference
  kept is one that was already alive one step above.
- **ALREADY-FIXED / FALSE-POSITIVE code or contract evidence.** Not applicable — the
  verdict is FIXED; the RED run above is the evidence that the defect was present on this
  branch before the change.
- **Realtime / undo / commands.** `pruneSnapshots()` is reached only from the journal's
  push/trim and from a setting change, on the control/GUI thread; the added work is
  pointer comparisons, no allocation, no lock, no wait, no log. The change does not touch
  an undo step's contents, only whether its snapshot reference survives; the test asserts
  the edit is still exactly ONE step (`journalDepth() == 1`). No control command was added
  or changed, so `ControlCommandsSnapshot` is untouched.
- **Registration and gates.** No new file: `src/core/ProjectJournalSnapshots.cpp` and
  `tests/src/core/UndoHistoryOptionsTest.cpp` are both already listed in
  `tests/fork-sources.txt` (checked with `sed -n` over that file; it ends with a newline).
  `tests/upstream-modifications.txt` is untouched (no inherited file changed;
  `ProjectJournalBounds.cpp`/`ProjectJournal.cpp` are read-only evidence here). All eight
  gate rows PASS (`logs/feature-check-1.log`, `RESULT: PASS`, exit 0).
- **No skip was added.** The new case has no `QSKIP`/`QEXPECT_FAIL`; it runs on this
  machine.
- **GUI.** No `src/gui` file changed, so the GUI harness and a screenshot do not apply.

## Other findings

1. When a step's snapshot was **captured and then pruned**, `project.save` reports it
   under `dropped_oldest`, not `unavailable` (RED log: `dropped_oldest:1,
   unavailable:0`), because `snapshotBytes` is kept when persistence is on. That matches
   the documented intent ("their sizes are remembered so a save can say why they are
   gone"), but the two counters are easy to confuse with "never captured".
2. The coalescing case with two distinct captures (see "Honest limit") is unchanged and
   still loses the earlier snapshot when the step limit is smaller than 2. Fixing it
   would need the coalescing decision inside the journal, or a memory bound that counts
   states differently; not attempted here.
3. Environment: `lizard` is missing from this image, so the complexity/file-length
   ratchet rows in `feature_check.py` pass without measuring anything unless
   `PYTHONPATH` provides it (see Gates above). This is a tooling gap, not a gate change.
4. In this ctest environment `UndoHistoryOptionsTest` logs
   `"The plugin \"tripleoscillator\" wasn't found"` (its `LMMS_TEST_PLUGIN_DIR` module is
   not on the path at run time). The pre-existing cases in the file still pass, and the
   new case does not depend on a plug-in (it checkpoints a track). Not investigated
   further, as it is outside this finding.
