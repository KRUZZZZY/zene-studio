FIXED

Cluster new-p15-52-port: "Some delay primitives still cast non-finite delay values to integers".

Three of the four delay templates in `include/Delay.h` passed a delay straight to
`detail::splitDelay()`, which cast `std::floor(delay)` to `int` with no validation
(`include/Delay.h:48` before the change). `static_cast<int>` of NaN, ±infinity or a value
past `INT_MAX` is undefined behaviour. `CombFeedback::setDelay()` had been guarded by
cluster new-p10-105; `CombFeedfwd`, `CombFeedbackDualtap` and `AllpassDelay` had not. The
shared splitter now refuses a delay that is not a finite, int-sized frame count, and all
four setters guard with the same predicate before they touch a stored tap, so a refused
delay leaves the previous delay in effect. `CombFeedbackDualtap::setDelays()` validates
both taps before it applies either.

## Verdict evidence (REAL)

| Location, before the fix | What it showed |
| --- | --- |
| `include/Delay.h:44-50` | `detail::splitDelay()` computed `whole = static_cast<int>( wholeFrames )` from `std::floor(d)`. `d` is the raw delay for every value `>= 1.0`, so NaN, `+inf` and `INT_MAX + 1` reached the cast; `-inf` and other negatives were clamped to 1.0 first. |
| `include/Delay.h:120-128` | `CombFeedback::setDelay()` was already guarded (`!std::isfinite \|\| delay < 0.0 \|\| delay > INT_MAX`, cluster new-p10-105, commit `dc756a5340`). |
| `include/Delay.h:198-201` | `CombFeedfwd::setDelay()` called `detail::splitDelay( delay, m_delay, m_fraction )` with no check. |
| `include/Delay.h:273-277` | `CombFeedbackDualtap::setDelays()` called `splitDelay` twice with no check, so a bad second delay also left the pair half-applied. |
| `include/Delay.h:353-356` | `AllpassDelay::setDelay()` called `detail::splitDelay` with no check. |

"Primitives" is the four templates in `include/Delay.h`; the plugin-local delay lines were
checked and are already safe, so they are not part of this fix:

- `plugins/Delay/StereoDelay`: the constructor sizes the ring in 64 bits and refuses a
  product that is not a positive `int` (`StereoDelay.cpp:42-44`), `setSampleRate()` refuses
  `sampleRate <= 0` and `>= 2^31` frames before the cast (`:99-120`), and `setLength()`
  rejects NaN by comparison (`StereoDelay.h:40-46`), so `tick()`'s casts only ever see a
  clamped finite value.
- `plugins/Delay/Lfo.h:46` refuses a non-finite frequency.
- `plugins/Flanger/MonoDelay::setLength()` (`MonoDelay.h:46-52`) rejects NaN by comparison,
  so `tick()`'s `static_cast<int>(m_length)` (`MonoDelay.cpp:80`) cannot see one.

## Fix

- `include/Delay.h:40-46` adds `detail::isRepresentableDelay(double)`: finite and
  `<= INT_MAX`.
- `include/Delay.h:52-58` makes `splitDelay()` return without touching its outputs for a
  value it cannot cast.
- `include/Delay.h:133-142` (`CombFeedback`), `:212-220` (`CombFeedfwd`), `:292-303`
  (`CombFeedbackDualtap`) and `:379-387` (`AllpassDelay`) guard every setter; the dual-tap
  setter refuses the pair before either tap moves.
- `CombFeedback` keeps its pre-existing extra refusal of negative delays (same rejection
  set as before, now expressed with the shared predicate). The other three keep the
  documented "minimum of one frame" clamp for negatives (`include/Delay.h:80`); only
  values that cannot be cast are refused, so no caller that legitimately passes a negative
  or fractional delay changes behaviour.
- No new allocation, lock, logging or I/O: the added work is two double comparisons in an
  inline setter, run from control and constructor paths, never from `update()`.
- `tests/upstream-modifications.txt` records the inherited-header change.

## Regression test

