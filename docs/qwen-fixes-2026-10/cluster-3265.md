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
