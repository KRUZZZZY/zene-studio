FIXED

# Cluster 1175-port — undoing a save did not restore the session's saved state

## Verdict: REAL, and the accepted fix is not on this line — this port carries it

`bugs/qwen-1175` (accepted) holds the fix in three commits (`c2e8a46be3`, `f4fca957ce`,
`051a977227`). This worktree's branch is cut from `050/m0-train-58` (`697aa92bb9`), and none
of those commits is an ancestor of it: `include/ControlSessionLedger.h`,
`src/core/ControlSessionLedger.cpp`, `include/ControlRestoreSteps.h` and
`src/core/ControlRestoreSteps.cpp` are absent, and `project.restore_revision`'s handler has
no session code at all. So the defect the finding names is REAL here, and this port
re-applies the fix by hand (the branch cannot merge).

## The defect (file:line at the base commit `697aa92bb9`)

| what | where |
|---|---|
| `project.save` records its inverse as `project.restore_revision {path, revision: 0}` — the FILE only | `src/core/ControlCommandsProjectFiles.cpp:125` |
| the same handler moves the SESSION after the write: `song->noteProjectSaved(target)` sets the file name and clears the modified flag | `src/core/ControlCommandsProjectFiles.cpp:297` |
| `project.restore_revision`, the inverse, never touches the session — and says so in its description ("The session in memory is NOT reloaded") | `src/core/ControlCommandsProjectFiles.cpp:328` (handler), `:336` (description), `:376`/`:393` (the only state it reads and the step it records) |

So `control.undo` of a save put the old bytes back and left the session pointing at the save
target and marked CLEAN: the next `control.quit` closed without a prompt, and a save-as left
the session on the wrong file name. `grep sessionRestore` over the base file: no match.

## The fix (this port)

The session moves with the restore, so a hand-applied inverse and `control.undo` agree:

| piece | file:line |
|---|---|
| which session state a revision-0 restore puts back, guarded by the live sha, the revision-0 sha and the session's file name | `include/ControlSessionLedger.h:41` (`SessionState`), `:56` (`SessionSwitch`), `:85` (`SessionRestore`); `src/core/ControlSessionLedger.cpp:82` (`sessionSwitchFor`) |
| `project.save` notes what it moved, or forgets the entry when it recorded no inverse | `src/core/ControlCommandsProjectFiles.cpp:283` → `src/core/ControlSessionLedger.cpp:131` (`noteSaveForRestore`) |
| `project.restore_revision` plans the move BEFORE it touches files, enters it after the restore succeeded | `src/core/ControlCommandsProjectFiles.cpp:366`, `:378` → `src/core/ControlSessionLedger.cpp:138` (`planSessionRestore`), `:153` (`enterRestoredSession`) |
| the restore's recorded undo/redo carry the session both ways (one journal step, unchanged) | `src/core/ControlCommandsProjectFiles.cpp:382` → `src/core/ControlRestoreSteps.cpp:85` (`recordRestoreSteps`), `:97`/`:119` (`leaveRestoredSession` / `enterRestoredSession` after a successful file move), `src/core/ControlSessionLedger.cpp:160` |
| the modified flag is only ever SET by a session restore, never cleared | `src/core/ControlSessionLedger.cpp:110` (`applySessionState`) |
| `project.restore_revision`'s `__transaction` moved out of the handler unchanged apart from the mechanism sentence | `src/core/ControlRestoreSteps.cpp:132` |

Registration: `src/core/CMakeLists.txt` (the two sources), `tests/fork-sources.txt` (all
four files, fork-NEW) and `tests/all-sources.txt` (same four, inserted in the manifest's own
C-collation); `src/core/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`
are also declared in `tests/upstream-modifications.txt` with their reasons.

## Test matrix (step 3)