`DeviceDspTest::nonFiniteDelaysAreRefusedByEveryDelayPrimitive`
(`tests/src/core/DeviceDspTestParts1.h:162-181`; helpers at
`tests/src/core/DeviceDspTest.cpp:351-429` and the slot at `:480-482`; both files were already
registered in `tests/fork-sources.txt`).

The test matrix it covers:

| Path | Assertion |
| --- | --- |
| shared splitter, failure | NaN, `+inf`, `-inf` and `INT_MAX + 1` leave `whole`/`frac` at their previous values (`splitterRefusesUnrepresentableDelays`). |
| shared splitter, boundary | `INT_MAX` is still accepted (the check does not reject a representable delay). |
| each primitive, normal | a one-frame delay answers the impulse on frame 1 only (1.0 left, 10.0 right; 2.0/20.0 for the two taps). |
| each primitive, failure | the same four values leave that previous one-frame tap in effect (four `QVERIFY2` in the test body). |
| dual tap, failure | either tap refused leaves both previous taps (2.0 left, 20.0 right). |
| reconfiguration | `setMaxDelay` keeps cursors in range - existing `stereoDelayPrimitivesAdvanceOneCursorPerChannel`. |

The anchor (`splitterRefusesUnrepresentableDelays`) runs first on purpose: without the fix
`whole` becomes `INT_MIN`, the assertion fails deterministically and the pre-fix out-of-bounds
`update()` in the later checks is never executed. All inputs are injected constants; there is
no sleep, no wall clock and no thread.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-52-port.r2/logs`.

| Step | Command | EXIT / result |
| --- | --- | --- |
| RED build | `cmake --build build --target DeviceDspTest -j4 > <logs>/build-1-red.log 2>&1; echo EXIT=$?` | `0` (`build-1-red.log`) |
| RED run | `cd build/tests && ctest -R '^DeviceDspTest$' --output-on-failure > <logs>/test-1-red.log 2>&1; echo EXIT=$?` | `8`; `FAIL! : DeviceDspTest::nonFiniteDelaysAreRefusedByEveryDelayPrimitive() 'splitterRefusesUnrepresentableDelays()' returned FALSE` at `DeviceDspTestParts1.h(164)` |
| GREEN build | `cmake --build build --target zene DeviceDspTest AudioResamplerRatioTest -j4 > <logs>/build-2-green.log 2>&1; echo EXIT=$?` | `0` |
| GREEN run | `cd build/tests && ctest -R '^(DeviceDspTest\|AudioResamplerRatioTest)$' --output-on-failure > <logs>/test-2-green.log 2>&1; echo EXIT=$?` | `0`; `100% tests passed out of 2` |
| GREEN, focused | `cd build/tests && ./DeviceDspTest nonFiniteDelaysAreRefusedByEveryDelayPrimitive rejectedCombFeedbackDelaysPreserveThePreviousDelay delayLineTemplatesInstantiate stereoDelayPrimitivesAdvanceOneCursorPerChannel > <logs>/test-3-green-focused.log 2>&1; echo EXIT=$?` | `0`; `PASS : DeviceDspTest::nonFiniteDelaysAreRefusedByEveryDelayPrimitive()`, `Totals: 6 passed, 0 failed` |
| 4b patch + reverse | `git diff -- include/Delay.h > <logs>/fix.patch; echo DIFF_EXIT=$?; git apply -R <logs>/fix.patch; echo APPLY_REVERSE_EXIT=$?` | `DIFF_EXIT=0`, `APPLY_REVERSE_EXIT=0` (`step4b-reverse.log`) |
| 4b reversed build | `cmake --build build --target DeviceDspTest -j4 > <logs>/build-3-reversed.log 2>&1; echo EXIT=$?` | `0` |
| 4b reversed run | `cd build/tests && ctest -R '^DeviceDspTest$' --output-on-failure > <logs>/test-4-reversed-red.log 2>&1; echo EXIT=$?` | `8`; the same `FAIL!` at `DeviceDspTestParts1.h(164)` |
| 4b restore | `git apply <logs>/fix.patch; echo APPLY_EXIT=$?` | `APPLY_EXIT=0` (`step4b-restore.log`) |
| 4b restored build | `cmake --build build --target zene DeviceDspTest AudioResamplerRatioTest -j4 > <logs>/build-4-restored.log 2>&1; echo EXIT=$?` | `0` |
| 4b restored run | `cd build/tests && ctest -R '^(DeviceDspTest\|AudioResamplerRatioTest)$' --output-on-failure > <logs>/test-5-restored-green.log 2>&1; echo EXIT=$?` | `0`; `100% tests passed out of 2` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-1.log 2>&1; echo EXIT=$?` | `0`; every row `PASS`, `RESULT: PASS` |
| Final run (commit `046985c0d6`) | `cmake --build build --target zene DeviceDspTest AudioResamplerRatioTest -j4; echo BUILD_EXIT=$?; cd build/tests && ctest -R '^(DeviceDspTest\|AudioResamplerRatioTest)$' --output-on-failure; echo TEST_EXIT=$?` (log `<logs>/test-6-final-at-head.log`) | `BUILD_EXIT=0`, `TEST_EXIT=0`; `100% tests passed out of 2` |
| Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-52-port > <logs>/submit-2.log 2>&1; echo EXIT=$?` | `0`; `RESULT: PASS - submit` |

The commits that follow `046985c0d6` change only this report, so the product and test files
the final run used are the ones on the branch tip.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   `include/Delay.h` with `git apply -R <logs>/fix.patch` (`APPLY_REVERSE_EXIT=0`), rebuilt
   (`build-3-reversed.log` EXIT `0`), ran `ctest -R '^DeviceDspTest$'` → EXIT `8`, the new test
   failing at `DeviceDspTestParts1.h(164)` (`test-4-reversed-red.log`). Restored with
   `git apply <logs>/fix.patch` (`APPLY_EXIT=0`), rebuilt (`build-4-restored.log` EXIT `0`),
   reran → EXIT `0`, `nonFiniteDelaysAreRefusedByEveryDelayPrimitive` PASS
   (`test-3-green-focused.log`, `test-5-restored-green.log`).
2. **Deterministic.** Every input is an injected constant (`NaN`, `±infinity`, `INT_MAX + 1`,
   `INT_MAX`, and fixed 1.0/2.0 delays) fed through the public setters; the oracle is the
   impulse answer of a gain-free delay line over eight fixed frames. No sleep, no wall clock,
   no thread, no ordering dependency. There is no skip in the new test.
3. **Cause and complete.** The unchecked cast was `detail::splitDelay()`'s only conversion site;
   it is now guarded, and so are all four callers that can reach it with a user-supplied value
   (`include/Delay.h:133`, `:212`, `:292`, `:379`). The dual-tap pair is validated before either
   tap is written, so no half-applied pair is possible. Every caller in the tree was checked:
   `tests/src/core/DeviceDspTest.cpp` and `tests/src/core/AudioResamplerRatioTest.cpp` (both
   pass); no product source includes `include/Delay.h`.
4. **No collateral damage.** The only behaviour that changes is for delays that used to reach
   the cast as NaN, ±infinity or `> INT_MAX` (undefined behaviour before). `CombFeedback`'s
   rejection set is unchanged (non-finite, negative, `> INT_MAX`), verified by the existing
   `rejectedCombFeedbackDelaysPreserveThePreviousDelay` (PASS) and the new boundary case that
   keeps `INT_MAX` accepted. Negative and fractional delays on the other three primitives keep
   the documented one-frame clamp. Round-trips, projects and saved data are untouched: no
   serialization, model, command, undo or save code is in the diff.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not claimed; the verdict is FIXED with the
   file:line table above.

The ASK list from `submit_check.py` also has no sibling-command item: the diff touches no
`ControlCommands*` / `ControlReversibilityTable` file, so no command family is involved.

## Other findings

- `plugins/Delay/DelayEffect.cpp:128` casts an automatable delay length to `int` before
  `StereoDelay::setLength()`:
  `m_currentLength = static_cast<int>(*lengthPtr * Engine::audioEngine()->outputSampleRate());`.
  A non-finite model value (for example from a hand-edited project file) is undefined
  behaviour there. It is not a delay primitive and fixing it changes the audio path's
  truncation, so it is reported, not changed here.
