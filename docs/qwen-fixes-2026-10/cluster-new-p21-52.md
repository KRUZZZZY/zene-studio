FIXED

# Cluster new-p21-52 - `project.conflicts` reported 0 for an unknown count on a conflicted file

The finding is real, and it had one sibling the report did not name: `project.merge` clamped the
same unreadable count into `conflicts: 0` (its own description: "'conflicts' is 0 for a clean
merge"). Both now leave an unstated count at `-1` (unknown) instead of answering with the one value
the surface documents as "not conflicted"/"clean merge".

## The defect (code evidence, read this session)

| What | Where | Fact |
|---|---|---|
| The clamp the finding names | `src/core/ControlCommandsProjectMmpzGit.cpp:410-413` (before the fix) | `int count = conflictCountFromReport(text); if (r.exitCode == 0 && count < 0) { count = 0; }` then `result.insert("conflict_count", qMax(count, 0));` - for exit 1 and an unparsable report `count` is `-1`, and `qMax(-1, 0)` answers `0`. |
| The documented meaning of that 0 | `src/core/ControlCommandsProjectMmpzGit.cpp:392-396` (the command's own description) | "Reads one file and writes nothing; `conflict_count` 0 means the file is not conflicted." So the clamped reply told a caller a conflicted file was clean. |
| The helper already says "unknown" | `src/core/ControlCommandsProjectMmpzGit.cpp:156-165` | "The report's own header names the count ... -1 when the text does not carry it, so a caller is never handed an invented number." The clamp was the only thing defeating that. |
| Where exit 1 comes from | `tools/mmpz-git/mmpz_git.py:1325-1329` | `cmd_conflicts` exits 0 with "mmpz-git: no conflicts marked in %s" and exits 1 with `render_report(...)`, whose header is "mmpz-git: %d conflict(s) to resolve in %s" (`:757-766`). Exit 1 IS "this file carries conflicts"; the number lives only in a header that a driver whose format moved, or a truncated report, does not carry. |
| The sibling | `src/core/ControlCommandsProjectMmpzGit.cpp:241-249` (before the fix) | `mergeResult` did `r.exitCode == 0 ? 0 : qMax(conflicts, 0)` with the comment "never an invented number" in the same function - the same `-1 -> 0` on the merge path, whose report is the driver's stderr (`tools/mmpz-git/mmpz_git.py:1214-1217`). |

## The fix (smallest change at the cause)

`src/core/ControlCommandsProjectMmpzGit.cpp`:

- new `reportedConflictCount(int exitCode, const QString& reportText)` next to `conflictCountFromReport`
  (`:167-179`): exit 0 -> `0` (the driver's "none marked" answer, which names no number because there
  is none), every other exit -> the count the report states, i.e. `-1` when it states none.
- `project.conflicts`: the clamp line is gone; the reply inserts
  `reportedConflictCount(r.exitCode, text)` (`:424`).
- `project.merge`: `mergeResult` inserts `reportedConflictCount(r.exitCode, r.stderrText)` (`:260`).

No command, description, schema or `commands_snapshot.json` entry changed (a description edit would
move the snapshot; the fix needs none). No header changed, so nothing else needed rebuilding beyond
the targets listed below. Nothing here touches the audio thread, undo, or a control command; both
commands stay `not_mutating` (`src/core/ControlReversibilityTableMmpzGit.cpp:66`).

## Regression test

`tests/src/core/ControlProjectMmpzGitTest.cpp` (new file, registered in `tests/CMakeLists.txt:311-315`,
`tests/fork-sources.txt:2859-2862` and - as the whole-tree manifest's own recipe derives it -
`tests/all-sources.txt:2969`):

- `projectConflictsReportsTheCountItsReportNames` - exit 1 with "mmpz-git: 2 conflict(s) to resolve ..."
  answers 2; exit 0 with "no conflicts marked in ..." answers 0. (Guards against a "fix" that always
  answers -1 or refuses.)
- `projectConflictsDoesNotReportAnUnnamedCountAsClean` - exit 1, report with no header: the count is
  `-1`, the report is still in the reply.
- `projectMergeDoesNotReportAnUnnamedConflictCountAsClean` - the merge sibling: exit 1 with the header
  on stderr answers 3; without it, `-1`.

The seam is `MMPZ_GIT_TOOL`: a fake driver written by the test (`writeFakeTool`) is what
`findMmpzGitTool` resolves (`src/core/ControlCommandsProjectMmpzGit.cpp:57-63`), so each answer depends
only on the text the driver writes and the code it exits with. No wall clock, no sleep, no real merge,
no ordering dependency; `ToolOverride` restores the variable after each block.

It lives in its own file because the file-length ratchet refused growing
`tests/src/core/ControlSuccessPathsTest.cpp` (486 code lines at the base; the first attempt, which
added the three slots there, was reported by the gate as "new file over 500 lines" - see
`gate-1-feature-check.log`). No gate limit, baseline or ratchet was touched.

## Commands and EXIT codes (copied from the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-52.r1/logs`)

| Step | Working directory and exact command | Result |
|---|---|---|
| RED, first location (test in `ControlSuccessPathsTest.cpp`) | worktree: `cmake --build build --target ControlSuccessPathsTest > .../build-1.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| | `build/tests`: `ctest -R '^ControlSuccessPathsTest$' --output-on-failure > .../test-1.log 2>&1; echo EXIT=$?` | `EXIT=8` - `Actual 0`, `Expected -1` in both new slots (`test-1.log`) |
| Gate, which moved the test | worktree: `python3 .../feature_check.py <worktree> > .../gate-1-feature-check.log 2>&1; echo EXIT=$?` | `EXIT=1`, only `FAIL file-length NEW: new file over 500 lines: tests/src/core/ControlSuccessPathsTest.cpp (606)` |
| Build the new test target | worktree: `cmake --build build --target ControlProjectMmpzGitTest -j4 > .../build-10-new-test.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| GREEN, before the revert proof | `build/tests`: `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-11-new-green.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| Save the product patch | worktree: `git diff -- src/core/ControlCommandsProjectMmpzGit.cpp > .../fix.patch` | `DIFF_EXIT=0` (`fix.patch.exits`) |
| Reverse it | worktree: `git apply -R .../fix.patch` | `REVERSE_EXIT=0` |
| Rebuild without the fix | worktree: `cmake --build build --target ControlProjectMmpzGitTest -j4 > .../build-11-red.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| RED proof | `build/tests`: `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-12-red-proof.log 2>&1; echo EXIT=$?` | `EXIT=8` - `Actual 0` / `Expected -1` at `ControlProjectMmpzGitTest.cpp(201)` and `(235)`; the two guard slots still `PASS` |
| Restore the fix | worktree: `git apply .../fix.patch` | `APPLY_EXIT=0` |
| Rebuild with the fix | worktree: `cmake --build build --target zene ControlProjectMmpzGitTest -j4 > .../build-12-green.log 2>&1; echo EXIT=$?` | `EXIT=0` |
| GREEN proof | `build/tests`: `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-13-green-proof.log 2>&1; echo EXIT=$?` | `EXIT=0` (1/1 passed) |
| Family, rebuilt after the test moved out | worktree: `cmake --build build --target ControlSuccessPathsTest -j4 > .../build-13-family-rebuild.log 2>&1; echo EXIT=$?`; `build/tests`: `ctest -R '^ControlSuccessPathsTest$' --output-on-failure > .../test-15-family-rebuilt.log 2>&1; echo EXIT=$?` | build `EXIT=0`; test `EXIT=8` - `15 passed, 3 failed`, the three failures listed below |
| Those three are pre-existing, not mine | `build/tests`: `ZENE_CONTROL_CHECK_RESULTS=1 ./ControlSuccessPathsTest controllerFeedbackTakeoverAndTemplates failedBuiltInDocumentKeepsCurrentSession failedBuiltInDocumentSaveKeepsCurrentSession > .../test-2-preexisting-only.log 2>&1; echo EXIT=$?` | `EXIT=3` - they fail with only those slots selected, so they do not depend on the new test |
| Why they fail here | shell: `mkdir -p "/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates"` | `mkdir: cannot create directory ...: Read-only file system` - the tests need writable paths under `Documents/`, which this session's mount does not provide |
| Sibling commands | worktree: `cmake --build build --target ControlSurfaceReferenceTest ControlResultSchemaTest ControlRegistryTest -j4 > .../build-7-siblings.log 2>&1; echo EXIT=$?`; `build/tests`: `ctest -R '^(ControlSurfaceReferenceTest\|ControlResultSchemaTest\|ControlRegistryTest)$' --output-on-failure > .../test-10-siblings.log 2>&1; echo EXIT=$?` | build `EXIT=0`; test `EXIT=0` (3/3 passed) |
| Gates (after the commit) | worktree: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-2-feature-check.log 2>&1; echo EXIT=$?` | `EXIT=0` - all eight rows `PASS` |
| Gate caught the manifest gap the commit exposed | `.../gate-2-feature-check.log` was taken pre-commit; after it, `feature_check.py > ...` reported `fork-sources exit 1` / `all-sources-reproduce exit 1` | the whole-tree manifest did not derive the new test source. Re-derived from its header recipe (`.../regen-all-sources.sh`, `EXIT=0`, 3640 entries; `diff` against the old entry list: the single line `> tests/src/core/ControlProjectMmpzGitTest.cpp`), written over the entry list (`tests/all-sources.txt`, one line added) |
| Gates (final) | worktree: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-3-feature-check.log 2>&1; echo EXIT=$?` | `EXIT=0` - fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all `PASS` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Red: `git apply -R .../fix.patch` (`REVERSE_EXIT=0`), rebuild (`build-11-red.log EXIT=0`),
  `ctest -R '^ControlProjectMmpzGitTest$'` -> `test-12-red-proof.log EXIT=8`, failing at
  `ControlProjectMmpzGitTest.cpp(201)` with `Actual 0` / `Expected -1` and at `(235)` likewise.
  Green: `git apply .../fix.patch` (`APPLY_EXIT=0`), rebuild (`build-12-green.log EXIT=0`), same
  ctest -> `test-13-green-proof.log EXIT=0`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The values are injected, not
  observed: `writeFakeTool` writes a Python driver whose stdout/stderr and exit code the test chooses,
  and `MMPZ_GIT_TOOL` (`ToolOverride`, restored in the destructor) is the seam
  `findMmpzGitTool` honours. The only external dependency is the same `python3` the shipped driver
  already needs, which the sibling test `ControlSuccessPathsTest::mmpzToolExitsWithAnUndocumentedCode`
  uses the same way. No `QSKIP`, no `QEXPECT_FAIL`, no timing wait anywhere in the new file.
- **The fix is at the cause and complete.** The cause is one clamp expressed twice; both call sites of
  `conflictCountFromReport` now go through one `reportedConflictCount`, so the two commands that
  report a conflict count cannot disagree again. The other two commands in the same file are checked
  and unaffected: `project.diff` already omits its four numbers when its own header is unreadable
  (`:368-374`) and never invented a count; `project.audible_diff` reports `differ`/`exit_code`, not a
  count. `project.diff`'s and `project.conflicts`' exit-2 refusals are untouched. Nothing outside this
  translation unit reads the count.
- **Sibling commands the check lists for the changed command files.**
  `project.merge` - the same defect, fixed here (test above).
  `project.diff` - never had the defect; its unreadable header omits the four numbers instead of
  zeroing them (`src/core/ControlCommandsProjectMmpzGit.cpp:366-376`), so it stays consistent with the
  new rule and was not changed.
  `project.audible_diff` - no count in its reply; unchanged.
  Every other `project.*` id lives in another file of the group (assets, media, archive, template,
  relink) and none of them uses `conflictCountFromReport` or the mmpz-git driver.
- **No collateral damage: old projects and saved data still load as before.** Nothing on the load or
  save path changed: the diff is two inserts in one handler plus one helper in
  `src/core/ControlCommandsProjectMmpzGit.cpp`, and `zene` rebuilds clean (`build-12-green.log EXIT=0`).
  No limit or check was added, so no other caller can be rejected by one. The clean and the
  count-bearing answers are unchanged and are pinned by
  `projectConflictsReportsTheCountItsReportNames` and the first half of the merge test: `0` for exit 0,
  `N` when the report names N - the only new value is `-1` where the driver's exit 1 carried no
  number, which previously produced the false `0`.
- **Not applicable: ALREADY-FIXED / FALSE-POSITIVE evidence.** The verdict is FIXED; the pre-fix code
  and the failing run are recorded above.
- **Realtime and undo.** Both handlers run on the UI thread and spawn a child process
  (`runTool`, `src/core/ControlCommandsProjectMmpzGit.cpp:132-155`); no audio-thread code, no model,
  no journal and no undo record is touched. Both commands stay `not_mutating`, so no undo step is
  added or merged.
- **Undo/command surface unchanged.** No control command was added, removed or renamed, and no
  argument, result or description changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  and `docs/CAPABILITIES-0.3.0.md` are untouched and `ControlSurfaceReferenceTest` still passes
  (`test-10-siblings.log EXIT=0`).

## Other findings

- `tests/src/core/ControlSuccessPathsTest.cpp` fails three slots in this environment
  (`controllerFeedbackTakeoverAndTemplates`, `failedBuiltInDocumentKeepsCurrentSession`,
  `failedBuiltInDocumentSaveKeepsCurrentSession`) because they need writable paths under
  `Documents/Zene Studio`, and this session's shell and test processes see that mount read-only
  (`mkdir: ... Read-only file system`; `test-2-preexisting-only.log EXIT=3` shows they fail with only
  those slots selected). Not caused by this fix and not repaired here - it needs a writable home.
- In this lane's build tree `cmake --build` did not pick up a new target from `tests/CMakeLists.txt`
  on the first invocation (`make: *** No rule to make target 'ControlProjectMmpzGitTest'`); the target
  appeared once make regenerated the build system in that same run. Configuring directly is refused
  by the guard (`bunny-guard: configuring is the parent's job ... EXIT=97`).
- `project.conflicts`' reply carries no `exit_code`, while `project.diff`'s does. That is why the
  count is the command's only statement about the file, and why 0 was dangerous; adding a field would
  move the published schema and the snapshot, so this fix does not change the reply shape.
