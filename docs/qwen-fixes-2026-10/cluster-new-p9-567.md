NEEDS-CONTEXT

# new-p9-567: `simplify()` recursion depth in thinning

## What is true (evidence seen this session)
- `src/core/AutomationClipTransforms.cpp:391-409` (pre-change): `simplify()` recurses twice per split,
  `simplify(first, at)` then `simplify(at, last)`. Called from `simplifyAtThinningAnchors` (:425-435) <- `AutomationClip::thin` (:449).
  The only caller path is `thin()`; `ControlCommandsAutomationLanes.cpp:194` passes the user's `tolerance` unclamped.
- The linear-depth shape is a flat run (all distances tie, `distance > worst` keeps the FIRST index, so `at == first+1`).
  Then `simplify(first, first+1)` returns at once and the deep call is `simplify(first+1, last)`: a **tail call**.
- Standalone copy of the pre-fix function (`logs/tco/simplify_depth.cpp`), 40000 flat points, tolerance -1, `ulimit -s 1024`:
  - `-O0`: `O0 EXIT=139` (SIGSEGV, stack overflow)
  - `-O2`: `survived`, `O2 EXIT=0` (sibling-call elimination turns the tail call into a loop)
- The configured build is `CMAKE_BUILD_TYPE=RelWithDebInfo` (`-O2 -g -DNDEBUG`, build/CMakeCache.txt).
- Non-tail (left-deep) nesting needs the farthest point to sit at `last-1` at every level. With strict `>` ties never do that; by my
  analysis (not machine-checked) a smooth curve only does it with geometric growth of the values, which float range caps at
  roughly a hundred levels. I found no data shape that nests deeply without relying on the tail call.

## Verdict reasoning
The defect is real in source (call-stack depth is O(points) and is only bounded by an optimiser), and real in builds without sibling-call
optimisation (Debug, `-O0`; I did not check MSVC). On the configured `-O2` build it is not reachable.

## Why this is NEEDS-CONTEXT and not FIXED
I wrote the fix (explicit heap work stack, same marks: `logs/fix.patch`) and a regression test (`logs/attempted-test.patch`: 40000-point flat
run, `thin(-1.f)` on a QThread with a 1 MiB stack). RED proof failed:
- `cmake --build build --target AutomationThinTest -j4 > logs/build-red2.log` EXIT=0 (fix reverted, new test present)
- `cd build/tests && ctest -R AutomationThinTest --output-on-failure > logs/test-red2.log` EXIT=0 (**test passed without the fix**)
(An earlier RED, `logs/test-red.log`, used a 256 KiB stack: ctest EXIT=8 only because `QThread::start` returned "Invalid argument", not
because of the bug, so it is not evidence.) A test that passes without the fix is not a regression test, and on `-O2` no deterministic test
can fail against the recursion. Per the rules I did not land an unproven fix or a vacuous test; the worktree has no product change.

## Decision needed
Land the heap-stack hardening anyway (behaviour-identical, protects Debug/other-compiler builds), accepting a test that cannot be RED on the
-O2 train; or add a Debug (`-O0`) test configuration; or close as not-reachable on release builds. `logs/fix.patch` applies cleanly to this branch.
Note: the fix needs a guard for `at == from` (all-NaN distances with tolerance < -1 would otherwise loop forever instead of overflowing).

## Other findings
- `thin()` accepts negative or NaN tolerance (via `automation.thin`, no clamp at ControlCommandsAutomationLanes.cpp:194); negative keeps every point.

Delegation: Haiku ran the two build+ctest runs (red, red2); I checked their exit codes against the logs' files and ran the standalone O0/O2 check myself.

## Self-check
- Regression test red/green: not established. Red run passed without the fix (test-red2.log, ctest EXIT=0), so no test was committed and no fix was landed; see "Why this is NEEDS-CONTEXT".
- Determinism: the attempted test used injected data (40000 flat points, tolerance -1) and a fixed thread stack size, with no timing, sleeps or races. It was dropped because it cannot fail at -O2.
- Cause/completeness: the only caller of `simplify()` is `simplifyAtThinningAnchors` <- `thin()` (AutomationClipTransforms.cpp:425-469); `thin` has the control command and the AutomationLanesTest/AutomationThinTest callers.
- Collateral damage: none, the branch has no product change. The unlanded patch keeps the same `keep` marks and adds no limit.
- ALREADY-FIXED / FALSE-POSITIVE: neither is claimed. The verdict is NEEDS-CONTEXT. The "gates" and "tests added or changed" FAILs in submit_check.py are because I changed no product or test file (logs/submit-check.log).
