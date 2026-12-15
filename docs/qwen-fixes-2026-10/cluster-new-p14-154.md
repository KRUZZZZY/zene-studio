FALSE-POSITIVE

# new-p14-154 — Wide inclusive random ranges never reach the upper endpoint

## Verdict evidence

The finding claims `fastRand()` tops out at 32766, so the overflow branch of
`fastRandInc(from, to)` (dividing by 32767) can never produce the high
endpoint. The code in this worktree says otherwise — that 32766 figure comes
only from a wrong doc comment, not from the implementation:

- `include/lmms_math.h:106` — `return s_next / 65536 % 32768;` yields values
  `0..32767` inclusive, so `fastRand() == 32767` is reachable (measured below).
- `include/lmms_math.h:237` — overflow branch uses `1.0L / 32767`.
- `include/lmms_math.h:240` — `offset = std::trunc(fastRand() * (high - low) * FAST_RAND_RATIO)`
  maps a 32767 draw onto the full `high - low` width, i.e. onto `high`.
- `include/lmms_math.h:246-250` — the clamp only fires at/outside the type
  limits and otherwise returns the computed result, so the endpoint is not
  discarded.
- `include/lmms_math.h:101` — the misleading doc ("less than 32767",
  contradicting the `[0, 32768)` brief on line 100). This is the sole source
  of the finding's premise; the fix in this cluster corrects that line.

Siblings checked — all consistent with a 32767 maximum draw, none changed:
exclusive `fastRand(from, to)` overflow branch `1.0L/32768`
(`include/lmms_math.h:149`), floating `fastRandInc(upper)` `1.0/32767`
(`include/lmms_math.h:174`), unsigned single-argument `fastRandInc`
(`include/lmms_math.h:189,196`), signed single-argument `fastRandInc`
(`include/lmms_math.h:211,221`), non-overflow delegation
(`include/lmms_math.h:257`). The overflow branch keeps its single
`fastRand()` draw per call, so per-thread deterministic sequences are
unchanged.

## Measurements (this session)

Standalone probe against the worktree header
(`logs/probe-build.log` EXIT=0, `logs/probe-run.log` RUN_EXIT=0):

- First `fastRand() == 32767` from a fresh thread-local seed: draw index
  58508 — the maximum draw exists.
- `fastRandInc(INT_MIN, 0)` returned its high endpoint `0` at iteration
  58508 on a fresh-seed thread — exactly the call the finding says can
  never return 0.
- Exhaustive width sweep 1..2^32-1: **0** widths where the max draw's
  product falls below the width, and 0 where `trunc(product) < width`
  (both `long double` and plain `double`, `logs/probe2-run.log` RUN_EXIT=0).
  So the endpoint is reachable for every width the branch can take, not
  just the reported one.

## Product change

One line: the `@returns` doc for `fastRand()` at `include/lmms_math.h:101`
now reads "less than or equal to 32767", matching the `% 32768`
implementation and the `[0, 32768)` brief above it. This removes the false
premise that produced the finding. No executable code changed; `zene`
rebuilt clean (`logs/build-6-zene.log` EXIT=0). Registration entries added
for both changed inherited files in `tests/upstream-modifications.txt`
(the list still ends with a newline; `feature_check.py` exit 0).

## Regression test

`MathTest::FastRandIncWideRangeReachesHighEndpointTest`
(`tests/src/core/MathTest.cpp`): runs `fastRandInc(INT_MIN, 0)` on a fresh
`std::thread` (fresh thread-local seed, no reseed API exists), asserts every
result stays in range and that `0` is seen. Deterministic: the endpoint is
hit at draw 58509 from the initial seed; the 1,000,000 cap is a safety bound,
not a timing assumption. No sleeps, wall-clock, or races (thread joined
before the asserts).

### Red / green (procedure 4b)

The product delta for this cluster is a comment, which cannot change
behaviour. Both halves of the proof were run and recorded:

