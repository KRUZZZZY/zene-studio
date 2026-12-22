ALREADY-FIXED

# Cluster 1762: source offset INT_MAX overflows during resolution

## Evidence
- `src/core/TakeLane.cpp:138-145` `addSlipToTick()` adds `tick + slip` in `std::int64_t` and returns false when the result is outside `tick_t` (`std::int32_t`, `include/LmmsTypes.h:35`). The sum is never formed in `int`.
- `canSelect()` (`src/core/TakeLane.cpp:374-377`) calls it with `endTick - 1` and the offset. For the finding's case, `[0,2)` with `INT_MAX`, it checks `1 + INT_MAX`, which is out of range, so `canSelect()` and `selectSegment()` (line 398) return false. The offset is never stored.
- `resolve()` (line ~520-534) only copies `seg.sourceOffset` out and does no arithmetic. The two places that do add the slip, `resolveSource()` (line 543) and `takeAt()` (line 557), use the same checked helper. This also covers slips that come from a loaded project and so bypass `canSelect()`.
- The fix is already on this branch: commit c20f92ea59 ("guard take lane slip tick overflow (cluster new-p8-234)"), an ancestor of HEAD (`git merge-base --is-ancestor c20f92ea59 HEAD` gave exit 0). That commit added the tests below.
- Existing tests in `tests/src/core/TakeLaneTest.cpp`: `canSelectRejectsSlipsOutsideTheTickRange` (the same check at `maxTick == INT_MAX`), `takeAtRejectsOverflowingSlipLoadedFromProject`, `resolveSourceRejectsOverflowingSlipLoadedFromProject`.
- Unverified: I did not run the literal `[0,2)` case. The tests use `[1,2)` with `INT_MAX`, which forms the same sum, `1 + INT_MAX`. I reasoned about it and did not run it.
- Because the bug is not present, no product code was changed. No red/green run was made, since there is no fix to revert.

## Commands (run this session)
- `cmake --build build --target zene TakeLaneTest -j4 > .../logs/build-1.log 2>&1` gave EXIT=0
- `cd build/tests && ctest -R TakeLane --output-on-failure > .../logs/test-1.log 2>&1` gave EXIT=8. `TakeLaneTest` passed. `TakeLaneCompTest`, `TakeLanesPanelTest` and `TakeLaneCompPlaybackTest` were "Not Run" because their executables were not built (only `TakeLaneTest` was requested). This is not a test failure, but those three were not exercised.
- `cd build/tests && ./TakeLaneTest canSelectRejectsSlipsOutsideTheTickRange takeAtRejectsOverflowingSlipLoadedFromProject resolveSourceRejectsOverflowingSlipLoadedFromProject > .../logs/test-2.log 2>&1` gave EXIT=0, and the log reads `Totals: 5 passed, 0 failed`.

Delegation: Haiku ran the build and both test runs and reported the exit codes. I read `test-2.log` myself to confirm.

## Self-check
- Regression test red/green: no product change was made, so there is no revert to run. The existing tests pass on the current code (`test-2.log`, EXIT=0). Their red/green proof is in `docs/qwen-fixes-2026-10/cluster-new-p8-234.md`, which I did not re-run.
- Determinism: all three tests use fixed tick values and a hand-built `takelanes` DOM element. They use no timers, sleeps or threads.
- Complete and consistent: every site that adds a slip to a tick goes through `addSlipToTick` (`src/core/TakeLane.cpp:377, 543, 557`). `resolve()` does no arithmetic.
- No collateral damage: nothing was changed. A loaded overflowing slip is still stored as before, and it is rejected only at resolution time.
- ALREADY-FIXED evidence: `src/core/TakeLane.cpp:138-145` and `:377`, commit c20f92ea59 (ancestor of HEAD).
- Gates: `feature_check.py` could not run. It exited 1 with `bunny-guard: 'git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...' is not allowed in a Bunny lane`, then a CalledProcessError traceback (`logs/gates-1.log`). That is a guard refusing the gate's own baseline checkout, not a code failure. I did not work around it. The gates are unverified; no product files changed, so no new complexity or file-length items are possible.