| path | test |
|---|---|
| normal: save over an existing file, undo restores bytes + session flag + file name | `undoOfASaveOverAnExistingFileRestoresTheSessionState` |
| normal: save-as to another existing file, undo points the session back | `undoOfASaveAsOverAnExistingFileRestoresTheSessionFileName` |
| failure: the undo's file restore is refused (revision 0 deleted) — the session must NOT move | `aFailedSaveUndoLeavesTheSessionAlone` |
| failure: a restore over bytes somebody wrote since the save is no undo of it — the session must not move | `aRestoreOverAFileWrittenSinceTheSaveLeavesTheSessionAlone` |
| reconfiguration: hand-applied advertised inverse, then the undo of that restore (file name and container format both ways) | `theAdvertisedInverseRestoresTheSessionAndItsOwnUndoRestoresItBack` |
| reconfiguration: `control.undo` twice — the second undo is the restore's own undo | `aSecondUndoRestoresTheSessionTheSaveLeft` |
| a GUI edit after the save must stay marked modified through the undo | `undoOfASaveKeepsALaterGuiEditMarkedModified` |

Not driven by a new test, and said so rather than claimed: the exhaustion path (a first
save, or the keep-3 cap refusal) records no inverse and calls
`forgetSessionSwitch` (`src/core/ControlSessionLedger.cpp:131-135`); the existing
`RevisionTimelineTest` still covers that reply, and no test asserts the ledger entry is gone.
The file-name guard (`sessionSwitchFor`'s `found->from.file == now.file`) is only exercised
through the save-as test, which passes that guard.

Audio thread: none of the changed code runs there. `project.save` /
`project.restore_revision` are control commands (control thread); the ledger's mutex
(`src/core/ControlSessionLedger.cpp:37-47`) is taken only from them and from
`Engine::getSong()`'s thread, never from a period. No Qt signal, no allocation in any
process/render path.

Platform: `std::optional`, `QHash`, `QMutexLocker`, `QFileInfo::absoluteFilePath`,
`QCryptographicHash` — Qt 5.15-safe; no POSIX-only call, no `windows.h`, no
`std::filesystem`. Built here with Qt 6 / GCC; hosted Qt 5 and MSVC were not run.

## Commands and their exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/1175-port.r4/logs`.

### Baseline gates before any change (they were green, so nothing below is a pre-existing red)

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   # gates-0-baseline.log, EXIT=0
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  PASS no-tautology, doc-figures, complexity, file-length        RESULT: PASS
```

### RED — the regression first, product code untouched (test-1-red.log)

```
cmake --build build --target ProjectRestoreMissingTargetTest -j 4 > $L/build-1-red.log 2>&1     # EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^ProjectRestoreMissingTargetTest$' \
    --output-on-failure > $L/test-1-red.log 2>&1                                               # EXIT=8
```

```
FAIL!  : undoOfASaveOverAnExistingFileRestoresTheSessionState() 'song->isModified()' returned FALSE. (undo put the old file revision back but left the session marked clean)
FAIL!  : undoOfASaveAsOverAnExistingFileRestoresTheSessionFileName() Compared values are not the same
            Actual (song->projectFileName()): ".../session-target.mmp"   Expected (original): ".../session-original.mmp"
FAIL!  : theAdvertisedInverseRestoresTheSessionAndItsOwnUndoRestoresItBack() Compared values are not the same
FAIL!  : aSecondUndoRestoresTheSessionTheSaveLeft() Compared values are not the same
Totals: 9 passed, 4 failed, 0 skipped, 0 blacklisted, 621ms
0% tests passed, 1 tests failed out of 1
EXIT=8
```

### GREEN — the fix applied (test-2/3, build-2-green.log EXIT=0)

```
cmake --build build --target zene ProjectRestoreMissingTargetTest -j 4 > $L/build-2-green.log 2>&1   # EXIT=0
  [  6%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlSessionLedger.cpp.o
  [  6%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlRestoreSteps.cpp.o
  [  6%] Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsProjectFiles.cpp.o
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^ProjectRestoreMissingTargetTest$' \
    --output-on-failure > $L/test-2-green.log 2>&1                                                   # EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ./ProjectRestoreMissingTargetTest > $L/test-3-green-direct.log 2>&1  # EXIT=0
  Totals: 13 passed, 0 failed, 0 skipped, 0 blacklisted, 1000ms
```

### 4b — the test proves the bug (fix.patch = product files only, 701 lines)

```
git add -N include/ControlSessionLedger.h include/ControlRestoreSteps.h \
           src/core/ControlSessionLedger.cpp src/core/ControlRestoreSteps.cpp                          # EXIT=0
git diff -- include/ControlSessionLedger.h include/ControlRestoreSteps.h src/core/ControlSessionLedger.cpp \
    src/core/ControlRestoreSteps.cpp src/core/ControlCommandsProjectFiles.cpp src/core/CMakeLists.txt \
    > $L/fix.patch                                                                                     # EXIT=0
git apply -R $L/fix.patch                                                                               # EXIT=0
cmake --build build --target ProjectRestoreMissingTargetTest -j 4 > $L/build-5-red-4b.log 2>&1           # BUILD_EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^ProjectRestoreMissingTargetTest$' \
    --output-on-failure > $L/test-5-red-4b.log 2>&1                                                      # CTEST_EXIT=8
  FAIL!: undoOfASaveOverAnExistingFileRestoresTheSessionState, undoOfASaveAsOverAnExistingFileRestoresTheSessionFileName,
         theAdvertisedInverseRestoresTheSessionAndItsOwnUndoRestoresItBack, aSecondUndoRestoresTheSessionTheSaveLeft
  Totals: 9 passed, 4 failed, 0 skipped, 0 blacklisted, 1297ms
git apply $L/fix.patch                                                                                  # APPLY_EXIT=0
cmake --build build --target zene ProjectRestoreMissingTargetTest -j 4                                  # BUILD_EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^ProjectRestoreMissingTargetTest$' \
    --output-on-failure >> $L/test-6-green-4b.log 2>&1                                                   # CTEST_EXIT=0
  100% tests passed out of 1
```

The four new files are byte-identical to the accepted branch's
(`git show bugs/qwen-1175:<path> | cmp - <path>` → identical for all four).

### The family (build-6-final.log EXIT=0, test-7-family-final.log EXIT=0)

```
cmake --build build --target zene ProjectRestoreMissingTargetTest ProjectRevisionRestoreStagingTest \
    RevisionRestoreCreatedFileUndoTest RevisionTimelineTest ReversibilityUndoTest PartialLoadTest \
    UndoHonestyStateTest -j 4 > $L/build-6-final.log 2>&1                                               # EXIT=0
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^(ProjectRestoreMissingTargetTest|ProjectRevisionRestoreStagingTest|RevisionRestoreCreatedFileUndoTest|RevisionTimelineTest|ReversibilityUndoTest|PartialLoadTest|UndoHonestyStateTest|ControlCommandsSnapshot)$' \
    --output-on-failure > $L/test-7-family-final.log 2>&1                                               # EXIT=0
1/8 PartialLoadTest Passed  2/8 ReversibilityUndoTest Passed  3/8 RevisionTimelineTest Passed
4/8 ProjectRevisionRestoreStagingTest Passed  5/8 ProjectRestoreMissingTargetTest Passed
6/8 RevisionRestoreCreatedFileUndoTest Passed  7/8 UndoHonestyStateTest Passed
8/8 ControlCommandsSnapshot Passed        100% tests passed out of 8 (10.59 s)
```

`ControlCommandsSnapshot` passing is the canary: no command, argument/result schema or
description changed, so no snapshot was regenerated and no control command was added.

### Gates after the fix (gates-1-final.log, EXIT=0)

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1-final.log 2>&1
feature-check kads-1175-port (base 697aa92bb, 10 changed files)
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

## Self-check

* **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** `git apply -R $L/fix.patch` EXIT=0 → `ctest -R '^ProjectRestoreMissingTargetTest$'`
  CTEST_EXIT=8, `Totals: 9 passed, 4 failed` (test-5-red-4b.log). `git apply` EXIT=0 →
  CTEST_EXIT=0, `13 passed, 0 failed` (test-6-green-4b.log). The same pair was seen before
  the fix existed at all: test-1-red.log EXIT=8, test-3-green-direct.log EXIT=0.
* **Deterministic: no wall-clock timing, sleeps or races.** No sleep, no timer, no thread
  and no clock in the seven slots: the registry is invoked synchronously (`ControlRegistry::
  invoke`), files live in a `QTemporaryDir`, the session is driven through `Song::
  noteProjectSaved` / `setModified` / `setContainerV2Project`, and revision identity is the
  sha256 of the file's bytes (`src/core/ControlSessionLedger.cpp:60`), not a timestamp.
* **The fix is at the cause and complete; every caller and sibling checked.** The session
  state belongs to the one command that is a save's inverse, so `project.restore_revision`
  carries it for whoever dispatches it — `undoByCommand()`
  (`src/core/ControlCommandsControl.cpp:383`) still only dispatches the inverse command and
  needs no session code (the round-1 `restoreSessionOf` never existed on this line). Checked:
  `noteSaveForRestore` has one caller (`src/core/ControlCommandsProjectFiles.cpp:283`);
  `planRestoredSession`/`enterRestoredSession`/`leaveRestoredSession` are reached only from
  `project.restore_revision` and its own recorded undo/redo (`src/core/ControlRestoreSteps.cpp`);
  `revisions.restore` is a different command with its own `undoRestoreStep`
  (`src/core/ControlCommandsRevisions.cpp:191`), is not a save's inverse, and is unchanged;
  the GUI's Save / Save As goes through `Song::saveProject`, which calls
  `noteProjectSaved` directly (`src/core/Song.cpp:2771`) and records no control transaction,
  so it never touches the ledger. The undo stays ONE journal step: the restore's undo/redo
  are the same two closures as before, with the session added.
* **No collateral damage.** No file format, loader, command id, argument/result schema or
  description changed (`ControlCommandsSnapshot` Passed). No limit or check was added; the
  only new guard makes a restore leave the session alone when the bytes, the revision-0 sha
  or the session's file name no longer match the save — and it can only ADD a conservative
  "modified" flag, never clear one (`applySessionState`, `src/core/ControlSessionLedger.cpp:110`).
  Old projects are untouched: the ledger is in-memory only and empty until a `project.save`
  records one; a plain `project.restore_revision` with no recorded save behaves exactly as
  before (RevisionTimelineTest, ProjectRevisionRestoreStagingTest,
  RevisionRestoreCreatedFileUndoTest, ReversibilityUndoTest, PartialLoadTest all Passed).
* **Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.** The
  REAL evidence is in the table at the top: base `697aa92bb9`'s
  `src/core/ControlCommandsProjectFiles.cpp:125`, `:297`, `:328`, `:336`, `:376`, `:393`.
* **Sibling commands in the command files changed.** Only `project.save` and
  `project.restore_revision` behaviour changed, and they are each other's inverse;
  `project.get_state`, `project.open`, `project.new`, `revisions.restore`,
  `revisions.save` are untouched. `objectProperty`, `stringProperty` and the other schema
  helpers are untouched.
* **Known limits (carried from the accepted fix, not new).** The ledger is not cleared by
  `project.open`, so re-opening the very same file and then restoring revision 0 over those
  exact bytes would still apply the recorded session move. `ProjectJournal::undo()` marks
  the song modified after any step it unwinds, so after the SECOND undo (a journal step) the
  session is conservatively modified; the test does not assert the flag there.
  `revisions.restore`'s own undo still restores the file only — it is a different command,
  out of this finding.

## Other findings

* `ProjectJournal::undo()/redo()` mark the song modified after any step they unwind, so a
  journal undo can never return a session to clean. Conservative, pre-existing, not changed.
* `tests/all-sources.txt` was in sync with its recipe before this port (the
  `all-sources-reproduce` gate was green at `697aa92bb9`, gates-0-baseline.log), so only the
  four new paths were inserted in C-collation order rather than regenerating the file.

## Completion check (submit_check.py, submit-1.log, EXIT=0)

```
python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 1175-port > $L/submit-1.log 2>&1
PRE-SUBMIT CHECK for 1175-port
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-1175-port.md
  PASS  tests added or changed - tests/src/core/ProjectRestoreMissingTargetTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
EXIT=0
```

The five ASK items are the five bullets of the Self-check above.
