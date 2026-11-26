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
