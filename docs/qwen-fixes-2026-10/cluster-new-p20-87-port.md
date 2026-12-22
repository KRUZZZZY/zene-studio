FIXED

# Cluster new-p20-87-port — Empty step-value tokens shift later steps in project files

## Verdict and evidence

**REAL.** Before the fix, `src/core/ModulationLayer.cpp:172` parsed the
project-file `steps` attribute with

```cpp
element.attribute(QStringLiteral("steps")).split(QLatin1Char(','), Qt::SkipEmptyParts);
```

`Qt::SkipEmptyParts` dropped empty tokens, so `0.25,,0.5` became
`{0.25, 0.5}`: every later step shifted one slot earlier and the Steps
modulator played a different sequence.

Fix at the cause (`src/core/ModulationLayer.cpp:172-174`):

```cpp
// Empty tokens keep their slot (read as 0 through boundedValue); an empty attribute still means no steps.
const QString stepsText = element.attribute(QStringLiteral("steps"));
const QStringList values = stepsText.isEmpty() ? QStringList{} : stepsText.split(QLatin1Char(','), Qt::KeepEmptyParts);
```

- Empty tokens now keep their slot and read as `0` through `boundedValue()`.
- An empty or absent `steps` attribute still yields no tokens (`stepCount ==
  0`), so old saved empty-step projects load exactly as before.
- The `std::min(..., ModulatorSource::MaxSteps)` cap is unchanged.

Sibling paths checked:

- `readSource()` (`src/core/ModulationLayer.cpp:166-178`) has one caller:
  `loadModulator()` (`src/core/ModulationLayer.cpp:234-236`).
- `saveSource()` (`src/core/ModulationLayer.cpp:59-83`) emits the comma-joined
  values and was not changed.
- The control-command path `readExtraSource()`
  (`src/core/ControlModulationSupport.cpp:291-305`) reads a `QJsonArray`, not
  comma-separated text, so it has no empty-token issue.
- No header changed; no audio-thread, undo, command or registration-list change
  was needed. `src/core/ModulationLayer.cpp` is already registered in
  `tests/fork-sources.txt:2256`, and `tests/src/core/ModulationLayerTest.cpp`
  is already in the test registration.

## Regression test

Added `ModulationLayerTest::emptyStepTokensKeepTheirSlots()` in
`tests/src/core/ModulationLayerTest.cpp:869-934`. It covers:

- normal values (`0.25,0.5`);
- middle, leading and trailing empty tokens (`0.25,,0.5`, `,0.5`, `0.5,`);
- present-empty and absent `steps` attributes (still zero steps);
- more tokens than `MaxSteps` with an empty token among them (slot preserved,
  excess capped at `ModulatorSource::MaxSteps`).

The test is deterministic: it synchronously builds a QDomElement and calls
`ModulationLayer::loadSettings()` with fixed strings; no timing, sleeps,
threads or external state are involved.

## Commands and exit codes

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-87-port.r2/logs`.

1. Initial RED (regression test added, product unfixed):

   ```
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?
   EXIT=8
   ```

   `test-1.log`:

   ```
   FAIL!  : ModulationLayerTest::emptyStepTokensKeepTheirSlots() 'source.stepCount == one.expected.size()' returned FALSE. (steps '0.25,,0.5' loaded 2 steps, expected 3)
   Totals: 28 passed, 1 failed, 0 skipped, 0 blacklisted
   ```

2. GREEN after the fix:

   ```
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   The fix was later simplified inline (same behaviour) to satisfy the
   file-length gate; after that edit:

   ```
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-6.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-6.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=0
   ```

3. Proof the final test and fix catch the bug (step 4b; the fix was already
   committed, so the patch is the product diff against base `5c7b1d510f`):

   ```
   git diff 5c7b1d510f -- src/core/ModulationLayer.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?
   EXIT=0
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-7.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-7.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=8
   git apply .../logs/fix.patch; echo APPLY_EXIT=$?
   APPLY_EXIT=0
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-8.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-8.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=0
   ```

   Without the product change `test-7.log` is `0% tests passed, 1 tests
   failed out of 1`; with it `test-8.log` is `100% tests passed out of 1`.

4. Related `ctest -R` family on the final code:

   ```
   cmake --build build --target ModulationLayerValueTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > .../logs/build-9.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R 'Modulation(LayerValue|LayerProjectRoundTrip|Layer|AudioView|Rate)Test' --output-on-failure > .../logs/test-9.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=0
   ```

   `test-9.log`: all 5 tests passed (`ModulationLayerValueTest`,
   `ModulationLayerTest`, `ModulationAudioViewTest`,
   `ModulationLayerProjectRoundTripTest`, `ModulationRateTest`).

5. Gates:

   ```
   python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-87-port > .../logs/gate-3.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `gate-3.log`: `RESULT: PASS`, every row PASS (complexity and file-length
   report "no new item in your files").

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** `test-7.log` (fix reverted via `git apply -R`,
  build-7 exit 0) exited 8 with `0% tests passed, 1 tests failed out of 1`;
  `test-8.log` (fix restored via `git apply`, build-8 exit 0) exited 0 with
  `100% tests passed out of 1`. `test-1.log` also failed on the same assertion
  before the fix was written.
- **The test is deterministic.** `emptyStepTokensKeepTheirSlots()` builds
  `QDomDocument` elements from fixed string literals and calls
  `ModulationLayer::loadSettings()` synchronously; there is no wall-clock
  time, sleep, timer, thread or random input.
- **The fix is at the cause and complete.** `readSource()` at
  `src/core/ModulationLayer.cpp:166-178` now keeps empty tokens; its only
  caller `loadModulator()` (`:234-236`) is unchanged and consistent;
  `saveSource()` (`:59-83`) is the writer and unchanged; the control path
  `readExtraSource()` (`src/core/ControlModulationSupport.cpp:291-305`) uses a
  JSON array, not token text, so it is unaffected.
- **No collateral damage.** Absent and empty `steps` attributes still produce
  `stepCount == 0`; the existing malformed-value case `"bad,0.5"` still loads
  two steps (`0, 0.5`) and is covered by
  `ModulationLayerTest::aMalformedAttackIsRefused`; the `MaxSteps` cap is
  unchanged and covered by the overflow case in the new test. All five
  modulation-family tests and all gates pass.
- **ALREADY-FIXED / FALSE-POSITIVE code evidence.** Not applicable: the
  verdict is FIXED.

## Other findings

None.
