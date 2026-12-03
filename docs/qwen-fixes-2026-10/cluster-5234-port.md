FIXED

# Cluster 5234-port: a symlink to the same project made recovery look unrelated

5234-port: FIXED

Port provenance: the accepted fix for cluster 5234 lives on `bugs/qwen-5234`
(`89c009a2dd` "Recovery: treat a symlink to the same project as the same project",
`0a0482d7a3` "Recovery symlink tests: Unix-only slots instead of QSKIP",
`77b10c1f0a` "Project identity: one symlink-aware rule for recovery and the revision
timeline"). This branch had none of it: here the identity was still the two paths as
TEXT, under the file system's case rule that new-p16-175 added. The fix was re-applied
BY HAND (no merge, no cherry-pick, no rebase) and integrated with this line's `PathCase`
rule, so the startup prompt and the revision timeline keep sharing one identity rule.

## Verdict: REAL on this branch, before the fix

- `src/core/ProjectRecovery.cpp:48-55` (before): `comparablePath()` returned
  `QFileInfo(path).absoluteFilePath()` - absolute, cleaned, symlinks NOT resolved. Its
  own comment claimed "a recovery must never be refused because of a link"; the code
  did the opposite.
- `src/core/ProjectRecovery.cpp:116-124` (before): `namesAnotherProject()` returned
  `!wanted.isEmpty() && !sameUnderRule(wanted, comparablePath(recovery.sourceProject), rule)`.
  Two spellings of one file that reach it through a symlink are not equal as text, so
  the project's OWN autosave was classified `OtherProject`.
- `include/ProjectRecovery.h:158-164` (before): `sameProjectPath()`'s doc asserted
  "(symlinks NOT resolved, so a recovery is never refused because of a link)" - the
  intended contract, contradicted by the comparison it documents.
- Consequence in the real path: `decideRecovery()` (`src/core/ProjectRecovery.cpp:335`
  before) answers `OtherProject`, its only product caller
  `src/core/main.cpp:1704-1705` then skips the recovery prompt, and
  `MainWindow::autoSave()` (`src/gui/MainWindow.cpp:1886-1895`) keeps writing
  `recover.mmp` + sidecar, so the crashed session's unsaved work is overwritten
  without ever having been offered.
- The sibling with the same rule: `src/core/RevisionTimeline.cpp:228-231` (before)
  decided "this project's revision" through `sameProjectPath()` only, so an autosave of
  the SAME file reached through a symlink was dropped from `revisions.list`.
- Reproduced this session on the unfixed code: `test-1-red.log`, ctest EXIT=8:
  `FAIL! : ProjectRecoveryTest::aRecoveryRecordedThroughOnePathIsOfferedWhenTheProjectIsOpenedThroughASymlink() 'opened.offered()' returned FALSE. (OtherProject: recovery belongs to 'song.mmp', not to '.../links/song.mmp')`
  and `FAIL! : RevisionTimelineTest::anAutosaveOfTheSameProjectReachedThroughASymlinkIsListed() '!autosave.isEmpty()' returned FALSE.`
- Not ALREADY-FIXED: the base commit's code (`git show 3f0657056d:src/core/ProjectRecovery.cpp`,
  lines 48-55 and 116-124, quoted above) has no `canonicalFilePath` and no
  `pathsResolveToTheSameFile`; a `grep` for that symbol, run over the worktree before
  this session's edit, returned 0 matches. The accepted branch's commits are not
  ancestors of this branch (`git branch --contains 77b10c1f0a` -> `+ bugs/qwen-5234` only).

## The fix

One rule for "the same project", in two halves, used by both places that ask.

- `include/ProjectRecovery.h:133-145`: `bool pathsResolveToTheSameFile(a, b)` - the FILE
  half. Together with the existing TEXT half (`sameProjectPath`, `:183`) it is the whole
  identity; the doc of `sameProjectPath` (`:175-182`) and of `decideRecovery` (`:185-206`)
  now say so, and the false "symlinks NOT resolved, so a recovery is never refused
  because of a link" claim is gone.
- `src/core/ProjectRecovery.cpp:312-321`: the definition. `QFileInfo(a).canonicalFilePath()`
  and the same of `b`, both non-empty, compared under `platformPathCase()` - the SAME case
  rule the text comparison uses, so a resolved pair is not a second, silently different
  rule. A missing file has no canonical path, so it is the same file as nothing and the
  old text answer stands (no collateral for a project that is gone).
