FIXED

# Cluster new-p20-87-port — Empty step-value tokens shift later steps in project files

## Verdict and evidence

**REAL.** In `src/core/ModulationLayer.cpp:172` (before the fix), `readSource()`
parsed the project-file `steps` attribute with

```cpp
element.attribute(QStringLiteral("steps")).split(QLatin1Char(','), Qt::SkipEmptyParts);
```

`Qt::SkipEmptyParts` dropped empty tokens, so a value such as `0.25,,0.5`
became `{0.25, 0.5}`: every later step shifted one slot earlier. On load that
changed the Steps modulator's output.

Root cause fix (`src/core/ModulationLayer.cpp:166-173`, line numbers after the
change):

- `stepTokens()` now splits with `Qt::KeepEmptyParts`, so an empty token owns
  its slot and reads as `0` through `boundedValue()`.
- An empty or absent `steps` attribute still returns no tokens (`stepCount ==
  0`), preserving the old project-file behaviour.
- The `std::min(..., MaxSteps)` cap is unchanged, so excess tokens are still
  discarded at `ModulatorSource::MaxSteps`.

Sibling paths checked:

- `readSource()` is called only by `loadModulator()` in the same translation
  unit (`src/core/ModulationLayer.cpp:234`), so there is no second XML reader.
- `saveSource()` (`src/core/ModulationLayer.cpp:59-83`) writes the comma-joined
  values and was not changed.
- The control-command path `readExtraSource()`
  (`src/core/ControlModulationSupport.cpp:291-305`) reads a `QJsonArray`, not a
  comma-separated string, so it has no empty-token issue.

No header changed; no audio-thread, undo, command or registration list change
was needed. `src/core/ModulationLayer.cpp` is already registered in
`tests/fork-sources.txt:2256`.

## Regression test

Added `ModulationLayerTest::emptyStepTokensKeepTheirSlots()` in
`tests/src/core/ModulationLayerTest.cpp:869-934`. It covers:

- normal values (`0.25,0.5`);
- middle, leading and trailing empty tokens (`0.25,,0.5`, `,0.5`, `0.5,`);
- present-empty and absent `steps` attributes (still zero steps);
- more tokens than `MaxSteps` with an empty token among them (slot preserved,
  excess capped at `ModulatorSource::MaxSteps`).

## Commands and exit codes

Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-87-port.r2/logs`.

1. RED (test added, product unfixed):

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

2. GREEN (fix applied):

   ```
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `test-2.log`: `100% tests passed out of 1`.

3. Proof the test catches the bug (step 4b):

   ```
   git diff -- src/core/ModulationLayer.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?
   EXIT=0
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-3.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-3.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=8
   git apply .../logs/fix.patch; echo APPLY_EXIT=$?
   APPLY_EXIT=0
   cmake --build build --target ModulationLayerTest -j4 > .../logs/build-4.log 2>&1; echo BUILD_EXIT=$?
   BUILD_EXIT=0
   cd build/tests && ctest -R '^ModulationLayerTest$' --output-on-failure > .../logs/test-4.log 2>&1; echo TEST_EXIT=$?
   TEST_EXIT=0
   ```

   Without the fix `test-3.log` has 28 passed / 1 failed; with the fix
   `test-4.log` passes.

4. Related `ctest -R` family:

   ```
   cmake --build build --target ModulationLayerValueTest ModulationAudioViewTest ModulationLayerProjectRoundTripTest ModulationRateTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?
   EXIT=0
   cd build/tests && ctest -R 'Modulation(LayerValue|LayerProjectRoundTrip|Layer|AudioView|Rate)Test' --output-on-failure > .../logs/test-5.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `test-5.log`: all 5 tests passed (`ModulationLayerValueTest`,
   `ModulationLayerTest`, `ModulationAudioViewTest`,
   `ModulationLayerProjectRoundTripTest`, `ModulationRateTest`).

5. Gates:

   ```
   python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-87-port > .../logs/gate-1.log 2>&1; echo EXIT=$?
   EXIT=0
   ```

   `gate-1.log`: `RESULT: PASS` (all gates PASS; complexity and file-length
   report "no new item in your files").

## Other findings

None.
