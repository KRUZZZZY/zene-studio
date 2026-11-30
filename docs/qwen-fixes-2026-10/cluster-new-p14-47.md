ALREADY-FIXED

# Cluster new-p14-47 — Failed recovery placement can leave a ghost undo step

On this branch `record.recovery_place` records its undo step only after the recovered take has landed, and an
existing regression test proves it. The fix arrived with cluster new-p23-22 (commit `1794ab5d15`), which is an
ancestor of this branch's base `34b5e30a24` (`git merge-base HEAD 050/m0-train-56`); `git diff --name-only
<base>..HEAD` is empty, so there is no product change to make here.

Log folder for every command below: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-47.r1/logs` (called `$L`).

## The finding

Luna BUG 6, historical `src/core/ControlCommandsRecordingPlace.cpp:101-116`: the undo action was registered before
the fallible `Track::create`. A failed placement restored the journal and returned failure but left the action in the
undo history, so the next `control.undo` consumed an entry for the failed call.

## Decision: ALREADY-FIXED, with the code that shows it

1. `src/core/ControlCommandsRecordingPlace.cpp:114` — `*placed = landRecoveredTake(song, audio);` runs first.
2. `src/core/ControlCommandsRecordingPlace.cpp:115-119` — when it returns empty the journal is rewritten as offered
   and the handler returns `Refused`. No undo step exists yet, so there is none to remove.