- `src/core/ProjectRecovery.cpp:117-128`: `namesAnotherProject()` keeps its text
  fast path and only asks the file system when the text differs.
- `src/core/RevisionTimeline.cpp:228-233`: `applyAutosaveIdentity()` = text rule OR
  resolved-file rule, so the sibling cannot drift from the prompt again.

Callers and siblings checked:

- `decideRecovery` has one product caller, `src/core/main.cpp:1705` (startup, GUI thread,
  before the event loop). Its arguments, verdicts, labels and details are unchanged.
- `applyAutosaveIdentity` has one caller, `findRevision` (`src/core/RevisionTimeline.cpp:298`),
  reached by `listProjectRevisions` (`:315`), `revisionTimelineState` (`:371`),
  `readRevisionBytes` (`:416`) and therefore by `revisions.list`, `revisions.compare`,
  `revisions.restore` (`src/core/ControlCommandsRevisions.cpp:295`) and
  `project.restore_revision`. All of them get the same identity rule.
- `namesAnotherProject` has one caller, `decideRecovery` (`src/core/ProjectRecovery.cpp:350`).
- Read side untouched: `readRecoveryInfo()`, the sidecar format (`version=1`), the
  `MaxRecoveryIdentityBytes` bound, the freshness half (`recoveryIsOlderThanTheProject`,
  `stampsCannotOrderTheWrites`) and every verdict detail string are as before.
- `ControlCommandsDocuments.cpp:277-280` (`sameFile`, the recent-projects list) is a
  different rule and not this finding; see Other findings.
- No command id, no snapshot, no undo step, no audio-thread code is touched:
  `decideRecovery` runs once at startup and `applyAutosaveIdentity` on the UI/control
  thread; nothing was added to a process/render/play function, so nothing new allocates,
  frees, locks, waits or logs on the audio thread. Qt's `canonicalFilePath()` does a
  file-system lookup, which is why it is called only on those threads.

## Test matrix (recorded before editing)

| Path | Where covered | Result |
| --- | --- | --- |
| Normal: same project, same spelling | `freshRecoveryOfTheProjectBeingOpenedIsOffered`, `readingRealFilesFindsTheSidecarAndTheProject` (existing) | pass, unchanged |
| Normal: same file through a symlink, both directions | `aRecoveryRecordedThroughOnePathIsOfferedWhenTheProjectIsOpenedThroughASymlink` (new) | RED 8 -> GREEN 0 |
| Normal: the same file through the real sidecar + symlink | `readingRealFilesOffersARecoveryOfTheSameProjectReachedThroughASymlink` (new) | RED 8 -> GREEN 0 |
| Normal: the timeline's copy of the rule | `anAutosaveOfTheSameProjectReachedThroughASymlinkIsListed` (new, RevisionTimelineTest) | RED 8 -> GREEN 0 |
| Failure: a symlink to a DIFFERENT project | `aSymlinkToADifferentProjectIsStillAnotherProject` (new control) | pass before and after |
| Failure: another project, any case | `aRecoveryOfAnotherProjectIsNotOfferedAsRecoveryOfThisOne`, `anotherProjectStaysAnotherProjectWhateverTheCase` (existing) | pass |
| Failure: stale / empty / missing recovery, no sidecar, oversized sidecar | existing slots of both files | pass, unchanged |
| Failure: project file gone (no canonical path) | `aRecoveryWhoseProjectFileIsGoneIsStillOffered` (existing) | pass |
| Exhaustion / limits | not applicable: no size, count or rate bound is added; `MaxRecoveryIdentityBytes` is untouched | - |
| Reconfiguration | `ZENE_PATH_CASE` override: `ScopedPathCaseRule` slots still pass, and the resolved pair uses the same rule (`platformPathCase()`) | pass |
| Audio thread | no code on the audio path is touched (startup decision + UI/control thread) | reasoned, nothing to measure |
| Platforms | symlink slots are `#ifdef Q_OS_UNIX`: `QFile::link` makes a `.lnk` shortcut on Windows, and Qt opens a `.lnk` as the `.lnk` itself, so the scenario cannot be built there (Qt docs: QFile::link, QFileInfo::isShortcut). `QFileInfo::canonicalFilePath` exists in Qt 5.15 and Qt 6; nothing Windows-specific was added | Unix slots built and run here; Windows branch not built on this host |