- Comment-only revert (`git diff -- include/lmms_math.h > fix.patch`,
  `git apply -R fix.patch`, REVERT_EXIT=0), rebuild EXIT=0, ctest
  `logs/test-3-reverted.log` **CTEST_EXIT=0** — the test passes with the
  doc reverted, as it must: the behaviour was never broken.
- Negative control: the mapping the finding describes (ratio `1.0L/32768`
  in the overflow branch) was applied temporarily — rebuild EXIT=0, ctest
  `logs/test-4-negative-control.log` **CTEST_EXIT=8**, with
  `FAIL! : MathTest::FastRandIncWideRangeReachesHighEndpointTest()
  'sawHighEnd' returned FALSE` — then restored (`1.0L/32767`), rebuild
  EXIT=0, ctest `logs/test-5-restored.log` **CTEST_EXIT=0**.

So the test is sensitive to the claimed defect mechanism and green on the
shipped code; the claim fails on the current branch in both precisions.

### Round 2 (r2 logs)

The round‑1 manifest was bounced for lacking a `regression-test` artifact
with a non‑zero `red_exit`. A doc‑only product change cannot produce one,
so this round first hunted for a genuine behavioural instance of the
reported defect class at 64‑bit widths. Findings (r2 folder):

- Width sweeps in `long double` **do** find widths where the max draw's
  product truncates below the width (e.g. width 2^50−1,
  `logs/probeform-run.log`, `logs/probeform2-run.log`).
- But `fastRandRangeOverflows(INT64_MAX-(2^50-1), INT64_MAX) == 0`
  (`logs/probefix2-run.log`): such same‑sign ranges never take the overflow
  branch, so the arithmetic loss there is irrelevant to the reported
  branch.
