FIXED

# cluster new-p16-192 - NaN parameter ranges produce unreliable MIDI feedback

Finding: `ccValueOf()` in `src/core/RemoteControls.cpp:55` "checks for a nonpositive span but not a
non-finite span or value. `lround()` on NaN or infinity has a domain error and does not provide
reliable feedback" (BUG 11, confidence low, `new:needs_context`).

## Verdict: REAL

The code the finding points at, before the fix (`src/core/RemoteControls.cpp:55-60`):

```cpp
int ccValueOf(const AutomatableModel* model)
{
	const float span = model->maxValue<float>() - model->minValue<float>();
	if (span <= 0.f) { return 0; }
	return std::clamp(static_cast<int>(std::lround((model->value<float>() - model->minValue<float>()) / span * 127.f)), 0, 127);
}
```

`span <= 0.f` is false for a NaN span, because every comparison against a NaN is false, and it is
false for `+inf` too. The value is then normalised to NaN (or inf) and handed to `std::lround`, whose
result for an argument it cannot represent is unspecified (C++ [c.math]), and the `static_cast<int>`
of that `long` is undefined behaviour on top of it.

The condition is reachable from a plugin. `AutomatableModel` stores whatever limits it is handed and
clamps with `std::clamp` (`src/core/AutomatableModel.cpp:637-645`), which returns a NaN unchanged
(both of its comparisons are false), so a plugin-supplied NaN limit, NaN value, or infinite limit
stays in the model. The regression test's first slot, `aNaNLimitAndValueReachTheModel`, asserts that
premise and passes (`logs/test-1.log`, `PASS : ...aNaNLimitAndValueReachTheModel()`).

Measured on this box with the build's own flags (`gcc -O2 -std=gnu++20`, glibc) by a probe that
copies the old function verbatim - source `logs/probe-1-ccprobe.cpp`, output `logs/probe-1.log`,
built as `c++ -O2 -g -std=gnu++20 -o probe-1-ccprobe probe-1-ccprobe.cpp` (`PROBE_EXIT=0`):

| input | old byte | old FE_INVALID |
|---|---|---|
| value 0.5 in 0..1 | 64 | no |
| value NaN, limits 0..1 | 0 | **yes** |
| value +inf, limits 0..1 | 0 | **yes** |
| limits NaN | 0 | **yes** |
| min -inf, max +inf | 0 | **yes** |

`lround(NaN)` = `-9223372036854775808` (`LONG_MIN`) and `int(LONG_MIN)` = `0` by truncation, so on
this platform the byte *happens* to be the intended 0 - produced through undefined behaviour, one
`std::lround` result away from being anything else. That is exactly the "unreliable" the finding
names: the byte is not the product's decision, and the rounding raises a floating-point domain error
(a trap, a sanitiser, or `-ffast-math` changes the outcome).

Caveat, stated rather than hidden: the *byte* for a NaN parameter is therefore already 0 without the
fix, which is why the regression test has two independent observations - the byte (which pins the
behaviour that must stay) and the `FE_INVALID` flag (which is what fails without the fix).

## The fix

`src/core/RemoteControls.cpp:55-72`: the value, both bounds and the span they make must be finite
before normalising and rounding; anything else reports 0, the same "nothing to show" as a negative
span. Nothing allocates, locks, waits or logs (three cached floats, `std::isfinite`, one division and
one multiplication), and no control command is added or changed.

`include/RemoteControls.h:78-82` and `src/core/RemoteControls.cpp:88-90` add
`RemoteControls::ccValueFor(const AutomatableModel*)` under `#ifdef LMMS_TESTING` - the seam the test
needs because the byte leaves through `MidiPort` and an in-process harness has no controller to read
it back from. This is the repo's existing test-seam pattern (`AudioEngine::isChangeInModelHeld()`,
`include/AudioEngine.h:676-683`), compiled only when tests are enabled.

## Regression test

`tests/src/core/RemoteFeedbackRangeTest.cpp` (new, registered in `tests/CMakeLists.txt` and both
scope manifests), one ctest target `RemoteFeedbackRangeTest`:

