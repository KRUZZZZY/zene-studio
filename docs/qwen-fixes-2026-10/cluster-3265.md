ALREADY-FIXED

# Cluster 3265: huge finite formula literals become silence

## Evidence

- `src/core/ModulationFormula.cpp:197-205`: `number()` converts the literal to `float` and, when the
  result is not finite (a `double` literal such as `1e100` overflows `float`), fails with
  "a number too large to hold" instead of compiling an infinity into the program. `1e100` therefore
  no longer compiles, so it can no longer evaluate to silence. This is the "reject values that cannot be
  represented before compiling" option the finding itself offers.
- History: the fix is commit `ec3bcae8bf` ("fix(modulation): a huge finite formula literal compiled into
  silence", Luna cluster 3265). `git merge-base --is-ancestor ec3bcae8bf HEAD` returned EXIT=0, so it is on this
  branch.
- Regression test already present: `tests/src/core/ModulatorToolsTest.cpp:160-170`
  (`aLiteralTheEvaluatorCannotHoldIsRefused`): `1e100` and `-1e100` are refused; `3.4e38` and `1e30`
  still compile and evaluate to the clamped 1.0.

## Commands run this session

- `cmake --build build --target ModulatorToolsTest -j4 > logs/build-1.log 2>&1` -> EXIT=0
- `cd build/tests && ctest -R ModulatorToolsTest --output-on-failure > logs/test-1.log 2>&1` -> EXIT=0
  (`1/1 Test #409: ModulatorToolsTest Passed`)

No product code was changed, so there is no red/green revert run. The red-without-fix property was not
re-run here; it rests on the existing test and the commit above (unverified this session).

## Self-check

- Verdict backed by file:line evidence and a passing run of the covering test: yes (above).
- No product change, so no registration, gate or realtime impact.

Delegation: Haiku built `ModulatorToolsTest` and ran it under ctest, reporting both exit codes.

## Gate status (unresolved)

`python3 .../qwen/feature_check.py <worktree>` -> EXIT=1 (log: logs/gates-1.log). It did not produce a PASS/FAIL table:
the script's baseline step runs `git -C .../gate-baselines/tree checkout -q --detach <sha>`, which the session's
bunny-guard refuses ("not allowed in a Bunny lane"), so it crashes with CalledProcessError. This is a harness
conflict, not a defect in the change; I did not work around it. No product file changed in this job, so no new
function, file-length or registration item can have been introduced. `submit_check.py` therefore reports FAIL on
"gates" only (logs/submit-1.log, EXIT=1).

## Self-check

- Regression test fails without the fix / passes with it: not re-run. The fix predates this job (ec3bcae8bf), and I
  changed no product code. With the fix present it passes (test-1.log, EXIT=0).
- Deterministic: yes. `aLiteralTheEvaluatorCannotHoldIsRefused` compiles fixed strings and evaluates at phase 0.0;
  no clock, sleep or thread.
- Cause and siblings: `number()` is the only place a literal becomes a `Constant`. `pi` and `e` (lines 223-224) are
  finite float constants.
- Collateral: only literals above ~3.4e38, which previously evaluated to 0, are now refused. `3.4e38` and `1e30` still
  compile. Saved formulas that held such a literal would now fail to compile; none is expected, because they produced
  silence.
- Evidence: src/core/ModulationFormula.cpp:197-205; tests/src/core/ModulatorToolsTest.cpp:160-170.
