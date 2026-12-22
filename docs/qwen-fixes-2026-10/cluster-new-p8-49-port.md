FIXED

# Cluster new-p8-49-port - `project.diff` could return success without its required summary

The finding is real. `project.diff` declared four summary counts in its result schema
(`added`, `removed`, `changed`, `moved`) but its handler inserted them only when the
driver's `# operations:` header parsed. Every other successful diff - including the
driver's own headerless successes - answered `ok` with no summary at all, and a missing
key reads back as `0`, so a caller could not tell "no summary" from "nothing changed".
The success reply now always carries all four counts: the header's numbers when the
header names them, the counts the driver's headerless markers name (`# no semantic
changes` -> all zero; a moves-only diff -> the `>` move lines counted), and `-1`
(unknown, the sentinel this file already uses for unstated counts) when the text names
no count.

## The defect (code evidence, read this session)

| What | Where | Fact |
|---|---|---|
| The conditional insert | `src/core/ControlCommandsProjectMmpzGit.cpp:366-377` (before the fix) | `if (summary.added >= 0) { result.insert("added", ...); ... }`, then unconditional `operations`/`exit_code` and `ControlResult::success(result)`. A headerless success carried neither count nor an error. |
| The declared summary | `src/core/ControlCommandsProjectMmpzGit.cpp:392-399` (after the fix, unchanged lines) | `cmd.resultSchema` declares `added`, `removed`, `changed`, `moved` as integer properties - the reply shape a client codes against. |
| The unknown sentinel already in the struct | `src/core/ControlCommandsProjectMmpzGit.cpp:181-187` | `DiffSummary` defaults every count to `-1`; the guard was the only thing throwing that information away instead of reporting it. |
| Why a headerless success is legitimate, not a tool error | `tools/mmpz-git/mmpz_git.py:495-503` | `cmd_diff` writes the `# operations:` header only `if ops:`; a moves-only diff writes only `# position/order changes:` plus its move lines, and an empty diff writes `# no semantic changes`. All three paths `return 0` (`:509`). Refusing a missing header would reject identical-file and pure-reordering diffs the real driver produces (also shown at `tools/mmpz-git/demo-output.txt:264-267`). |
| The sibling rule in the same file | `src/core/ControlCommandsProjectMmpzGit.cpp:167-179`, `:305`, `:471` | `reportedConflictCount` (cluster new-p21-52) keeps an unstated count at `-1` "so a caller is never handed an invented number", and `project.merge`/`project.conflicts` always insert their count. `project.diff` was the only verb in the file that could omit its declared count. |

## The fix (smallest change at the cause)

`src/core/ControlCommandsProjectMmpzGit.cpp` only; no header, schema, description or
command changed, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` does
not move and no snapshot regeneration is needed:

- `diffSummaryFromText` (`:219-250`): header present -> its four numbers (unchanged
  behaviour). Else `# no semantic changes` -> `0,0,0,0` (the marker the driver writes
  for an empty diff, `mmpz_git.py:502-503`). Else a `# position/order changes:`
  section with no added/removed/changed line -> zeroes plus the count of `>` move
  lines (`movedLineCount`, `:192-207`; moves-only is the driver's other headerless
  success, `mmpz_git.py:495-501`). Any other headerless text leaves all four at `-1`.
- The handler (`:418-421`): the `if (summary.added >= 0)` guard is gone; all four keys
  are inserted unconditionally, exactly as `project.merge` always inserts `conflicts`.

Nothing here touches the audio thread, undo or the load/save path: both commands stay
`not_mutating`, the handler runs on the calling thread spawning the same child process
(`runTool`, 120 s bound unchanged).

## Regression test

`tests/src/core/ControlProjectMmpzGitTest.cpp` (existing file/target for this command
family; no registration change needed) - four new slots, all through the registry with a
fake driver (`writeFakeTool` + `MMPZ_GIT_TOOL` `ToolOverride`, the seam
`findMmpzGitTool` honours at `src/core/ControlCommandsProjectMmpzGit.cpp:60-63`), each
asserting key *presence* via `hasDiffSummary` (`:121`) before values, because a missing
key's `toInt()` is `0` and would pass a value-only check:

