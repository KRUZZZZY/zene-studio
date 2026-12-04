ALREADY-FIXED

# Cluster new-p8-121: random timing overflowed before it was clamped

## Decision

The finding (`GrooveTemplate.cpp:421`, `moved + jitter` added in `tick_t` before `clampedTick`) was REAL in
`jitteredTick`, but it is already fixed on this branch.

- Current code, `src/core/GrooveTemplate.cpp:432-436`:
  `const long long offset = std::lround((unit * 2.0 - 1.0) * static_cast<double>(randomTicks));`
  then `const tick_t jittered = clampedTick(static_cast<long long>(moved) + offset);`.
  The sum is in `long long` and is narrowed by `clampedTick` (`GrooveTemplate.cpp:58`). This is the fix the finding asks for.
- Fixing commit: `851cd28cd1` "fix(groove): random jitter wrapped a last-tick note to tick 0 (cluster new-p21-179)". It is in this
  branch's history (`git log -S"static_cast<long long>(moved) + offset" -- src/core/GrooveTemplate.cpp` lists it).
  The earlier report `docs/qwen-fixes-2026-10/cluster-new-p21-179.md` describes it.
- The only caller is `applyGroove` (the `groove.apply` control path), a control-thread path, not the audio thread.
- Regression test already on the branch: `tests/src/core/GrooveTemplateTest.cpp:484`
  `theRandomJitterDoesNotWrapAtTheEndOfTheTimeline` (note at `INT32_MAX`, `randomTicks` 6, fixed seeds 1..64; no clock, no sleeps).

## Proof that the existing test catches the bug and the fix is live

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-121.r1/logs`. No product or test file was changed in this session.
The product part of `851cd28cd1` was saved as `fix.patch` (17 lines), reverted, rebuilt, tested, and reapplied.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build, current HEAD | `cmake --build build --target GrooveTemplateTest -j4` | build-1-green.log | 0 |
| Test, current HEAD | `cd build/tests && ctest -R '^GrooveTemplateTest$' --output-on-failure` | test-1-green.log | 0 |
| Save fix patch | `git diff 851cd28cd1^ 851cd28cd1 -- src/core/GrooveTemplate.cpp > logs/fix.patch` | fix.patch | 0 |
| Revert fix | `git apply -R logs/fix.patch` | | 0 |
| Build, reverted | `cmake --build build --target GrooveTemplateTest -j4` | build-2-revert.log | 0 |
| Test, reverted (must FAIL) | same ctest | test-2-revert-red.log | 8 |
| Reapply fix | `git apply logs/fix.patch` | | 0 |
| Final build | `cmake --build build --target zene GrooveTemplateTest -j4` | build-3-final.log | 0 |
| Final test | same ctest | test-3-final-green.log | 0 |
| Gates | `python3 .../feature_check.py <worktree>` | gate-1.txt | 0 (RESULT: PASS) |

Reverted run, verbatim: `FAIL!  : GrooveTemplateTest::theRandomJitterDoesNotWrapAtTheEndOfTheTimeline() 'moved >= last - randomTicks && moved <= last' returned FALSE. (seed 1 moved the last-tick note to 0)`,
`Totals: 21 passed, 1 failed`. With the fix in place the test passes (EXIT 0). `git status` was clean after reapplying.

## Siblings

`jitteredVolume` (`GrooveTemplate.cpp:441`) works on an int velocity, not a tick. `targetTickFor` and `gridTickFor` already sum in `long long` and clamp
(`GrooveTemplate.cpp:58-78`). The others were checked in the new-p21-179 report. Nothing else changed.

## Self-check

- **Verdict backed by evidence seen this session?** Yes: the code at `GrooveTemplate.cpp:432-436`, and the revert/reapply runs above (EXIT 8, then 0).
- **Regression test fails without the fix and passes with it?** Yes, `theRandomJitterDoesNotWrapAtTheEndOfTheTimeline` (existing; EXIT 8 reverted, EXIT 0 with the fix).
- **Audio thread / undo / commands?** No code changed. The path is the control-thread `groove.apply`; no command was added.
- **Saved data and old projects?** Unchanged; no code was touched.
- **Test deterministic?** Yes: constant `INT32_MAX`, fixed seeds 1..64, no clock or thread.
- **Gates?** PASS (`gate-1.txt`, EXIT 0, 0 changed files).

Delegation: Haiku was unavailable. DeepSeek ran one build/revert/test sequence; its logs were not found on disk, so I reran the whole sequence myself and cite only my logs.
