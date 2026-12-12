ALREADY-FIXED

# Cluster new-p14-157: Undo and redo shortcuts can stay disabled after a control command

Finding: `src/gui/MainWindow.cpp:~1450 (updateUndoRedoButtons)` - Undo/Redo enabled states refreshed only when the Edit menu opens, so an agent/journal edit behind the closed menu left Ctrl+Z disabled until the menu reopened.

## Verdict evidence (verified in current code this session)

The exact reported scenario is already fixed by commit `66b1e1b7571ee1fe46a5e2e3293b4ce642816b32` ("fix(gui): keep Edit > Undo/Redo enabled state in step with the journal (cluster gui-1030-session-undo-and-redo)"), confirmed ancestor of HEAD (`git merge-base --is-ancestor 66b1e1b757 HEAD`, EXIT=0):

- `src/gui/MainWindow.cpp:543` - the old sole refresh remains only as a fallback: `connect(edit_menu, SIGNAL(aboutToShow()), this, SLOT(updateUndoRedoButtons()))`.
- `src/gui/MainWindow.cpp:549-555` - MainWindow also registers a journal stack observer in `finalize()`: `journal->setStackObserver( [this]() { ... updateUndoRedoButtons() ... } )`, called directly on the GUI thread and queued via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` otherwise (lines 553-554), so QActions are only touched on the GUI thread.
- `src/gui/MainWindow.cpp:1663-1668` - `updateUndoRedoButtons()` sets `m_undoAction->setEnabled(Engine::projectJournal()->canUndo())` (line 1667) and the redo equivalent (line 1668), so the observer directly drives shortcut availability.
- `src/gui/MainWindow.cpp:314` - destructor clears the observer (`journal->setStackObserver( {} )`) before `Engine::destroy()`, because the journal can outlive the window.
- `include/ProjectJournal.h:531-545` - RAII `StackChangeNotice` guarantees notification on every return path: `~StackChangeNotice() { m_journal->notifyStackChanged(); }` (line 535); `notifyStackChanged()` fires the observer (lines 542-545); single observer slot `m_stackObserver` (line 553), declared `setStackObserver` at line 409, defined at `src/core/ProjectJournal.cpp:253`.
- Every stack-changing mutator opens with `const StackChangeNotice stackNotice( this );` (verified by grep this session, 18 sites):
  - `src/core/ProjectJournal.cpp`: lines 138 (`undo()`), 183 (`redo()`), 262 and 285 (both `addJournalCheckPoint()` overloads), 316 (`addJournalAction()`), 369 (`mergeCheckpointsFrom()`; `mergeCheckpointsSince` delegates to it), 441 (`clearJournal()`);
  - `src/core/ProjectJournalBounds.cpp`: lines 70 (`setMaxUndoStates()`), 85 (`setMaxUndoBytes()`), 109 (`releaseEvictionHold` trim), 171 (`coalesceTopStepIntoPrevious()`);
  - `src/core/ProjectJournalSnapshots.cpp`: lines 205 (`pushLoadedStep()`, read in full this session), 221 (`detachHistory()`), 239 (`reattachHistory()`);
  - `src/core/ProjectJournalStructural.cpp`: lines 67 (`addJournalStructure()`), 91 (`discardTopSteps()`), 104 (`rollBackTopStep()`), 123 (`discardLoadedSteps()`).
- Non-noticed mutators verified not to move the stacks: `stopAllJournalling()` (`src/core/ProjectJournal.cpp:466-476`, only clears journalling flags) and `declineRedo()` (`src/core/ProjectJournal.cpp:231-234`, only records a reason; consumed by the noticed `redo()`). `trimUndoStack()` (`src/core/ProjectJournalBounds.cpp:212`) declares no notice of its own and relies on its callers, all of which sit inside noticed mutators (`ProjectJournal.cpp` lines 224/277/308/327, `ProjectJournalBounds.cpp` lines 76/88/110, `ProjectJournalSnapshots.cpp` line 213, `ProjectJournalStructural.cpp` line 85) - no caller outside a noticed mutator was found.

## Regression test (existing, exact reported scenario)

`tests/src/gui/MainWindowTest.cpp`:

- Line 304 `undoShortcutWorksForAnEditMadeWhileTheEditMenuIsClosed()`: clears the journal, opens the Edit menu with nothing to undo (asserts Undo disabled, line 316), pushes a step via `journal->addJournalAction(...)` (line 319) behind the closed menu, asserts `undoAction->isEnabled()` (line 320) without reopening, then presses the bound shortcut and asserts the undo ran (line 323). This is verbatim the finding's "when".
- Line 276 `redoShortcutWorksAfterUndoWhileTheEditMenuIsClosed()` and line 365 `aStepUnwoundThroughTheJournalRefreshesRedo()` cover the mirror and the direct `journal->undo()/redo()` (control-command) paths.

No product change was made in this job, so no new RED/GREEN cycle applies: the pre-existing regression test above exercises the fix and passes on this HEAD (see Evidence). Reverting the historic fix is out of scope for an ALREADY-FIXED verdict; the prior cluster's report (`docs/qwen-fixes-2026-10/cluster-gui-1030-session-undo-and-redo.md`) records its own RED/GREEN proof (test-5-red-proof EXIT 8, test-6-green-proof EXIT 0).

## Evidence (exact commands, EXIT codes)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-157.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| ancestry | `git merge-base --is-ancestor 66b1e1b757 HEAD` | 0 |
| fix commit identity | `git show -s --format='%H %s' 66b1e1b757` | 0 |
| build test | `cmake --build build --target MainWindowTest -j4 > .../logs/build-1.log 2>&1` | 0 |
| ctest family | `ctest -R '^MainWindowTest$' --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) | 0 ("100% tests passed out of 1", 4.54 sec) |
| three regression slots direct | `./MainWindowTest undoShortcutWorksForAnEditMadeWhileTheEditMenuIsClosed redoShortcutWorksAfterUndoWhileTheEditMenuIsClosed aStepUnwoundThroughTheJournalRefreshesRedo > .../logs/test-2.log 2>&1` (from `build/tests`) | 0 ("Totals: 5 passed, 0 failed, 0 skipped") |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-157 > .../logs/gates-1.log 2>&1` | 0 ("RESULT: PASS", all 8 gates PASS, 0 changed files at that point) |

## Collateral / constraints

No product files changed: no saved-format, audio-thread, undo-semantics or registration impact. No control command added. No GUI entry point changed, so no screenshot applies (there is no changed widget to drive; the existing offscreen QtTest drives the real MainWindow actions and bound shortcuts, recorded in `test-2.log`).

## Self-check

- **Decision with evidence**: ALREADY-FIXED. Observer registration `src/gui/MainWindow.cpp:549-555`, enablement `src/gui/MainWindow.cpp:1667-1668`, RAII notifier `include/ProjectJournal.h:535`, all 18 mutator sites listed above, fix commit `66b1e1b757` is an ancestor of HEAD (EXIT=0).
- **Regression test deterministic, fails without fix / passes with it**: The existing test at `tests/src/gui/MainWindowTest.cpp:304` asserts the exact reported scenario synchronously (no sleeps/timers/races; `addJournalAction` at line 319, `isEnabled` at line 320). It passes on this HEAD (`test-2.log`, EXIT=0). The RED side is the historic proof recorded in `docs/qwen-fixes-2026-10/cluster-gui-1030-session-undo-and-redo.md` (reverted fix: EXIT 8 with the three `isEnabled()` assertions failing; re-applied: EXIT 0). No new test was added because the coverage already exists and no product code changed.
- **Fix at the cause, siblings consistent**: Not applicable as a new fix; audited instead - fallback `aboutToShow` kept (`MainWindow.cpp:543`), observer cleared in destructor (`MainWindow.cpp:314`), `trimUndoStack()` callers all inside noticed mutators, `stopAllJournalling`/`declineRedo` move no stack.
- **No collateral damage**: Zero product diff (only this report). Old projects/saves untouched.
- **Realtime/undo/commands**: Nothing new on any thread; no command added; undo semantics unchanged.
- **Registration and gates**: `feature_check.py` RESULT: PASS, EXIT=0 (`gates-1.log`). No new product file, so no fork-sources/upstream-modifications entry needed.
- **GUI harness**: No `src/gui` change in this job; the changed-entry-point screenshot requirement does not apply. The real MainWindow was driven by the existing QtTest in `test-2.log` (EXIT=0).

## Other findings

None.
