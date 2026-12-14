FIXED

# Cluster new-p12-202-port: `in_repository` was read off the listed history

This is the port of cluster new-p12-202 (BUG 7) onto the
`bugs/qwen-new-p12-202-port-port` branch. The fixed version exists in this
repository as commit `0e66828605` on branch `bugs/qwen-new-p12-202`; this
session re-derived the RED/GREEN evidence on THIS branch and ported the product
change and the four regression slots, adapting the test additions to this
branch's `RevisionTimelineTest` layout (which has one extra Unix-only symlink
slot at the end of `RevisionTimelineTestParts3.h`).

## The bug

`src/core/RevisionTimelineGit.cpp:209` (before the fix) read

```cpp
report->insert(QStringLiteral("in_repository"), !listed.isEmpty());
```

after a `git log` that ran. A project that IS in a repository but has no commit
naming it makes `git log -- <path>` exit 0 with empty output, so the report said
`in_repository: false` while the sentence beside it (`:214`) said "the file is
in a repository but no commit names it yet". The field and its reason
contradicted each other. A repository with no commits yet is the failure half:
`git log` exits non-zero there, and the old `noHistoryReason()` called it "not a
repository".

## The fix (cause, not symptom)

`src/core/RevisionTimelineGit.cpp`:

* `inRepository(dir, logRan)` (lines 91-105) answers repository membership on
  its own. A `git log` that ran is already proof (git refuses to run outside a
  repository). When the log did not run, it asks
  `git rev-parse --is-inside-work-tree` through the same bounded `runGit()`.
* `entries()` (lines 223-234) computes `const bool repository =
  inRepository(dir, logged)` and writes `in_repository` from it
  (`:229`) BEFORE the "log failed" branch, so the field no longer depends on
  `listed`. `listed` keeps its old meaning and `MaxGitEntries` is untouched.
* `noHistoryReason(projectPath, repository)` (lines 107-126) takes that answer,
  so a repository that could not be read is no longer called "not a
  repository".

The `no project path` / `include_git: false` writers of the field
(`src/core/RevisionTimeline.cpp:339`, `:351`, default `:385`) still answer
`false`: nothing was asked of a repository there, and their reasons say so.
They were not touched.

The product file after the port is byte-identical to the fixed version:
`git diff 0e66828605:src/core/RevisionTimelineGit.cpp -- src/core/RevisionTimelineGit.cpp`
printed nothing, and `git show 0e66828605 -- src/core/RevisionTimelineGit.cpp | git apply --check -R`
exited 0 against the ported tree.

## The regression test

`tests/src/core/RevisionTimelineTest.cpp` declares four slots (lines 340-356)
and the helpers `gitOutputIn`, `commitFileInFreshRepository`, `gitReportOf`,
`gitReportThroughTheRegistry`, `gitReasonOf` (lines 169-213).
`tests/src/core/RevisionTimelineTestParts3.h` holds the definitions (lines
190-254):

| Slot | Path covered |
|---|---|
| `gitReportKeepsRepositoryApartFromHistory` | the reported case: a repository WITH a commit that does not name the project; `in_repository` true, `listed` 0, reason "no commit names it" |
| `theRegistryReportsTheRepositoryOfAnUntrackedProject` | the same answer through `revisions.list` via `ControlRegistry::invoke` - the socket path |
| `gitReportOfAnUnbornRepositoryStillNamesTheRepository` | the failure branch: repository with no commits yet (`git log` exits 128) - `in_repository` true and the reason must not say "not a repository" |
| `aDirectoryOutsideAnyRepositoryIsNotReportedAsOne` | negative control: the expected answer is read from git itself, so a report that always answered true cannot pass |

The existing `gitHistoryIsListedAndRestorable`
(`RevisionTimelineTestParts2.h:121-136`) still covers the normal path (tracked
project, commits listed and restorable) and passes unchanged.

## Evidence (all from this session; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-202-port.r2/logs`)

`$LOG` is that folder. Builds ran from the worktree, ctest from `build/tests`.

