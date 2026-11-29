ALREADY-FIXED

# cluster review-5d126c685: step-count load erased multi-bar patterns

The finding is real as described, but it was already fixed on this branch by commit
fd5ad97ba0 ("fix(rework 5d126c685): the step-count load capped a multi-bar pattern to one bar"),
an ancestor of HEAD (`git merge-base --is-ancestor fd5ad97ba0 HEAD` -> 0).

## Evidence (file:line)
- src/tracks/MidiClip.cpp:547-549: the load reads `steps` with `toLongLong()` (wide, checked), and accepts
  `[1, INT_MAX / (2 * ticksPerBar())]`. That bound is the largest count whose length arithmetic
  (`m_steps * ticksPerBar()` at MidiClip.cpp:174) and one `cloneSteps` doubling (MidiClip.cpp:630) still fit in
  `int`. Anything else (0, negative, 2147483647, -2147483648) falls back to `stepsPerBar()`.
- Multi-bar counts (256, 1024) survive; the corrupt-input safety check is unchanged.
- Regression tests: tests/src/core/ClipSerialisationTest.cpp:449 `aMultiBarStepCountSurvivesALoad` (256, 1024 survive)
  and :415 `aMalformedStepCountDoesNotSurviveALoad` (oversized / negative / 0 still reset; assertions untouched).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/review-5d126c685.r1/logs)
- GREEN at HEAD: `cmake --build build --target zene ClipSerialisationTest -j4 > build-1.log` EXIT=0;
  `cd build/tests && ctest -R ClipSerialisationTest --output-on-failure > test-1.log` EXIT=0 (10 passed, 0 failed).
- RED (fix reverted): `git show fd5ad97ba0 -- src/tracks/MidiClip.cpp > fix.patch && git apply -R fix.patch` EXIT=0;
  build-2.log EXIT=0; ctest test-2.log EXIT=8: `aMultiBarStepCountSurvivesALoad` failed at
  ClipSerialisationTest.cpp(468): Actual (loaded): 16, Expected: 256; 9 passed, 1 failed.
- GREEN again: `git apply fix.patch` EXIT=0; build-3.log EXIT=0; ctest test-3.log EXIT=0.
- Gates: `feature_check.py <worktree>` EXIT=0, RESULT: PASS (gates.log).

## Delegation
Haiku ran the green build+test (build-1/test-1) and the red build+test (build-2/test-2). I did the reading, the
patch revert/reapply, the green rerun (build-3/test-3), the gates and this report.

## Other findings
- `MidiClip::addSteps()` (MidiClip.cpp:622) and `cloneSteps()` (:630) grow `m_steps` without a bound, so a
  pattern can be grown past what the loader now accepts. Reaching int overflow takes about 10^7 bars of
  interactive growth, so it is not practical, but the two paths do not share a limit. Not changed here.

## Self-check
- Red/green: with fd5ad97ba0's MidiClip.cpp change reverted, `ctest -R ClipSerialisationTest` EXIT=8
  (`aMultiBarStepCountSurvivesALoad`: loaded 16, expected 256); with it applied EXIT=0 (test-1.log, test-3.log).
- Deterministic: the test builds an element, sets a literal `steps` attribute (256, 1024) and compares the
  saved attribute after `restoreState`. No clock, sleep, thread or random input.
- Cause and siblings: the only reader of the `steps` attribute is `MidiClip::loadSettings` (MidiClip.cpp:547). The
  length arithmetic at :174 multiplies `m_steps * ticksPerBar()`; the bound INT_MAX/(2*ticksPerBar()) keeps that and
  the `cloneSteps` doubling (:630) inside int. `addSteps` (:622) and `cloneSteps` (:630) are unbounded, listed
  under Other findings; I changed none of them.
- Collateral: loads of 1..bound are verbatim, as before the original cap (any saved multi-bar pattern loads
  exactly). Only 0, negative and over-bound values reset to `stepsPerBar()`, which is the old behaviour for 0.
  No caller legitimately exceeds the bound, since it is the int-overflow limit.
- ALREADY-FIXED evidence: src/tracks/MidiClip.cpp:547-549 and the tests at
  tests/src/core/ClipSerialisationTest.cpp:415 and :449.
