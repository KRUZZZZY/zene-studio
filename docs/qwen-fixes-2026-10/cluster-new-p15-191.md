ALREADY-FIXED

# cluster new-p15-191: refused project open and the loaded project's undo steps

Verdict: ALREADY-FIXED on this branch. The defect Luna describes was real before
cluster new-p14-296, and that fix is present here: every post-load rollback in
`pushLoadedSessionForRedo` restores the displaced session AND wholesale reattaches
the journal history held from before the load, which replaces any steps the load
imported. No product change was needed; a regression test covering the missing
combination (refused open whose target carries saved undo history) was added and
passes, and fails when the operative restore line is removed.

## Evidence (code read this session)

- `src/core/SessionCheckpoint.cpp:144-149` — `rollBack` restores the displaced
  session (`restoreCheckpointSession`) and then calls `restoreJournal(checkpoint)`.
- `src/core/SessionCheckpoint.cpp:126-133` — `restoreJournal` copy-reattaches
  `checkpoint.journalBefore->history`; `ProjectJournal::reattachHistory`
  (`src/core/ProjectJournalSnapshots.cpp:214-223`) assigns the stacks outright, so
  steps imported during the load are replaced, not merged.
- `src/core/SessionCheckpoint.cpp:252` — `takeSessionCheckpoint` sets
  `journalBefore` (`holdJournal`) for every Taken checkpoint, and both callers gate
  the post-load path on Taken: `loadProjectWithCheckpoint`
  (`src/core/SessionCheckpoint.cpp:270-271`) and `reloadProjectWithFileStep`
  (`src/core/SessionCheckpoint.cpp:288-296`). There is no post-load rollback with a
  missing held history.
- Both refusal paths in `pushLoadedSessionForRedo` go through `rollBack`:
  snapshot-capture failure (`src/core/SessionCheckpoint.cpp:178-185`) and the
  over-budget pair (`src/core/SessionCheckpoint.cpp:187-191`). The capture-failure
  path is also unreachable through the public API today:
  `Song::captureUndoSnapshot` fails only while a load is running or for a partial
  load with a null skipped-list (`src/core/SongUndoSnapshot.cpp:68`), and
  `pushLoadedSessionForRedo` passes a skipped-list pointer
  (`src/core/SessionCheckpoint.cpp:177`) after the load has returned. Either way it
  shares the same `rollBack`.
- Loaded steps enter via `UndoHistory::loadSteps` (`src/core/UndoHistory.cpp:504`)
  → `ProjectJournal::pushLoadedStep` (`src/core/ProjectJournalSnapshots.cpp:179-191`,
  `loaded = true`). The successful-open undo path discards them explicitly
  (`src/core/SessionCheckpoint.cpp:79-87`); the refused-open rollback discards them
  by the wholesale reattach above.
- This restore is the new-p14-296 fix (`docs/qwen-fixes-2026-10/cluster-new-p14-296.md:37-39`:
  "pushLoadedSessionForRedo (project.open): both refusal paths restore the session
  and the held history (rollBack)"), verified present in the code above, not taken
  on trust.
- Luna's suggested `discardLoadedSteps()` in `rollBack` was NOT added: after
  `restoreJournal` it would delete the displaced session's OWN loaded steps (a
  session that was itself opened with saved history, then dirtied, legitimately
  holds `loaded=true` steps in `journalBefore`), and before `restoreJournal` it
  would be overwritten and a no-op. The wholesale reattach is the correct form.

## Regression test

`aRefusedOpenWithSavedHistoryLeavesNoLoadedSteps` in
`tests/src/core/SessionCheckpointBudgetTest.cpp` (after
`aRefusedOpenKeepsTheDisplacedSessionsUndoAndRedoSteps`, whose target carried no
saved history — the gap this finding is about):

- Target: 24 noisy tracks, undo-history capture on, two renames, save. The test
  asserts `undo_history.written`, then a successful pre-open asserts the fixture
  really imports ≥2 loaded steps (`journalDepth() >= 2`).
- Displaced session: dirty, with one undo step and one redo step
  (`buildUndoAndRedoHistory`, budget = snapshot + 512 bytes).
- `project.open` of the target is refused (Refused). `verifyHistoryUntouched`
  then requires identical tracks, undo/redo depth, evictions and retained bytes,
  and `redo()` restores `kept-two`. Two further journal undos must remove
  `kept-two` then `kept-one` — the displaced session's own steps — and never land
  on `renamed-one`/`renamed-two`.

Deterministic: fixed LCG track names, injected byte budget, synchronous control
registry calls; no sleeps, threads or wall-clock.