## Commands and EXIT codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/5234-port.r4/logs` - written below as
`logs/` for brevity; every command was run with that absolute path in place of it.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5234-port`,
base `3f0657056de962e76055dc1353eeaae9e44bdb69`. Every build is from the worktree;
every ctest is run from `build/tests`.

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (tests only, tests already added) | `cmake --build build --target ProjectRecoveryTest RevisionTimelineTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^(ProjectRecoveryTest\|RevisionTimelineTest)$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 (`FAIL!` x3: the two ProjectRecovery symlink slots and the RevisionTimeline symlink slot; negative controls PASS) |
| GREEN build | `cmake --build build --target zene ProjectRecoveryTest RevisionTimelineTest -j4 > logs/build-2.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^(ProjectRecoveryTest\|RevisionTimelineTest)$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 (`100% tests passed out of 2`) |
| GREEN, the new slots by name | `cd build/tests && ./ProjectRecoveryTest aRecoveryRecordedThroughOnePathIsOfferedWhenTheProjectIsOpenedThroughASymlink readingRealFilesOffersARecoveryOfTheSameProjectReachedThroughASymlink aSymlinkToADifferentProjectIsStillAnotherProject > logs/test-3-green-slots.log 2>&1` | 0 (`Totals: 5 passed, 0 failed`) |
| GREEN, timeline slot by name | `cd build/tests && ./RevisionTimelineTest anAutosaveOfTheSameProjectReachedThroughASymlinkIsListed > logs/test-4-green-slot.log 2>&1` | 0 (`Totals: 3 passed, 0 failed`) |
| 4b make patch | `git diff -- include/ProjectRecovery.h src/core/ProjectRecovery.cpp src/core/RevisionTimeline.cpp > logs/fix.patch` | 0 |
| 4b revert product code | `git apply -R logs/fix.patch` | 0 |
| 4b build without the fix | `cmake --build build --target zene ProjectRecoveryTest RevisionTimelineTest -j4 > logs/build-3-red.log 2>&1` | 0 |
| 4b run without the fix | `cd build/tests && ctest -R '^(ProjectRecoveryTest\|RevisionTimelineTest)$' --output-on-failure > logs/test-5-red-4b.log 2>&1` | 8 (the same three `FAIL!` lines) |
| 4b restore the fix | `git apply logs/fix.patch` | 0 |
| 4b build with the fix | `cmake --build build --target zene ProjectRecoveryTest RevisionTimelineTest -j4 > logs/build-4-green.log 2>&1` | 0 |
| 4b run with the fix | `cd build/tests && ctest -R '^(ProjectRecoveryTest\|RevisionTimelineTest)$' --output-on-failure > logs/test-6-green-4b.log 2>&1` | 0 (`100% tests passed out of 2`) |
| Neighbouring revision/recovery tests, built | `cmake --build build --target RevisionRestoreCreatedFileUndoTest ProjectRevisionRestoreStagingTest RevisionsDocsTest DataFileContainerRecoveryTest -j4 > logs/build-5-siblings.log 2>&1` | 0 |
| Neighbouring revision/recovery tests, first run | `cd build/tests && ctest -R 'Revision\|Recovery' --output-on-failure > logs/test-7-family.log 2>&1` | 8 - 3 of 9 PASSED, 6 `Not Run`: those binaries were not built in this tree yet (`DataFileContainerRecoveryTest`, `ProjectRevisionRestoreStagingTest`, `RevisionRestoreCreatedFileUndoTest`, `RevisionsDocsTest`, `RecordingRecoveryMenuTest`, `AudioAlsaResumeRecoveryTest`) - a build-tree gap, not a test failure |
| Neighbouring tests, rerun after building four of them | `cd build/tests && ctest -R 'Revision\|Recovery' --output-on-failure > logs/test-8-family-rerun.log 2>&1` | 8 - `DataFileContainerRecoveryTest`, `ProjectRecoveryTest`, `RevisionTimelineTest`, `ProjectRevisionRestoreStagingTest`, `RevisionRestoreCreatedFileUndoTest`, `RevisionsDocsTest`, `ControlRecordingRecovery` PASSED; only the two unbuilt binaries are `Not Run` |
| Gates | `cd <worktree> && FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/5234-port.r4/logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > /home/kruzzzzy/.config/kads/zene/state/runs/5234-port.r4/logs/gates-1.log 2>&1` | 0 |

Gate table (`logs/gates-1.log`):

```
feature-check kads-5234-port (base 3f0657056, 6 changed files; ...)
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

