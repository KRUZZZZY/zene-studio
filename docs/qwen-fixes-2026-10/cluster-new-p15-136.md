FIXED

Cluster new-p15-136: "Non-finite formula intermediates can be hidden by `min` or `max`"
File: src/core/ModulationFormula.cpp (evaluateFormula)

Verdict: REAL, fixed.

Evidence (this session, read in the worktree):
- include/ModulationFormula.h:47-48 — contract: "a division by zero, a root of a negative
  number or anything not finite reads as 0".
- src/core/ModulationFormula.cpp:58 sqrt zeroes negatives per-operation; :71-72 div/mod do the
  same. The established semantics are per-operation zeroing.
- Before the fix: :73 pow (raw NaN/Inf), :74-75 std::min/std::max, :285/:289 store raw op results
  on the stack with no finite check between operations; the only non-finite-to-zero conversion was
  the final clamp at :292. So min(0.5, (-1)^0.5) returned 0.5 (finite first arg survives a NaN
  second under std::min) while min((-1)^0.5, 0.5)+1 returned 0 — operand-position dependent.
- Sole production caller: src/core/ModulationLayer.cpp:353
  `case ModulationShape::Formula: return evaluateFormula(source.formula, phase, cycles);`

Fix (src/core/ModulationFormula.cpp:43-45 helper, :289/:293 dispatch): after each binary and
unary op at the dispatch site, store `finiteOrZero(result)` (a small helper, so evaluateFormula
stays within the CCN gate) instead of the raw result. This scrubs pow
overflow and NaN, sin/cos-of-Inf inputs, etc., uniformly where produced — matching the div/mod/
sqrt precedent — so no min/max special-casing was needed and intermediates are not clamped
(clamping still happens only on the final value). Allocation-free (isfinite only); the Op enum
and kUnary/kBinary tables are untouched, so no ABI/format change: saved projects store the
formula text and recompile on load.

Regression test (tests/src/core/ModulatorToolsTest.cpp:136-148,
nonFiniteIntermediatesReadAsZeroBeforeMinMax, using the existing value() helper at :56-62):
- min(0.5, (-1)^0.5) == 0  (NaN -> 0, min(0.5,0)); before: 0.5
- max(-0.5, (-1)^0.5) == 0 (NaN -> 0, max(-0.5,0)); before: -0.5
- min((-1)^0.5, 0.5) + 1 == 1 and max((-1)^0.5, -0.5) + 1 == 1 (swapped operands agree);
  before: 0
- min(0.5, 10^400) == 0 (Inf from pow overflow -> 0); before: 0.5
- min(0.5, floor(10^400)) == 0 (unary result also scrubbed)
- 1/(t-t) == 0 (existing precedent still holds)
Note: the report's own example max(0.5, (-1)^0.5) gives 0.5 both before and under
per-operation zeroing (max(0.5,0)=0.5), so it cannot be the regression test; the cases above
discriminate. Deterministic: literal formulas through compileFormula/evaluateFormula, no
clock, sleep or thread.

Commands and EXIT codes (logs in .../runs/new-p15-136.r1/logs/; numbered logs 17-20 are this
session's independent re-verification of the earlier session's committed fix):
- build-1-red.log: cmake --build build --target ModulatorToolsTest -j4 -> EXIT=0
- test-1-red.log: ctest -R ModulatorToolsTest --output-on-failure (from build/tests) -> EXIT=8
  (FAIL! nonFiniteIntermediatesReadAsZeroBeforeMinMax)
- build-2-green.log -> EXIT=0; test-2-green.log -> EXIT=0 (all ModulatorToolsTest pass)
- Step 4b (final helper form): git diff 7c6da9819d -- src/core/ModulationFormula.cpp >
  logs/fix.patch (DIFF_EXIT=0); git apply -R logs/fix.patch -> APPLY_R_EXIT=0; rebuilt
  (build-14-reverted.log EXIT=0); test-13-reverted-red.log -> EXIT=1 (FAIL!
  nonFiniteIntermediates...). Then git apply logs/fix.patch -> APPLY_EXIT=0; rebuilt
  (build-15-restored.log EXIT=0); test-14-restored-green.log -> EXIT=0.
  The test therefore fails without the product change and passes with it.
- This session re-run: build-17-green.log (rebuild with fix) EXIT=0; test-15-green-rerun.log
  ctest -R ModulatorToolsTest (from build/tests) EXIT=0. Then git apply -R logs/fix.patch
  (APPLY_R_EXIT=0; only src/core/ModulationFormula.cpp modified), build-18-reverted.log
  EXIT=0, test-16-reverted-red.log EXIT=8 (test failed on the reverted binary). Then
  git apply logs/fix.patch (APPLY_EXIT=0), build-19-restored.log EXIT=0,
  test-17-restored-green.log EXIT=0, build-20-zene.log (target zene) EXIT=0.
- feature_check.py -> EXIT=0, RESULT: PASS (fork-sources, complexities, file-length all PASS;
  no FAIL lines). Saved in feature-check.log / feature-check-3.log.
- submit_check.py -> see Self-check below.

Realtime/undo: evaluateFormula is audio-thread noexcept code (include/ModulationFormula.h:77);
the change adds only std::isfinite checks — no allocation, lock, log or wait. No control commands
added; undo/serialization untouched (formula text recompiled on load).

## Self-check
- REAL with evidence: contract at include/ModulationFormula.h:47-48 vs evaluator at
  src/core/ModulationFormula.cpp:73-75,285,289,292 (pre-fix lines). This session re-read
  include/ModulationFormula.h:47-48, src/core/ModulationFormula.cpp:271-297 and the sole
  production caller src/core/ModulationLayer.cpp:353 (fff grep for evaluateFormula:
  definition, ModulationLayer.cpp:353, test helper only).
- The regression test FAILS with the product change reverted and PASSES with it:
  this session, `git apply -R logs/fix.patch` -> APPLY_R_EXIT=0, rebuild EXIT=0,
  ctest EXIT=8 (test-16-reverted-red.log); `git apply logs/fix.patch` -> APPLY_EXIT=0,
  rebuild EXIT=0, ctest EXIT=0 (test-17-restored-green.log).
- Deterministic: no wall-clock timing, sleeps or races. The test compiles literal
  formula strings through compileFormula and evaluates them via evaluateFormula with
  fixed phase/cycles arguments (seam: the existing value() helper at
  tests/src/core/ModulatorToolsTest.cpp:56-62); pow NaN/Inf are platform-deterministic
  IEEE results, not races or clocks.
- Fix at the cause, at the single dispatch in evaluateFormula; covers binary and unary results,
  hence min/max, pow, and all siblings. No enum/table reordering.
- No collateral damage: final-only clamp unchanged; existing div-by-zero assertion
  (aFormulaEvaluatesAndRefuses) still passes within the same ctest target (EXIT=0); saved-data
  format unchanged.
- Registration: no new files; tests/src/core/ModulatorToolsTest.cpp and
  src/core/ModulationFormula.cpp were already registered (feature_check fork-sources PASS).
- submit_check.py result: see run output in the session log, and this session's re-run
  (submit-check after the report refresh).