## Commands (EXIT codes copied from the logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-191.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED-search build (new test, unmodified product) | `cmake --build build --target SessionCheckpointBudgetTest -j4 > logs/build-1.log 2>&1` | 0 |
| same code, ctest Budget | `cd build/tests && ctest -R SessionCheckpointBudgetTest --output-on-failure > logs/test-1.log 2>&1` | 0 |
| same code, single test direct | `./SessionCheckpointBudgetTest aRefusedOpenWithSavedHistoryLeavesNoLoadedSteps > logs/test-2.log 2>&1` | 0 |
| strengthened fixture (pre-open import check) build | `cmake --build build --target SessionCheckpointBudgetTest -j4 > logs/build-2.log 2>&1` | 0 |
| strengthened, ctest Budget | `cd build/tests && ctest -R SessionCheckpointBudgetTest --output-on-failure > logs/test-3.log 2>&1` | 0 |
| mutation: remove `restoreJournal(checkpoint);` from `rollBack`, build | `cmake --build build --target SessionCheckpointBudgetTest -j4 > logs/build-3.log 2>&1` | 0 |
| mutation run | `cd build/tests && ./SessionCheckpointBudgetTest aRefusedOpenWithSavedHistoryLeavesNoLoadedSteps > logs/test-4.log 2>&1` | 1 |
| mutation rerun (determinism) | same, `logs/test-5.log` | 1 |
| line restored, build Budget + SessionCheckpointTest | `cmake --build build --target SessionCheckpointBudgetTest SessionCheckpointTest -j4 > logs/build-4.log 2>&1` | 0 |
| family GREEN | `cd build/tests && ctest -R SessionCheckpoint --output-on-failure > logs/test-6.log 2>&1` | 0 (2/2) |
| product diff after restore | `git diff --stat` shows only the test file (47 insertions); `git diff -- src/core/SessionCheckpoint.cpp` empty | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 (RESULT: PASS, all 8 rows PASS) |

Mutation failures (`test-4.log`, identical in `test-5.log`): exit 1;
`SessionCheckpointBudgetTest.cpp(160)` track lists differ (actual 25, expected 2)
and `(317)` `trackNames().contains("kept-one")` false after the undos — i.e.
without the held-history restore the refused open does not leave the displaced
session with only its own history. With the line restored the same test passes
(`test-6.log`). This is a mutation proof against the already-present p14-296
line, recorded here as such; there is no product diff to reverse-patch.

## Test matrix

- Normal path: successful open of the history-carrying target (the test's
  pre-check asserts ≥2 imported steps) and the existing successful-open tests in
  `SessionCheckpointTest` (`test-6.log`, 2/2 with the budget suite).
- Failure/exhaustion: over-budget pair → refused, displaced session and its
  undo+redo history intact, loaded steps gone (new test). The existing
  no-saved-history refused open (`aRefusedOpenKeepsTheDisplacedSessionsUndoAndRedoSteps`)
  also passes in the same suite run.
- Reconfiguration: budget injected via `setMaxUndoBytes(snapshot + 512)`;
  `init()` restores the default budget.
- Audio thread: untouched — no product change; the journal and checkpoint run on
  the GUI/control thread only (`include/ProjectJournal.h` class comment).
- Platform: test-only change using existing commands and Qt containers.

## Self-check

- **Decision with evidence:** ALREADY-FIXED, by the code cited above
  (`src/core/SessionCheckpoint.cpp:126-133,144-149,252`, both `rollBack` call
  sites `:178-191`) and the mutation red/green runs. Not FALSE-POSITIVE: the
  pre-p14-296 code did leave the loaded journal in place (see the cited
  new-p14-296 report); on this branch it does not.
- **Test fails without the operative line, passes with it:** there is no product
  change of mine to revert (verdict ALREADY-FIXED, product diff empty); the
  equivalent proof removes the already-present p14-296 restore line
  (`restoreJournal(checkpoint);` in `rollBack`, `src/core/SessionCheckpoint.cpp:148`):
  mutation runs `test-4.log`/`test-5.log` EXIT 1 vs restored-code runs
  `test-3.log`/`test-6.log` EXIT 0, commands and codes in the table above.
- **Deterministic:** no wall-clock timing, sleeps, threads or races. The seam is
  the injected undo byte budget (`setMaxUndoBytes(snapshot->size() + 512)`, the
  `buildUndoAndRedoHistory` helper) and the fixed LCG payload
  (`longTrackName`, 512-char names, 24 tracks); every step drives the synchronous
  control registry and `ProjectJournal::undo()/redo()` on the test thread.
- **Cause-complete / siblings checked:** both `pushLoadedSessionForRedo` refusal
  paths, both callers (`loadProjectWithCheckpoint`, `reloadProjectWithFileStep`),
  the script sibling (`finishScriptCheckpoint` → `dropScriptSteps` reattaches the
  same held history before pushing its one step, `src/core/SessionCheckpoint.cpp:337-338`),
  and the successful-open path (`discardLoadedSteps` in the undo lambda, `:79-87`).
  A refused load (`loadRefusal`) returns before `clearProject`
  (`src/core/Song.cpp:2141-2163`), so it imports no loaded steps and touches no
  journal — nothing to discard there.
- **No collateral damage:** zero product diff (`git diff --stat` shows only the
  test file). No format, limit or behaviour change; `discardLoadedSteps` was
  deliberately not added to `rollBack` for the reason given in Evidence.
- **Realtime/undo/commands:** no product change, no new command, undo semantics
  unchanged. Local TSan does not run on this box; not applicable to a test-only
  change.
- **Gates:** `feature_check.py` EXIT 0, RESULT: PASS (`gates-1.log`). The changed
  test file is an existing fork test file; no new product file, no upstream file.
- **Registration:** no new/inherited product file changed, so no
  `fork-sources.txt`/`upstream-modifications.txt` entry arises; the fork-sources
  gate passes regardless.

## Other findings

- None within scope. (Not verified, not claimed: `Song::restoreUndoSnapshot`
  failure inside a rollback would leave the loaded session in place while
  `restoreJournal` still reattaches the displaced history; no test exercised a
  failing snapshot restore, and it is a different defect from this finding.)