Registration: `include/ProjectRecovery.h`, `src/core/ProjectRecovery.cpp`,
`src/core/RevisionTimeline.cpp`, `tests/src/core/RevisionTimelineTest.cpp` and
`tests/src/core/RevisionTimelineTestParts3.h` are already in `tests/fork-sources.txt`;
`tests/src/core/ProjectRecoveryTest.cpp` is already in `tests/upstream-modifications.txt`
(it is an inherited test file). No new file was added, and the fork-sources gate passes
(EXIT 0) with these six files changed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Yes. Reverted: `fix.patch` (product hunks only) reverse-applied (`git apply -R`, EXIT 0),
   rebuilt (`build-3-red.log`, EXIT 0), `test-5-red-4b.log` EXIT=8 with the same three
   `FAIL!` lines. Restored (`git apply`, EXIT 0), rebuilt (`build-4-green.log`, EXIT 0),
   `test-6-green-4b.log` EXIT=0. Also seen at the start of the session before any fix:
   `test-1-red.log` EXIT=8.
2. **The test is deterministic.**
   Yes, no clock, sleep, thread or race. The decision takes injected `RecoveryInfo` values
   (fixed `at(day, hour)` instants) or real files in a `QTemporaryDir` whose modification
   times are SET (`writeWithTime` -> `QFile::setFileTime`), and the symlink is created with
   `QFile::link` before the decision. Nothing waits for a timer; nothing depends on the
   wall clock.
3. **The fix is at the cause and complete.**
   Yes. The cause is the identity comparison, not the prompt or the timeline: both now ask
   `pathsResolveToTheSameFile()` after their own text comparison
   (`src/core/ProjectRecovery.cpp:117-128`, `src/core/RevisionTimeline.cpp:228-233`).
   Every caller was checked (one for `decideRecovery`: `main.cpp:1705`; one for
   `applyAutosaveIdentity`: `findRevision`, reached by `revisions.list`, `revisions.compare`,
   `revisions.restore` and `project.restore_revision`); the negative controls
   (`aSymlinkToADifferentProjectIsStillAnotherProject`, and the timeline's
   `otherLink` assertion) prove resolving links does not make two files one project.
4. **No collateral damage.**
   Yes. `pathsResolveToTheSameFile` answers false for a path with no canonical form, so a
   missing/moved project keeps the old text answer (existing slot
   `aRecoveryWhoseProjectFileIsGoneIsStillOffered` passes). The sidecar format, the
   `MaxRecoveryIdentityBytes` bound, the freshness rule, the verdict names and every
   detail string are untouched, so old projects, old sidecars and upstream-written
   recoveries load and are decided exactly as before (their slots pass unchanged, including
   `aRecoveryFileWithNoSidecarIsReadAndOffered` and
   `anOversizedIdentitySidecarIsReadAsAbsent`). No limit or check was added that could
   reject a caller.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.**
   Not applicable: the verdict is FIXED. For contrast, the code that shows it was REAL is
   quoted above (`git show 3f0657056d:src/core/ProjectRecovery.cpp`, `comparablePath()` and
   `namesAnotherProject()` before the edit) and the accepted fix is on `bugs/qwen-5234`
   only (`git branch --contains 77b10c1f0a`).

## Other findings

- `src/core/ControlCommandsDocuments.cpp:277-280` (`sameFile`, used by `recentOthers()` to
  hide the session's own file from the recent-projects list) compares
  `QFileInfo::absoluteFilePath()`, so a symlink spelling of the current project would
  appear as another recent project. It is the same class of mistake but a different rule
  and a different user-visible behaviour (the recent list, not recovery); not changed
  here.
- `ctest -R 'Revision|Recovery'` lists `RecordingRecoveryMenuTest` and
  `AudioAlsaResumeRecoveryTest` as `Not Run`: their binaries are not built in this build
  tree (`ls build/tests/<name>` is empty), which is unrelated to this change - neither
  file is touched by the diff and both were `Not Run` before the four sibling targets
  were built as well.