| Check | Exact command | Exit | Evidence |
|---|---|---:|---|
| RED, test only, no product change | `cmake --build build --target RevisionTimelineTest -j4 > $LOG/red-build-1.log 2>&1` then `cd build/tests && ctest -R "^RevisionTimelineTest$" --output-on-failure > $LOG/red-test-1.log 2>&1` | build 0, test **8** | `Totals: 37 passed, 3 failed, 0 skipped`. `gitReportKeepsRepositoryApartFromHistory` FAILED: `in_repository` FALSE with reason "the file is in a repository but no commit names it yet"; `theRegistryReportsTheRepositoryOfAnUntrackedProject` FAILED the same; `gitReportOfAnUnbornRepositoryStillNamesTheRepository` FAILED with `in_repository` FALSE and "not a repository" in the reason. The negative control passed. |
| GREEN, fix in place | `cmake --build build --target zene RevisionTimelineTest -j4 > $LOG/green-build-1.log 2>&1` then `cd build/tests && ctest -R "^RevisionTimelineTest$" --output-on-failure > $LOG/green-test-1.log 2>&1` | build 0, test **0** | all slots pass, including the four new ones |
| Capture the product patch | `git diff -- src/core/RevisionTimelineGit.cpp > $LOG/fix.patch` | 0 | 74 lines, product file only |
| Reverse it | `git apply -R $LOG/fix.patch` | 0 | `git status --short` then shows only the two test files |
| Rebuild without the fix | `cmake --build build --target RevisionTimelineTest -j4 > $LOG/red2-build-1.log 2>&1` | 0 | - |
| RED, product change reverted | `cd build/tests && ctest -R "^RevisionTimelineTest$" --output-on-failure > $LOG/red2-test-1.log 2>&1` | **8** | `Totals: 37 passed, 3 failed`; the same three bug slots fail, the negative control passes |
| Restore the fix | `git apply $LOG/fix.patch` | 0 | `git status --short` shows `M src/core/RevisionTimelineGit.cpp` again |
| Rebuild with the fix | `cmake --build build --target zene RevisionTimelineTest -j4 > $LOG/green-build-2.log 2>&1` | 0 | - |
| GREEN, fix restored | `cd build/tests && ctest -R "^RevisionTimelineTest$" --output-on-failure > $LOG/green-test-2.log 2>&1` | **0** | 1/1 passed |
| Build the rest of the ctest family | `cmake --build build --target ProjectRevisionRestoreStagingTest RevisionRestoreCreatedFileUndoTest RevisionsDocsTest RevisionsWorkflowTest -j4 > $LOG/family-build-1.log 2>&1` | 0 | all four targets built |
| Whole ctest family | `cd build/tests && ctest -R "Revision" --output-on-failure > $LOG/family-test-1.log 2>&1` | **0** | 5/5 passed: RevisionTimelineTest, ProjectRevisionRestoreStagingTest, RevisionRestoreCreatedFileUndoTest, RevisionsDocsTest, RevisionsWorkflowTest |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/feature-check-1.log 2>&1` | **0** | every row PASS, `RESULT: PASS` |

## Test matrix

| Path | Case | Result |
|---|---|---|
| Normal - tracked project with commits | existing `gitHistoryIsListedAndRestorable` | passes before and after |
| The bug - log runs, lists nothing | `gitReportKeepsRepositoryApartFromHistory` | fails before, passes after |
| Command path - `revisions.list` via `invoke()` | `theRegistryReportsTheRepositoryOfAnUntrackedProject` | fails before, passes after |
| Failure - log cannot run (unborn repository) | `gitReportOfAnUnbornRepositoryStillNamesTheRepository` | fails before, passes after |
| Reconfiguration - `include_git: false`, empty project path | unchanged branches, `RevisionTimeline.cpp:339/351/385`; covered by existing `anUnsavedSessionListsNoArtefactsFromTheWorkingDirectory` and `refusalsAreTypedAndWriteNothing` | pass |
| Negative control - directory that is not a work tree | `aDirectoryOutsideAnyRepositoryIsNotReportedAsOne` | passes before and after |
| Exhaustion - caps | `MaxGitEntries` (10), `MaxEntries` (24) and `MaxRevisionBytes` untouched; `listed` stays the capped count | no new limit |
| Audio thread | not involved: `revisions.list` is a read-only control handler on the UI thread; no process/render code touched | by construction |
| Platform build | no header changed, so no extra target includes it; the test uses Qt-5-compatible API (`QProcess::start(program, args)`, `QByteArrayLiteral`, `QByteArray::trimmed`, `QDir::mkpath`); built here with Qt 6.12.0 | built here |

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** `git apply -R $LOG/fix.patch` EXIT=0 -> rebuild EXIT=0 ->
  ctest **EXIT=8** (`Totals: 37 passed, 3 failed`, red2-test-1.log). `git apply
  $LOG/fix.patch` EXIT=0 -> rebuild EXIT=0 -> ctest **EXIT=0** (green-test-2.log).
  The first RED run (red-test-1.log, EXIT=8) was the same pair seen with only
  the test added.
* **The test is deterministic: no wall-clock timing, sleeps or races.** No
  assertion depends on a time value. The git identity is injected with
  `-c user.email=... -c user.name=timeline`
  (`RevisionTimelineTest.cpp:185-186`), so no global git config is read, and
  commit timestamps are never asserted. The only waiting is the bounded
  `waitForFinished(20000)` of a `QProcess` (a bound, not a sleep), and git runs
  synchronously in the test thread. The negative control reads git's own
  `rev-parse --is-inside-work-tree` answer instead of assuming where the temp
  directory lives. The product's `runGit()` is the existing bounded wait,
  unchanged.
* **The fix is at the cause and complete: every caller and sibling checked.**
  `timelineGit::entries()` has exactly one caller, `listProjectRevisions()`
  (`src/core/RevisionTimeline.cpp:346`), which stores the report it fills. The
  other writers of `in_repository` (`RevisionTimeline.cpp:339` for no project
  path, `:351` for `include_git: false`, default `:385`) answer `false` because
  no repository was asked about, and their reasons say so. `revisions.list` is
  the only command returning the report
  (`src/core/ControlCommandsRevisions.cpp:304`); no `src/gui` code reads
  `in_repository`, and `docs/REVISION-TIMELINE.md:29` describes the git half
  qualitatively, so no doc figure moved. The sibling `bytesOfCommit()` is a
  read refusal, not a membership answer, and is unchanged.
* **No collateral damage.** No project format, save/load path, revision
  artefact or user file is touched: the change only decides one JSON field and
  the sentence beside it. No limit or check was added (`MaxGitEntries`,
  `MaxEntries`, `MaxRevisionBytes`, `GitTimeoutMs` unchanged). `include_git:
  false` and an empty project path behave exactly as before, and the whole
  `ctest -R "Revision"` family passes 5/5 (family-test-1.log).
* **If your verdict is ALREADY-FIXED or FALSE-POSITIVE:** not applicable - the
  verdict is FIXED, with the code evidence above (`RevisionTimelineGit.cpp:209`
  before, `:229` after) and the RED run reproducing the contradiction.
* **Realtime, undo and commands.** Nothing on the audio thread changed: the
  edited translation unit is reached from `revisions.list`, a read-only
  control handler on the UI thread; the only wait added is the existing
  bounded `QProcess` call on the failure path. No undo step or command was
  added, so `ControlCommandsSnapshot` does not move.
* **Registration.** `src/core/RevisionTimelineGit.cpp` is a fork-added file
  already listed in `tests/fork-sources.txt`; the edited test files are already
  registered in `tests/all-sources.txt`. No new product file and no inherited
  file was changed, so `tests/upstream-modifications.txt` is untouched. No
  header changed; `zene` was rebuilt anyway.

## Other findings

- `RevisionTimelineTest::gitHistoryIsListedAndRestorable`
  (`RevisionTimelineTestParts2.h:106`) skips itself with
  `QSKIP("no git on this machine")` when git is absent. It is pre-existing and
  was not edited; the four new slots deliberately carry no skip.
- Pre-existing contract gap (not fixed here): the git report omits `listed`
  when the history command fails, although `docs/REVISION-TIMELINE.md:29` lists
  it as a field.