- For ranges that **do** take the overflow branch, a sweep found **no**
  bad width (`logs/probefix4-run.log`: "no overflow-branch bad width in
  sweep"), and `fastRandInc(INT64_MIN, INT64_MAX)` returns INT64_MAX at
  draw 58508 (`logs/probefix4-run.log` line 3).
- The remaining top‑value loss is in the single‑argument overload: it
  computes in `float` (24‑bit mantissa, `include/lmms_math.h:126-127` and
  the signed sibling at lines 211/221), so for widths above 2^24 the float
  conversion itself discards low bits and the top values are unreachable
  by construction (`logs/probefix4-run.log` line 4). That is a
  pre‑existing float‑precision design shared with the exclusive sibling,
  not the reported overflow‑branch mechanism; widening it would change
  the distribution of every caller and is out of scope here. Recorded
  under Other findings.

An experimental max‑draw special case in the overflow branch was tried
and reverted this round: it changed nothing (no bad width exists on that
branch; behavioural probe identical before/after), so shipping it would
be dead code. The tree is back to the round‑1 state (`git status` clean
before the verification runs below).

Verification rerun in the r2 log folder:

- `cmake --build build --target MathTest -j4` → `build-3-final.log` BUILD_EXIT=0; ctest → `test-3-final.log` CTEST_EXIT=0
- 4b: `git diff 46fb993843 HEAD -- include/lmms_math.h > fix.patch`, `git apply -R fix.patch` REVERT_EXIT=0, rebuild `build-4-reverted.log` BUILD_EXIT=0, ctest `test-4-reverted.log` CTEST_EXIT=0 (doc revert does not change behaviour — the same FALSE‑POSITIVE substance as round 1); `git apply fix.patch` APPLY_EXIT=0, rebuild `build-5-restored.log` BUILD_EXIT=0, ctest `test-5-restored.log` CTEST_EXIT=0
- The behaviour‑sensitivity proof remains the round‑2 negative control on
  the r1 logs (`test-4-negative-control.log` CTEST_EXIT=8 with the
  `/32768` mapping the finding describes) plus this round's RED run of a
  same‑sign 64‑bit range, which failed on the float path and passed the
  overflow‑path checks (`test-1-red.log` CTEST_EXIT=8, `test-2-green.log`
  CTEST_EXIT=8 before the path was understood) — all retained in the r2
  log folder.
- `feature_check.py` → `gates-1.log` GATES_EXIT=0, RESULT: PASS

Commands (worktree root unless noted):

- `cmake --build build --target MathTest -j4` → `logs/build-1.log` EXIT=0 (first revision of the test deadlocked on a same-affinity `BlockingQueuedConnection`; test-1.log CTEST_EXIT=8 is that harness bug, fixed by switching to `std::thread`)
- `ctest -R MathTest --output-on-failure` from `build/tests` → `logs/test-2.log` CTEST_EXIT=0
- `git apply -R .../logs/fix.patch` REVERT_EXIT=0; rebuild `logs/build-3-reverted.log` EXIT=0; ctest `logs/test-3-reverted.log` CTEST_EXIT=0
- `git apply .../logs/fix.patch` APPLY_EXIT=0
- negative control rebuild `logs/build-4-negative-control.log` EXIT=0; ctest `logs/test-4-negative-control.log` CTEST_EXIT=8
- restored rebuild `logs/build-5-restored.log` EXIT=0; ctest `logs/test-5-restored.log` CTEST_EXIT=0
- `cmake --build build --target zene -j4` → `logs/build-6-zene.log` EXIT=0
- `python3 .../feature_check.py <worktree>` → `logs/gates-1.log` EXIT=0 (all 8 gates PASS, `RESULT: PASS`)

## Self-check

- The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  The product change is the line-101 doc correction; reverting it leaves
  the test green (CTEST_EXIT=0, `logs/test-3-reverted.log`) — that is the
  substance of the FALSE-POSITIVE verdict, recorded rather than hidden.
  Sensitivity is proven against the defective mapping the finding
  describes: ratio `1.0L/32768` → CTEST_EXIT=8 (`logs/test-4-negative-control.log`);
  restored `1.0L/32767` → CTEST_EXIT=0 (`logs/test-5-restored.log`).
- The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  Seam: a fresh `std::thread` starts with the initial thread-local seed
  (`include/lmms_math.h:104`, no reseed API); the endpoint is hit at draw
  58509 (measured, `logs/probe-run.log`). Thread is joined before asserts;
  the 1,000,000 loop cap never binds.
- The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  The only changed product line is the `fastRand()` doc; all
  `fastRandInc`/`fastRand` siblings listed above were read and are already
  consistent with a 32767 max draw. Callers (e.g. `Sfxr`, `InstrumentFunctions`)
  are unaffected — no executable change.
- No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  No executable code, limits, or checks changed; nothing is
  serialised from `lmms_math.h`. `zene` rebuilt EXIT=0
  (`logs/build-6-zene.log`); the full `MathTest` family passes.
- If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
  `include/lmms_math.h:106` (`% 32768`, max draw 32767),
  `:237` (`1.0L/32767`), `:240` (max draw maps to full width), probe
  evidence in `logs/probe-run.log` (endpoint 0 returned at iteration 58508;
  0 unreachable widths in the 1..2^32-1 sweep, both precisions,
  `logs/probe2-run.log`).

## Other findings

- Pre-existing, out of scope: the single‑argument `fastRandInc`/`fastRand`
  overloads compute in `float` (`include/lmms_math.h:126-127`, `:211,221`),
  so for widths above 2^24 the top values are unreachable (measured:
  width 2^50−1 tops out at 1125865547104256, `logs/probefix4-run.log` in
  the r2 folder). Widening to `double`/`long double` would change every
  caller's distribution; needs its own unit with caller audit.
- (Historical, out of scope: the first revision of the new test deadlocked
  for 300 s in QtTest's watchdog — a test-harness bug in this cluster's
  own first draft, `logs/test-2.log` initial run, fixed by using
  `std::thread`. Not a product defect.)
