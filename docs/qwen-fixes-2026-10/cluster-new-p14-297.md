FIXED

# cluster new-p14-297 - Redo may reopen a project without its saved undo history

**Verdict: FIXED.** The finding is real. Undoing a `project.open` took the opened project's loaded undo
history off the journal (`SessionCheckpoint.cpp` called `ProjectJournal::discardLoadedSteps()`), and the
step's redo restored only the session document, which carries no history. A redo therefore reopened the
project with none of the steps it was opened with: its earlier edits were no longer undoable and a save
from there wrote less history than the file held. The redo now puts that history back with the project.

## What the code did (evidence, before the fix)

- `git show HEAD:src/core/SessionCheckpoint.cpp` line 86 (in the open step's undo closure):
  `if (ProjectJournal* journal = Engine::projectJournal()) { journal->discardLoadedSteps(); }` - the
  opened project's steps were dropped for good, not handed to the redo.
- `git show HEAD:src/core/SessionCheckpoint.cpp` lines 89-92 - the step's redo closure was
  `restoreCheckpointSession(Engine::getSong(), *after, ...)`: the captured post-action document only.
- `src/core/SongUndoSnapshot.cpp:78-88` - `Song::captureUndoSnapshot` writes the save document and then
  REMOVES the `<z:undohistory>` section from it, so a checkpoint's redo state never carried the history.
- `src/core/SongUndoSnapshot.cpp:117,143` - `Song::restoreUndoSnapshot` detaches the journal stacks
  around the in-place load and reattaches THOSE, so the restore cannot add steps from the document
  either.
- `src/core/UndoHistory.cpp:129,486,504` - the opened project's history is what a load pushes as
  `loaded` steps (`ProjectJournal::pushLoadedStep`), which is exactly what the undo removed.

Net effect, measured: after `project.open` of a project saved with two history steps, the journal held 3
steps (2 loaded + the open's own); after one undo 0; after the redo **1** - the loaded history was gone
(`logs/test-2.log`, `logs/test-9.log`).

## The fix

`SessionCheckpoint.cpp:70-73,87,96-99,101-110` - `pushRestoreStep` now holds one `HeldHistory` per step:

- the undo takes the opened project's loaded steps off the journal with
  `ProjectJournal::detachLoadedSteps()` and keeps them in the holder (instead of dropping them);
- the redo, once the session restore took, hands them back with `ProjectJournal::reattachLoadedSteps()`,
  which inserts them at the bottom of the undo stack - where a load leaves them, beneath the open's own
  step. Nothing is put back when the project had no saved history, when the step is `script.run`
  (`discardLoadedSteps` false), or when the restore was refused.

`include/ProjectJournal.h:601-614` and `src/core/ProjectJournalStructural.cpp:121-151` - the journal
gained the narrow pair `LoadedSteps detachLoadedSteps()` / `void reattachLoadedSteps(LoadedSteps&&)`;
`discardLoadedSteps()` is now `detachLoadedSteps().steps.size()`, so "which step is a loaded step" has one
definition. `DetachedHistory` (used by `Song::restoreUndoSnapshot`) was deliberately NOT reused: it
replaces the redo stack too, which would have destroyed redo records of edits made above the open. The
stack accounting (`m_retainedBytes`) follows the steps in both directions (loaded steps count 0 bytes, as
`pushLoadedStep` charges them).

Registration: `tests/upstream-modifications.txt` gained an entry for the new declaration in the
upstream-inherited `include/ProjectJournal.h` (definition lives in the fork-NEW
`ProjectJournalStructural.cpp`). The regression is a NEW fork file, registered in `tests/fork-sources.txt`,
`tests/all-sources.txt` and `tests/CMakeLists.txt`.

## Regression test

`tests/src/core/SessionCheckpointRedoTest.cpp` (new; a companion file because `SessionCheckpointTest.cpp`
is at the 500-code-line ratchet - the first gate run, `logs/gates-1.log`, failed on exactly that: `NEW:
new file over 500 lines: tests/src/core/SessionCheckpointTest.cpp (527)`).

- `redoingAnOpenPutsTheOpenedProjectsHistoryBack` - save a project with undo-history persistence on
  (two renames, so two saved steps), open it over a dirty session, undo, redo. Asserts after the redo:
  the depth is the pre-undo depth, `ProjectJournal::stepSnapshots()` byte sequence is IDENTICAL to the
  pre-undo one (same steps, same order, same snapshots - what a save's history plan walks), and
  `oldestStepSerial()` is unchanged; then drops the open's own step and undoes, which renames the track
  back to `h2` - the reinstated steps are the project's real steps, not placeholders.
- `aLoweredStepCapStillBoundsTheHistoryARedoPutsBack` - the exhaustion/reconfiguration path: the count
  cap is lowered to 1 while the steps sit on the redo stack, and the redo still keeps only the newest
  step and undoes back to the displaced session.

Test matrix and what was exercised:

| path | covered by |
| --- | --- |
| normal (open with history, undo, redo) | `redoingAnOpenPutsTheOpenedProjectsHistoryBack` |
| exhaustion / a bound changed between undo and redo | `aLoweredStepCapStillBoundsTheHistoryARedoPutsBack` (`setMaxUndoStates(1)` then redo: depth 1, nothing above the cap) |
| no history in the file (`detachLoadedSteps` empty), `script.run` steps (`discardLoadedSteps` false) | unchanged path; `SessionCheckpointTest` (13 slots) and `SessionCheckpointBudgetTest` pass |
| failure (the redo's session restore refused) | the reinstall is gated on `restored`; it cannot be driven without corrupting the held snapshot bytes, so it is code-reviewed, not run: a refused restore leaves the session as it was and puts nothing back |
| audio thread | no audio-path code touched: undo/redo and the journal run on the control/UI thread; the only allocation added is the per-step holder at step push time (control thread), never per period |
| platforms | `QStack`/`QList` (`prepend`, `insert`, `at`, `clear`), `std::move`, `std::shared_ptr`; no Qt-6-only API (the new calls exist in Qt 5.15's `QStack`/`QVector` too) |

## Commands and exit codes (all from this session's logs)

Initial reproduction, test in the old file (product code untouched) - `logs/test-2.log`:

```
cd build/tests && ctest -R "^SessionCheckpointTest$" --output-on-failure   EXIT=8
  FAIL!  : ...redoingAnOpenPutsTheOpenedProjectsHistoryBack() Actual (journalDepth()): 1
           Expected (savedSteps + 1): 3
```

Step 4b, final proof on `SessionCheckpointRedoTest` (`logs/fix.patch` holds the product diff):

```
git diff -- include/ProjectJournal.h src/core/ProjectJournalStructural.cpp src/core/SessionCheckpoint.cpp \
  > .../logs/fix.patch                                     DIFF_EXIT=0
git apply -R .../logs/fix.patch                            REVERSE_APPLY_EXIT=0
cmake --build build --target zene SessionCheckpointRedoTest -j4     -> logs/build-12.log EXIT=0
cd build/tests && ctest -R "^SessionCheckpointRedoTest$" --output-on-failure
                                                           -> logs/test-9.log  EXIT=8
  FAIL!  : SessionCheckpointRedoTest::redoingAnOpenPutsTheOpenedProjectsHistoryBack()
   Actual (journalDepth()): 1   Expected (savedSteps + 1): 3   Loc: [...RedoTest.cpp(227)]
git apply .../logs/fix.patch                               REAPPLY_EXIT=0
cmake --build build --target zene SessionCheckpointRedoTest -j4     -> logs/build-13.log EXIT=0
cd build/tests && ctest -R "^SessionCheckpoint" --output-on-failure
                                                           -> logs/test-10.log EXIT=0   (3/3)
```

Neighbourhood and family (`logs/test-11.log`, exit 0, 13/13): `UndoBoundsTest`,
`UndoHistoryPersistenceTest`, `UndoHistoryOptionsTest`, `UndoHonestyTest`, `UndoHonestyStateTest`,
`ReversibilityUndoTest`, `ProjectOpenIntegrityTest`, `ControlRegistryTest`, `ControlRegistryNestingTest`,
`RevisionRestoreCreatedFileUndoTest`, `SessionCheckpointTest`, `SessionCheckpointBudgetTest`,
`SessionCheckpointRedoTest`.

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` ->
`logs/gates-3.log`, all eight rows PASS, `RESULT: PASS`, script exit `EXIT=0`. (The earlier
`logs/gates-1.log` exit 1 was the file-length ratchet on the oversized test file, before the split.)

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
new-p14-297` -> `logs/submit_check-1.log` and, re-run after this report was committed,
`logs/submit_check-2.log`: `RESULT: PASS - submit`, `EXIT=0` both times (no FAIL; the five ASK items are
answered below).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` (REVERSE_APPLY_EXIT=0), rebuild `logs/build-12.log` EXIT=0,
  `ctest -R ^SessionCheckpointRedoTest$` `logs/test-9.log` **EXIT=8** at
  `SessionCheckpointRedoTest.cpp:227` (`journalDepth()` 1 vs 3). Restored: `git apply logs/fix.patch`
  (REAPPLY_EXIT=0), rebuild `logs/build-13.log` EXIT=0, `ctest -R ^SessionCheckpoint` `logs/test-10.log`
  **EXIT=0** (3/3). No assertion was weakened: the file is new, and the run above shows it failing
  without the fix.
- **Deterministic, no timing.** The test injects nothing time-based: it drives the registered commands
  (`project.save`, `project.open`, `control.undo`, `control.redo`, `control.undo_depth`, `track.rename`)
  and reads state that the commands and the journal return (depth, `stepSnapshots()` byte sizes,
  `oldestStepSerial()`, track names, file name). No sleeps, no `QTest::qWait`, no threads.
- **Fix at the cause and complete - every caller and sibling checked.** `pushRestoreStep` has exactly
  two callers, both through `pushLoadedSessionForRedo`: `loadProjectWithCheckpoint` (`project.open`, and
  the interface's open path in `src/gui/MainWindow.cpp` uses the same function) and
  `reloadProjectWithFileStep` (`revisions.restore`); both pass `discardLoadedSteps = true`, so both now
  get the history back on redo. `finishScriptCheckpoint` passes `false` (a script does not load), so it
  holds an empty `HeldHistory` and the redo touches nothing - `SessionCheckpointTest`'s script slots pass.
  `discardLoadedSteps()`'s only caller was this undo closure and it now delegates to
  `detachLoadedSteps()`; its observable behaviour (remove every loaded step, return the count) is
  unchanged. The wider type was the trap here: `reattachHistory(DetachedHistory&&)` also replaces the
  redo stack, which would have destroyed redo records above the open, so the new reattach is narrow.
- **No collateral damage.** Projects without saved history: `detachLoadedSteps()` yields nothing and the
  redo's `restored && !held->steps.steps.isEmpty()` guard skips the reinstall, so the step behaves
  exactly as before (the pre-existing `SessionCheckpointTest` slots pass unchanged). No file format, no
  command, no schema change; `git diff` touches no `ControlCommands*` file, so the commands snapshot is
  untouched. The byte accounting stays exact: loaded steps count 0 bytes, as `pushLoadedStep` charges
  them, and detach/reattach add and subtract the same value.
- **ALREADY-FIXED / FALSE-POSITIVE clause.** Not applicable: the verdict is FIXED. The intended contract
  the old code broke is stated in `include/ProjectJournal.h:601-606` (the comment on the new type) and in
  `SessionCheckpoint`'s own contract that the redo restores the captured post-action session: a session
  includes the history it was loaded with. `docs/KNOWN-LIMITATIONS.md:3366-3369` records the *other*
  missing half (the displaced session's earlier steps are not carried back, and the open's own step
  carries no snapshot) - it says nothing that would make losing the opened project's history intended.
  `docs/KNOWN-LIMITATIONS.md` and `docs/050-features/Q050-044.md` are left unchanged on purpose: the fix
  changes no limit and no format.

## Other findings

- `docs/KNOWN-LIMITATIONS.md:3366-3369` says the opened-with-history case leaves "a step with no stored
  snapshot on top of its loaded history, so a save from there writes no history". That is still true
  (`project.open` is a snapshot-class row, so `ControlRegistry::bracketsEdit` gives it no pre-edit
  capture) and is out of scope here; the regression asserts the shape (`history.first() == -1`) rather
  than changing it.
- Undoing a `project.open` still does not bring back the *displaced* session's earlier undo steps
  (`SessionCheckpoint::journalBefore` is only used on the refusal paths). Documented as a known
  limitation, out of scope for this finding.
- This lane's build tree cannot be reconfigured (`cmake .` answers `bunny-guard: configuring is the
  parent's job`); the new test target was picked up by the automatic re-configure a normal
  `cmake --build` performs. Worth knowing for any lane that adds a test file.