| path | case | assertion |
|---|---|---|
| normal | 0, 0.25, 0.5, 1.0 in 0..1; 0 and -1 in -1..1; 3 in 2..4 | byte 0/32/64/127/64/0/64, no `FE_INVALID` (the negative control) |
| premise | NaN value; NaN limits; +inf value | `isnan()` in the model; +inf is clamped to max by `fittedValue`, so it reports 127 |
| failure | value NaN; both/min/max NaN; min -inf; max +inf; both infinite | byte 0 **and** no `FE_INVALID` |
| reconfiguration | NaN limits -> `setRange(0,1)` -> `setRange(0,2)` | 0, then 64, then 32: per call, not a latch, and a real span is not rejected |
| exhaustion | not applicable: no loop, queue or allocation; the exhaustive set is every non-finite shape, listed above | |
| audio thread | `ccValueOf` runs on the UI thread only (`sendPage` from `setTarget`/`setPage`/`connect`; `apply` from the drain timer), so no allocation probe is claimed here | |
| platform | `std::isfinite`/`std::clamp`/`std::lround` are C++20; no Qt-6-only API; the `FE_INVALID` measurement is guarded to Linux x86-64 exactly as `tests/src/core/ControlNoteScaleVerbsTest.cpp:794` does, and elsewhere the byte assertions are what runs | |

Deterministic: no wall clock, sleep, thread or order dependence - injected float values, a model, and
the FP-exception flag. The first run without the fix failed on `value NaN` (`logs/test-1.log`), the
filtered run after the fix passed.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-192.r1/logs`.

RED (seam and test, product code unfixed):

```
cmake --build build --target RemoteFeedbackRangeTest -j4 > logs/build-5.log 2>&1   # BUILD_EXIT=0
cd build/tests && ctest -R RemoteFeedbackRangeTest --output-on-failure > logs/test-1.log 2>&1
                                                                                  # CTEST_EXIT=8
```

```
    Start 289: RemoteFeedbackRangeTest
1/1 Test #289: RemoteFeedbackRangeTest ..........***Failed    0.68 sec
FAIL!  : RemoteFeedbackRangeTest::aNonFiniteParameterReportsTheMinimumWithoutADomainError() '!feedback.invalidRaised' returned FALSE. (value NaN)
```

GREEN (fix at the cause):

```
cmake --build build --target zene RemoteFeedbackRangeTest -j4 > logs/build-6.log 2>&1  # BUILD_EXIT=0
cd build/tests && ctest -R RemoteFeedbackRangeTest --output-on-failure > logs/test-3.log 2>&1
                                                                                  # CTEST_EXIT=0
cmake --build build --target DeviceCopyTest DevicePanelTest -j4 > logs/build-8.log 2>&1 # BUILD_EXIT=0
cd build/tests && ctest -R "DeviceCopyTest|DevicePanelTest|RemoteFeedbackRangeTest" > logs/test-4.log 2>&1
                                                                                  # CTEST_EXIT=0 (3/3)
```

4b, the test catching the bug (the patch is the product fix only; the seam was committed first so the
test still compiles when it is reversed). `fix.patch` was produced from the committed file with the
working tree held at the reverted state:

```
git diff -R -- src/core/RemoteControls.cpp > logs/fix.patch                          # DIFF_EXIT=0
git apply -R logs/fix.patch                                                          # REVERSE_APPLY_EXIT=0
cmake --build build --target RemoteFeedbackRangeTest -j4 > logs/build-9.log 2>&1      # BUILD_EXIT=0
cd build/tests && ctest -R RemoteFeedbackRangeTest --output-on-failure > logs/test-5.log 2>&1
                                                                                  # CTEST_EXIT=8
git apply logs/fix.patch                                                             # FORWARD_APPLY_EXIT=0
cmake --build build --target RemoteFeedbackRangeTest -j4 > logs/build-10.log 2>&1     # BUILD_EXIT=0
cd build/tests && ctest -R RemoteFeedbackRangeTest --output-on-failure > logs/test-6.log 2>&1
                                                                                  # CTEST_EXIT=0
```

`logs/test-5.log`: `FAIL!  : ... '!feedback.invalidRaised' returned FALSE. (value NaN)`.
`logs/test-6.log`: `1/1 Test #289: RemoteFeedbackRangeTest ... Passed`. Both builds recompiled
`src/CMakeFiles/lmmsobjs.dir/core/RemoteControls.cpp.o` and relinked the test, so neither run used a
stale binary. `git status --porcelain` printed nothing afterwards.

