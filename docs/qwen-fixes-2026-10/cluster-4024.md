FIXED

# Cluster 4024: subproject cycle check did exponential work

## Verdict evidence (REAL)
Before the fix, `reaches()` in `src/core/ControlCommandsSubprojects.cpp` recursed over every `<subproject>` link
with only a depth limit (`MaxDepth = 8`, used at `containsThisProject`) and no visited set. A chain of files that each
link to the next 4 times was read 4^level times: the red run counted **5461** project-file reads for a 7-file chain.

## Fix
`reaches()` is now breadth first with a `QSet` of canonical paths already read, so each project file is read once
(the first visit is the shallowest, so the `MaxDepth` limit keeps its exact meaning: files read at levels 0..7, targets
matched at levels 1..8, as before). Link reading moved into `liveLinks()` (skips dead links as before). Direct and
indirect cycle refusal is unchanged. Siblings: `reaches` has one caller (`containsThisProject`), used by `sourceOf`
for `project.subproject_add`; `subproject_refresh` does not run the cycle check. No header, command or audio-thread
code touched. Test seam: `controlSubprojectLinkReads()` (a read counter, `std::atomic<int>`, control thread only).

## Regression test
`tests/src/core/ControlBounceRenderTest.cpp`: `cycleCheckReadsEachLinkedProjectOnce` (7-file chain, fan-out 4,
asserts reads <= 7). Counts reads, no timing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4024.r1/logs)
- RED (seam + test, old algorithm): build `cmake --build build -j4 --target zene ControlBounceRenderTest` EXIT=0 (build-red.log);
  `ctest -R ControlBounceRenderTest --output-on-failure` (build/tests) EXIT=8 (test-red.log): `cycleCheckReadsEachLinkedProjectOnce` ... returned FALSE. (5461).
- GREEN: build EXIT=0 (build-green.log); ctest EXIT=0, 1/1 passed (test-green.log).
- 4b: `git diff -- src/core/ControlCommandsSubprojects.cpp > fix.patch` EXIT=0; `git apply -R fix.patch` EXIT=0; build EXIT=0
  (build-revert.log); ctest EXIT=8, 15 passed 1 failed, the same test, (5461) (test-revert.log); `git apply fix.patch` EXIT=0;
  build EXIT=0 (build-reapply.log); ctest EXIT=0 (test-reapply.log).
  The red commit holds the seam and test with the old algorithm, so the revert fails on the assertion, not on a link error.

## Gates
`python3 .../qwen/feature_check.py <worktree>` EXIT=1: not run to completion. The script itself runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the bunny-guard refused it
("not allowed in a Bunny lane (AGENTS.md rules 1, 2, 11, 12)"; gates.log). I did not work around it. The new code
is small (`liveLinks` CCN 4, `reaches` CCN 7 by inspection, unmeasured); the file stays far under 500 lines.
Registration: the product file is already in tests/fork-sources.txt; no new product file added.

## Not verified
Gate table; TSan (not available; the counter is a relaxed atomic touched only on the control thread).

Delegation: Haiku ran the red build/test and the green/revert/reapply build-and-test sequence; I verified the exit codes and logs.

## Self-check
- Fails reverted, passes with fix: revert run ctest EXIT=8 (test-revert.log, count 5461 > 7), reapply EXIT=0 (test-reapply.log); green EXIT=0.
- Deterministic: asserts a read COUNT through the seam `controlSubprojectLinkReads()` on fixture files the test writes; no clocks, sleeps or threads.
- Complete: the only caller of `reaches` is `containsThisProject` (via `sourceOf`, used by `subproject_add`); `subproject_refresh` has no cycle check. Self-link (`samePath`) check is untouched. Existing `subprojectRefusalsAreTypedAndLeaveNothingBehind` (nested loop refusal) passes in the green run.
- No collateral damage: nothing saved or loaded changes; same MaxDepth reach (levels 1..8), dead links still skipped, no new limit that could reject a caller. Revisiting an already-read file cannot find a new target, and BFS reads it at its shallowest level, so the verdict is identical to the recursive search.
- Gates: BLOCKED, see the Gates section (the script's own `git checkout --detach` is refused by bunny-guard); gates.log.