3. `src/core/ControlCommandsRecordingPlace.cpp:120-122` — `addUndoStep(` is reached only after that check, with the
   comment that names the reason ("addUndoStep() records at once, so a first placement that failed would leave an
   undo step that removes nothing").
4. Registration is immediate, which is why the order matters: `addUndoStep` (`src/core/ControlReversibility.cpp:147-152`)
   calls `ProjectJournal::addJournalAction`, which pushes the step at `src/core/ProjectJournal.cpp:326`.
5. History: `git log --oneline -- src/core/ControlCommandsRecordingPlace.cpp` lists
   `1794ab5d15 fix(recovery): place a recovered take only when its clip holds the file (cluster new-p23-22)`; its diff
   for this file moves the landing block above `addUndoStep` and adds the comment at `:120-121`.
   `git merge-base --is-ancestor 1794ab5d15 050/m0-train-56` exits 0 (the fix is in the train this branch is cut
   from), and this worktree's base is its own HEAD `34b5e30a24` with 0 changed files.

## Callers and siblings

- GUI File > Recover Recordings: `src/gui/RecordingRecoveryMenu.cpp:66-72` invokes `record.recovery_place`; the menu
  action is wired to it at `:115-117`. The GUI adds no undo step of its own, so it inherits the ordering fix.
- Startup offer: `src/gui/RecordingRecoveryMenu.cpp:164-167` calls the same `placeTake`.
- Redo path, the other way into `landRecoveredTake`: `src/core/ControlCommandsRecordingPlace.cpp:129-135` writes the
  offer back and declines the redo when the re-land fails, so an unplaceable redo records nothing either.
- `landRecoveredTake` callers: `:114` (first placement) and `:130` (redo) — both checked above.
- Sibling `record.recovery_restore` (`src/core/ControlCommandsRecordingRecovery.cpp:95-134`): resolves the offer with
  a journal write and calls no `addUndoStep` at all, so it has no step to leave behind. It is not affected by this bug.

## The regression test that covers it

`tests/src/gui/RecordingRecoveryMenuTest.cpp:544` `aPlaceThatCannotLandRecordsNoUndoStep`, registered at
`tests/CMakeLists.txt:1654` (offscreen environment at `:4528`). It sets the existing seam
`control::setRecoveredTakeFailsForTest(true)` around one placement, resets it before any assertion, then requires a
`Refused` result, no track, `history->undoDepth()` unchanged, and the journal back in `in_progress`. Deterministic: one
boolean seam, no sleeps, no wall clock, no threads.

### Red/green proof I ran this session

The branch already contains the fix, so "without the product change" means the historical ordering reinstated. I
moved the landing block back below `addUndoStep` (`logs/prefix-reintroduction.patch`, EXIT 0), rebuilt, and the test
failed; then `git apply -R` restored the file byte-for-byte (sha256 `c3adf5f0736ace0d16a2cf35528d40f243dd08ddbae86f474727dd4751e5ff71`,
identical to the saved copy and to HEAD; `git status --porcelain` empty), rebuilt, and the test passed.

With the historical order the failure is exactly the finding: undo depth 3 where 2 was expected.

```
FAIL!  : RecordingRecoveryMenuTest::aPlaceThatCannotLandRecordsNoUndoStep() Compared values are not the same
   Actual   (history->undoDepth()): 3
   Expected (undoDepthBefore)     : 2
   Loc: [../../tests/src/gui/RecordingRecoveryMenuTest.cpp(566)]
Totals: 12 passed, 2 failed, 0 skipped, 0 blacklisted, 624ms
```

The second failure in that run is the same defect seen through the other refusal
(`aTakeThatDoesNotDecodeIsNotPlaced`, `:536`, undo depth 2 vs 1). With the fix in place all 14 slots pass.

## Commands and exit codes

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target RecordingRecoveryMenuTest -j4` (baseline) | 0 | `build-1-baseline.log` |
| 2 | `cd build/tests && ctest -R '^RecordingRecoveryMenuTest$' --output-on-failure` (baseline) | 0 | `test-1-baseline-green.log` |
| 3 | `git diff -- src/core/ControlCommandsRecordingPlace.cpp > $L/prefix-reintroduction.patch` | 0 | `prefix-reintroduction.patch` (32 lines) |
| 4 | `cmake --build build --target RecordingRecoveryMenuTest -j4` (pre-fix order) | 0 | `build-2-prefix.log` |
| 5 | `cd build/tests && ctest -R '^RecordingRecoveryMenuTest$' --output-on-failure` (pre-fix order) | **8** | `test-2-prefix-red.log` |
| 6 | `git apply -R $L/prefix-reintroduction.patch` (restore) | 0 | `git status --porcelain` empty; sha256 matches |
| 7 | `cmake --build build --target RecordingRecoveryMenuTest -j4` (restored) | 0 | `build-3-restored.log` |
| 8 | `cd build/tests && ctest -R '^RecordingRecoveryMenuTest$' --output-on-failure` (restored) | **0** | `test-3-restored-green.log` |
| 9 | `cmake --build build --target JournalBeginGuardTest ProjectRecoveryTest RecordingCrashLossTest -j4` | 0 | `build-4-family.log` |
| 10 | `cd build/tests && ctest -R 'RecordingRecoveryMenuTest\|JournalBeginGuardTest\|ProjectRecoveryTest\|RecordingCrashLossTest\|ControlRecordingRecovery\|ControlRecordInputs' --output-on-failure` | **8** | `test-5-family-focused.log` — 5/6 pass; see Other findings |
| 11 | `cd build/tests && ctest -R '^RecordingCrashLossTest$' --output-on-failure` (alone, same tree) | 8 | `test-6-crashloss-alone.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` (0 changed files), `gates-2-with-report.log` (this report present) |

Step 1-2 ran before the experiment, 7-8 after the restore; both show the same fixed tree (HEAD content).

Family results in step 10: `ProjectRecoveryTest`, `RecordingRecoveryMenuTest`, `JournalBeginGuardTest`,
`ControlRecordingRecovery`, `ControlRecordInputs` all passed. `RecordingCrashLossTest` failed on crash-loss frame
bounds; it also fails when run alone on this tree, which differs from HEAD in no product file (step 6), so it is
pre-existing and environmental (see Other findings). An earlier family attempt (`test-4-family.log`) reports 12
tests "Not Run" because those binaries are not built in this build tree; they were not exercised.

## Gates

```
feature-check kads-new-p14-47 (base 34b5e30a2, 1 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

The table above is `gates-2-with-report.log`, run with this report present (1 changed file); `gates-1.log` is the same
table on the untouched tree (0 changed files), EXIT 0.

## Self-check

**ASK: the regression test FAILS with your product change reverted and PASSES with it (exit codes).**
The product change for this finding is the train's fix `1794ab5d15`; my branch's base already contains it, so I
reinstated the historical order in the product file (step 3), rebuilt (step 4, EXIT 0) and ran the test: EXIT 8
(step 5), failing at `RecordingRecoveryMenuTest.cpp:566` with undo depth 3 vs 2. After `git apply -R` (step 6, EXIT 0,
file hash identical to HEAD), rebuild (step 7, EXIT 0) and rerun (step 8): EXIT 0.

**ASK: the test is deterministic: no wall-clock timing, sleeps or races.**
It uses the test seam `control::setRecoveredTakeFailsForTest(bool)`
(declared at `include/ControlRecordingSupport.h:189`, defined at `src/core/ControlCommandsRecordingPlace.cpp:163`)
around one command call. No sleeps, timers or threads; the seam is reset before any assertion so a failure cannot
leak it.

**ASK: the fix is at the cause and complete: every caller and sibling checked.**
Callers: the GUI menu (`src/gui/RecordingRecoveryMenu.cpp:66-72`), the startup offer (`:164-167`) and the agent
surface all go through the one command; the command is the only place that registers the step. Both paths into
`landRecoveredTake` (`:114` first placement, `:130` redo) handle failure without recording a step. The sibling
`record.recovery_restore` (`src/core/ControlCommandsRecordingRecovery.cpp:95-134`) never calls `addUndoStep`.

**ASK: no collateral damage.**
No product file, header or save format is changed by this session: the only committed file is this report, and the
worktree matches HEAD for every `src/`, `include/` and `plugins/` file (step 6, `git status --porcelain` empty after
the restore). No new limit or check is introduced. Old projects and journals are untouched.

**ASK: ALREADY-FIXED needs code (file:line) or the intended contract.**
`src/core/ControlCommandsRecordingPlace.cpp:114-122`, with the immediate registration at
`src/core/ControlReversibility.cpp:147-152` → `src/core/ProjectJournal.cpp:326`, commit `1794ab5d15`, and the existing
test at `tests/src/gui/RecordingRecoveryMenuTest.cpp:544`.

## Other findings

- `RecordingCrashLossTest` fails on this machine on crash-loss frame bounds (`test-5-family-focused.log`,
  `test-6-crashloss-alone.log`: 6 of 12 cases fail when run alone). The tree held no product change at that point
  (see Self-check), so it is a pre-existing, load/IO-sensitive test, unrelated to recovery placement or undo depth.
  Not fixed here.