Final state (zene rebuilt from the fixed source, the area's tests rerun):

```
cmake --build build --target zene -j4 > logs/build-11.log 2>&1                        # BUILD_EXIT=0
cd build/tests && ctest -R "DeviceCopyTest|DevicePanelTest|RemoteFeedbackRangeTest" > logs/test-7.log 2>&1
                                                                                  # CTEST_EXIT=0 (3/3)
```

Gates:

```
python3 .../qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1          # FEATURE_CHECK_EXIT=0
```

```
PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
     no-tautology / doc-figures / complexity / file-length        RESULT: PASS
```

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`git apply -R logs/fix.patch` (REVERSE_APPLY_EXIT=0) then rebuild and run: `CTEST_EXIT=8`, failure
line quoted above (`logs/test-5.log`). `git apply logs/fix.patch` (FORWARD_APPLY_EXIT=0), rebuild and
run: `CTEST_EXIT=0` (`logs/test-6.log`). The first run before the fix was written is the same failure
(`logs/test-1.log`, `CTEST_EXIT=8`).

**ASK: the test is deterministic - no wall-clock timing, sleeps or races.**
It injects values: four `FloatModel`s with chosen finite/NaN/infinite limits and values, and reads
three things the same thread produced - the byte from `RemoteControls::ccValueFor`, `isnan()` on the
model, and `std::fetestexcept(FE_INVALID)` around the call (cleared before, restored after, as
`ControlNoteScaleVerbsTest.cpp` does). No threads, timers, sleeps or ordering assumptions; the numbers
are the same on every run (the test passed identically in `logs/test-3.log`, `test-4.log`, `test-6.log`
and `test-7.log`).

**ASK: the fix is at the cause and complete; every caller and sibling was checked.**
Cause: the missing finiteness guard before the division and the rounding, `src/core/RemoteControls.cpp:55-72`.
Callers: `ccValueOf` has exactly one, `sendPage()` (`src/core/RemoteControls.cpp:187`), which is
unchanged and now always hands `send` a byte in 0..127. Siblings checked: `applyKnob()` is the write
direction (no rounding, unchanged); `MidiController::feedbackByte()`
(`src/core/midi/MidiController.cpp:221`) is the other feedback path, and it cannot see a non-finite
value - its `last` is written only from `incoming = event.controllerValue() / 127` (`:97-101`), a 7-bit
byte, so it is always in 0..1 and the clamp there is belt-and-braces. Nothing else in the tree
normalises a model into a control-change byte.

**ASK: no collateral damage.**
The guard only short-circuits inputs for which the old code produced undefined behaviour. For every
finite model whose value lies inside its finite range - every model the model API can build, because
`fittedValue()` clamps - the arithmetic and the rounding are the same expression as before, and the
negative-control slot pins that (0/32/64/127/64/0/64). No save format, model, command, schema or
`state()` field changed: the diff is `include/RemoteControls.h` (a test-only declaration and a forward
declaration), `src/core/RemoteControls.cpp`, the new test, `tests/CMakeLists.txt` and the two scope
manifests. Saved projects load exactly as before (nothing in `Song`, `AutomatableModel` or the project
loader is touched), and the reconfiguration slot proves the check is not sticky: a parameter that was
non-finite reports normally again once its limits are real, and a legitimate span wider than 1 is not
rejected.

**ASK: if the verdict were ALREADY-FIXED or FALSE-POSITIVE, the code that shows it.**
Not applicable - the verdict is FIXED, and the "before" text of the function is quoted above from the
branch (`src/core/RemoteControls.cpp:55-60` at `3f0657056d`), with the failure it produces in
`logs/test-1.log`.

## Other findings

- `RemoteControls::applyKnob()` (`src/core/RemoteControls.cpp:141-152`) is the write direction of the
  same eight knobs: with NaN limits it computes `lo + (hi - lo) * value / 127` and stores NaN in the
  model. That is a separate behaviour (a knob turn writing a NaN parameter) and outside this finding;
  not changed here.
- `AutomatableModel::fittedValue()` (`src/core/AutomatableModel.cpp:637-645`) accepts NaN limits and a
  NaN value through `std::clamp`. Rejecting them at that layer is a broader decision (it would change
  what a plugin may report) and is not made here.
- Local TSan does not run on this box; the fix adds no shared state, so there is nothing to race.