- `projectDiffReportsTheSummaryItsHeaderNames` (`:252`) - normal path guard: header
  `2 added, 1 removed, 3 changed, 4 moved` answers those numbers.
- `projectDiffReportsNoSemanticChangesAsZeroes` (`:281`) - the driver's identical-file
  output: all four keys present, all `0`, empty operations.
- `projectDiffReportsAMovesOnlySummary` (`:308`) - two `>` move lines, no header: `0,0,0,2`.
- `projectDiffReportsAnUnknownSummaryWhenNoHeaderNamesOne` (`:337`) - an operation line
  with no header and no marker: all four keys present at `-1`, operations preserved.

The failure path (undocumented tool exit) is unchanged and still covered by
`ControlSuccessPathsTest::mmpzToolExitsWithAnUndocumentedCode`, re-run below.

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-49-port.r2/logs`)

| Step | Exact command | Result |
|---|---|---|
| RED build | `cmake --build build --target ControlProjectMmpzGitTest -j4 > .../build-1-red.log 2>&1` | `EXIT=0` |
| RED | `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-1-red.log 2>&1` (from `build/tests`) | `EXIT=8` - `Totals: 6 passed, 3 failed`; each new headerless slot fails on `'hasDiffSummary(reply.result)' returned FALSE. (the reply dropped part of its summary)` |
| GREEN build | `cmake --build build --target ControlProjectMmpzGitTest -j4 > .../build-2-green.log 2>&1` | `EXIT=0` |
| GREEN | `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-2-green.log 2>&1` | `EXIT=0` - 1/1 passed |
| Family build | `cmake --build build --target zene ControlProjectMmpzGitTest ControlSuccessPathsTest ControlSurfaceReferenceTest ControlResultSchemaTest -j4 > .../build-3-family.log 2>&1` | `EXIT=0` |
| Family | `ctest -R '^(ControlProjectMmpzGitTest\|ControlSurfaceReferenceTest\|ControlResultSchemaTest)$' --output-on-failure > .../test-3-family.log 2>&1` | `EXIT=0` - 3/3 passed |
| Real-tool slots | `./ControlSuccessPathsTest projectDiffMergeAndConflicts mmpzToolExitsWithAnUndocumentedCode > .../test-4-successpaths-diff.log 2>&1` (from `build/tests`) | `EXIT=0` - `Totals: 4 passed, 0 failed` (the real `mmpz_git.py` tempo-diff and the undocumented-exit refusal) |
| Save product patch | `git diff -- src/core/ControlCommandsProjectMmpzGit.cpp > .../fix.patch` | `DIFF_EXIT=0` |
| Reverse it | `git apply -R .../fix.patch` | `REVERSE_EXIT=0` |
| Rebuild without fix | `cmake --build build --target ControlProjectMmpzGitTest -j4 > .../build-4-redproof.log 2>&1` | `EXIT=0` |
| RED proof | `ctest -R '^ControlProjectMmpzGitTest$' --output-on-failure > .../test-5-redproof.log 2>&1` | `EXIT=8` - `Totals: 6 passed, 3 failed`, same `hasDiffSummary` failures |
| Restore fix | `git apply .../fix.patch` | `APPLY_EXIT=0` |
| Rebuild with fix | `cmake --build build --target zene ControlProjectMmpzGitTest ControlSuccessPathsTest ControlSurfaceReferenceTest ControlResultSchemaTest -j4 > .../build-5-greenproof.log 2>&1` | `EXIT=0` |
| GREEN proof | `ctest -R '^(ControlProjectMmpzGitTest\|ControlSurfaceReferenceTest\|ControlResultSchemaTest)$' --output-on-failure > .../test-6-greenproof.log 2>&1` | `EXIT=0` - 3/3 passed |
| Real-tool slots again | `./ControlSuccessPathsTest projectDiffMergeAndConflicts mmpzToolExitsWithAnUndocumentedCode > .../test-7-successpaths-diff.log 2>&1` | `EXIT=0` - `Totals: 4 passed, 0 failed` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-1-feature-check.log 2>&1` | `EXIT=0` - all eight rows `PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| Completion check, pre-commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-49-port > .../submit-1.log 2>&1` | `EXIT=1` - only the expected pre-commit items (nothing committed yet, report not yet written, tree dirty); `gates` already `PASS`. Re-run after the commit. |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Red: `git apply -R .../fix.patch` (`REVERSE_EXIT=0`), rebuild `build-4-redproof.log`
  `EXIT=0`, `ctest -R '^ControlProjectMmpzGitTest$'` -> `test-5-redproof.log` `EXIT=8`
  (`Totals: 6 passed, 3 failed`, the three headerless slots failing on `hasDiffSummary`).
  Green: `git apply .../fix.patch` (`APPLY_EXIT=0`), rebuild `build-5-greenproof.log`
  `EXIT=0`, same ctest family -> `test-6-greenproof.log` `EXIT=0` (3/3). The same RED was
  seen before the fix existed (`test-1-red.log` `EXIT=8`) and GREEN after it
  (`test-2-green.log` `EXIT=0`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
  `MMPZ_GIT_TOOL`: `writeFakeTool` writes a Python driver whose stdout and exit code the
  test chooses byte-for-byte (header, `# no semantic changes`, moves section, or no
  marker), and `ToolOverride` restores the variable afterwards. No `QSKIP`/
  `QEXPECT_FAIL`, no sleeps, no ordering dependency between slots; the only external
  dependency is the `python3` the shipped driver itself needs, as in the sibling slots.
- **The fix is at the cause and complete.** The cause is the conditional insert in the
  `project.diff` handler; it is now unconditional, and `diffSummaryFromText` names a
  count for every output the real driver produces (`mmpz_git.py:495-503`: header, moves
  only, no changes) instead of leaving the caller to guess. Every sibling in the file was
  checked: `project.merge` and `project.conflicts` already always insert their count
  (`:305`, `:471`) and are unchanged; `project.audible_diff` declares no count and always
  inserts `differ`/`report`/`exit_code`, unchanged. The unknown case follows this file's
  own precedent (`reportedConflictCount`, `:175-179`): present at `-1`, never invented,
  never clamped to `0`. Exit-code handling (`toolFailed`/`runTimedOut`) is untouched.
- **No collateral damage: old projects and saved data still load as before.** Nothing on
  the load/save path changed - one handler in
  `src/core/ControlCommandsProjectMmpzGit.cpp` plus its parser helper; `zene` rebuilds
  clean (`build-5-greenproof.log` `EXIT=0`) and the real-driver diff slots still pass
  (`test-7-successpaths-diff.log` `EXIT=0`). No limit or check was added, so no legitimate
  caller is newly rejected: identical-file and moves-only diffs, which the real driver
  answers headerless with exit 0, still succeed - now with true `0` counts instead of
  missing keys. The only changed values are for headerless outputs: previously missing
  (reading back as `0`), now the stated zeroes / move count, or `-1` where the text names
  no count. Header-present replies are byte-identical in shape and values, pinned by
  `projectDiffReportsTheSummaryItsHeaderNames`.
- **Not applicable: ALREADY-FIXED / FALSE-POSITIVE evidence.** The verdict is FIXED; the
  pre-fix conditional insert and the failing runs are recorded above.
- **Realtime, undo and commands.** The handler runs on the calling thread and spawns the
  tool child process; no audio-thread code, allocation on the render thread, model or
  journal is touched, and the command stays `not_mutating`, so no undo step is added or
  merged. No control command was added, removed or renamed and no schema/description
  changed, so the ControlCommandsSnapshot canary does not move
  (`ControlSurfaceReferenceTest` passes in `test-6-greenproof.log`, `EXIT=0`).

## Other findings

- None in this file. `project.diff`'s result schema declares its properties without a
  `required` list, like every other command's result schema in the snapshot (941/941
  empty), so the contract here is "declared properties are always present", which this
  fix restores; adding a `required` list only to this command would move the snapshot
  for no behavioural gain.
