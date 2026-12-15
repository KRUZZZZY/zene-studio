FIXED

# new-p9-567: `simplify()` recursion depth in thinning (round 2)

## Verdict: REAL
- `src/core/AutomationClipTransforms.cpp` (pre-fix 391-409): `simplify()` recursed `simplify(first, at)` then `simplify(at, last)`. Only caller chain:
  `simplifyAtThinningAnchors` -> `AutomationClip::thin()` -> control command `automation.thin` (ControlCommandsAutomationLanes.cpp:194) and the GUI/tests.
- Round 1 stopped at NEEDS-CONTEXT because the flat-run shape is a tail call that `-O2` removes. Round 2 found a shape that is NOT a tail call:
  a zigzag of growing amplitude, value `(-1)^i * i` at tick `i`. For any range `[0, m]` the point farthest from the chord is `m-1` (opposite sign,
  `2(m-1)` away), so every split puts nearly the whole range in the LEFT, non-tail, call: depth is one frame per point on the configured `-O2` build,
  with an ordinary non-negative tolerance (`thin(0.f)`). The finding's claim (depth linear in points) is therefore reachable.

## Fix
`simplify()` now takes ranges from an explicit heap `std::vector` work stack; the farthest-point scan moved to `farthestFromChord()`.
The marks written to `keep` are the same (each range's split is independent of the order ranges are processed). Added a guard `at == from`
(all-NaN distances): the old code would recurse forever there, the loop would spin forever. No limit added, so no caller that legitimately
has many points is rejected; no header, command, or audio-thread code touched; thin() still runs under m_clipMutex exactly as before.

## Regression test
`tests/src/core/AutomationThinTest.cpp`: `thinningAZigzagDoesNotNestOnTheCallStack` (30000 zigzag points, `thin(0.f)` on a `QThread` with a fixed
1 MiB stack; must remove 0 points, keep all 30000) plus `thinningStillRemovesRedundantPointsOfAFlatRun` (50 flat points -> 2 left, 48 removed).
Deterministic: injected data and a fixed stack size, no timing, sleeps or races.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-567.r2/logs)
- RED, fix reverted (test-red.log): `cmake --build build --target AutomationThinTest -j4 > build-red.log` EXIT=0;
  `cd build/tests && ctest -R AutomationThinTest --output-on-failure > test-red.log` EXIT=8 (SegFault); direct `./AutomationThinTest -v2 > test-red-direct.log` EXIT=139,
  crash inside `thinningAZigzagDoesNotNestOnTheCallStack`.
- GREEN, fix applied: build-green.log EXIT=0; `ctest -R AutomationThinTest` (test-green.log) EXIT=0; direct run (test-green-direct.log) EXIT=0, `Totals: 6 passed, 0 failed`.
- 4b (`fix.patch` = `git diff -- src/core/AutomationClipTransforms.cpp`, `git apply -R`, then `git apply`):
  reverted: build-4b-reverted.log EXIT=0, `ctest -R AutomationThinTest` (test-4b-reverted.log) EXIT=8 SegFault;
  restored: build-4b-restored.log EXIT=0, `ctest -R AutomationThinTest` (test-4b-restored.log) EXIT=0.
- Family: `AutomationLanesTest` (contains the existing thin checks `shapesTransformAndThinning`, `thinningKeepsPointsWhoseTangentsWereLockedByHand`, both PASS)
  has the same 8 FAIL! slots with the fix reverted (test-4b-reverted-lanes.log, 13 passed 8 failed) and with it applied (test-4b-restored-lanes.log, 13 passed 8 failed).
  They assert `!parameter.isEmpty()` / `model != nullptr`; the log shows `The plugin "tripleoscillator" wasn't found` (0 plugins in this environment): pre-existing, unrelated.
  `ctest -R Automation` (test-green-family.log) EXIT=8: AutomationLanesTest plus 18 tests whose binaries are not built in this tree ("Not Run"); not caused by this change.

## Gates
`feature_check.py` could not run: its baseline step `git -C .../gate-baselines/tree checkout --detach 23cd3568d9` is refused by the bunny-guard
("not allowed in a Bunny lane", feature-check.log, EXIT=1). I did not work around the guard. Unverified by the gate: complexity and file-length. By inspection
the new functions are small (`farthestFromChord` CCN 4, `simplify` CCN 5); no new file; `AutomationClipTransforms.cpp` is already in the fork-sources list (gate log from an earlier train: "fork-NEW (allowed)"); the test file was already registered.

## Self-check
- Red/green: test segfaults with the fix reverted (EXIT=8 ctest / 139 direct) and passes with it (EXIT=0), above.
- Deterministic: fixed data and fixed thread stack size; no wall clock.
- Cause and completeness: `simplify` has one caller chain (`simplifyAtThinningAnchors` <- `thin`); `transformRange`, `drawShape` do not recurse. Behaviour of `keep` marks unchanged (flat-run and existing thin tests pass).
- Collateral: no limit added, no save format or command change, no undo/audio-thread change; thin() lock and generateTangents/dataChanged order unchanged.
- ALREADY-FIXED / FALSE-POSITIVE: not claimed.

## Other findings
- `thin()` takes negative or NaN tolerance from `automation.thin` with no clamp (ControlCommandsAutomationLanes.cpp:194).
- `AutomationLanesTest` has 8 environment failures here (missing tripleoscillator plugin).
- `feature_check.py` is refused by the lane guard (baseline checkout), so gates cannot run in this lane.

Delegation: Haiku ran the red, green, and 4b build+test runs (I read their logs/exit codes and the AutomationLanesTest slot list myself).
