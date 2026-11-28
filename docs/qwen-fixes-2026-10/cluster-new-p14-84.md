FIXED

# new-p14-84: DeltaTap returned the pre-delta continuation result

## Verdict: REAL
`src/core/DeltaTap.cpp` (both overloads) captured `more` before subtracting the kept input, then returned it after the
delta was made non-silent. Callers OR the result into "keep processing" (`src/core/EffectChain.cpp:410,444`,
`src/core/RoutingChainNodes.cpp:98`). A gate/mute effect that outputs silence and returns false (Sleep) left an audible
delta (the inverted input) while the tap reported "stop".

## Fix (DeltaTap.cpp only, both overloads; callers untouched)
The pre-subtraction flag is kept as `effectMore`. The existing subtraction loop also tracks `audible |= (delta != 0.f)`.
Returns `effectMore || audible`. No extra allocation, no second call to the effect, tap-off path unchanged.

## Regression test
`tests/src/core/PatcherCommandsTest.cpp`: `theDeltaTapResultMatchesTheDeltaItReturns` with stub `PatcherSilencingEffect`
(silence out, returns false). Covers both overloads:
- tap on, non-silent input: returns true, delta == -input;
- tap off: returns false, output silence (unchanged);
- tap on, bypassed effect (disabled), silent input: delta all zero, returns false.

## Commands (all from the logs folder, EXIT as seen)
- RED  `cmake --build build --target PatcherCommandsTest -j4` (build-1.log) EXIT=0; `cd build/tests && ctest -R PatcherCommandsTest --output-on-failure` (test-1.log) EXIT=8:
  `FAIL! theDeltaTapResultMatchesTheDeltaItReturns() 'gate->deltaTap().process(*gate, bus)' returned FALSE` (PatcherCommandsTest.cpp:829)
- GREEN build (build-2.log) EXIT=0; ctest PatcherCommandsTest (test-2.log) EXIT=0
- 4b: `git diff -- src/core/DeltaTap.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; build (build-3.log) EXIT=0;
  ctest (test-4.log) EXIT=8 (same FAIL!); `git apply logs/fix.patch` EXIT=0; build (build-4.log) EXIT=0; ctest (test-5.log) EXIT=0
- Family `ctest -R 'Patcher|Delta|EffectChain|RoutingChain'` (test-3.log) EXIT=8: only 2 tests matched; PatcherCommandsTest passed,
  PatcherCanvasTest was "Not Run" because its binary was not built (not a failure).

## Gates
`feature_check.py` (gates-1.log) EXIT=1: BLOCKED. Its internal `git -C .../gate-baselines/tree checkout --detach 23cd3568d9...`
is refused by bunny-guard ("not allowed in a Bunny lane"). I did not work around it. Gates are NOT verified by me. By inspection, the changed
functions have CCN <= 10 and no file grew near 500 lines; DeltaTap.cpp is already in fork-sources, the test file already in upstream-modifications.

## Unverified
- The bus overload fails first in the RED run, so the planar overload's assertions were not independently seen red (they pass with the fix).
- Local TSan unavailable; no new shared state, the change is audio-thread-local arithmetic in the existing loop.

## Delegation:
Haiku ran the RED build/test, and the GREEN + revert/reapply build/test sequence; I checked the logs and diff.

## Self-check
- Red/green: with the fix reverted the new test fails (EXIT=8, test-4.log); with it applied it passes (EXIT=0, test-5.log). Commands above.
- Deterministic: fixed constant inputs (0.5, 0.0), a stub effect with fixed output, no clocks, sleeps or threads; the effect's enabled model is set directly.
- Complete: the only producers of the wrong answer were the two `DeltaTap::process` overloads, both changed. Callers `EffectChain.cpp:410,444` and `RoutingChainNodes.cpp:98` OR the result into their continue flag and needed no change. With the tap off, or a block longer than the scratch, the early return is the effect's own result, as before.
- Collateral: no saved data or file format touched (DeltaTap is session state, never saved). The result can only change from false to true when the delta has a non-zero sample; an effect that returns true still returns true. No allocation, lock or log was added on the audio thread.
- Not ALREADY-FIXED/FALSE-POSITIVE; the verdict is FIXED (see the red run).
- Gate: `feature_check.py` could not run in this lane (its internal `git checkout` is refused by bunny-guard), so that submit-check item stays FAIL; see Gates above.
