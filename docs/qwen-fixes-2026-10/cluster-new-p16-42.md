FIXED

Cluster new-p16-42 - "Project-loaded step counts may index past the steps array"
(`modulationSourceJson`, `src/core/ControlModulationSupport.cpp:202` pre-fix).

## Verdict: REAL (latent invariant gap), with the loading half already clamped

Evidence seen this session, pre-fix:

- `ModulatorSource::steps` is a fixed `std::array<float, MaxSteps>` (MaxSteps 16) with a
  separate `int stepCount` (`include/ModulationLayer.h:158-160`).
- The XML loader derives the count clamped: `source.stepCount =
  min(values.size(), MaxSteps)` (`src/core/ModulationLayer.cpp:173` pre-fix), and argument
  parsing does the same (`src/core/ControlModulationSupport.cpp:298`). So a malformed
  project `<modulator steps="...20 values...">` alone could NOT produce an oversized count
  - that half of the finding was already safe, and the new test pins it.
- But the validation gate every entry point consults - `ModulationLayer::validSource`
  (called by `loadModulator`, `insertModulator`, `modulator.create`, `modulator.rate_set`)
  - checked only rate and phase, never stepCount (`src/core/ModulationLayer.cpp:411-434`
  pre-fix). `addModulator` is precondition-only ("@a source must be valid",
  `include/ModulationLayer.h:202-204`) and `setSource` assigns unchecked
  (`src/core/ModulationLayer.cpp:489-495` pre-fix).
- Four readers trusted the count unbounded:
  `modulationSourceJson` (`src/core/ControlModulationSupport.cpp:202`),
  `saveSource` (`src/core/ModulationLayer.cpp:72`),
  `rateSetInverse` (`src/core/ControlCommandsModulator.cpp:320`), and the audio-thread
  `extraShape` modulo (`src/core/ModulationLayer.cpp:352`, `n % source.stepCount` can land
  at 16..stepCount-1). Any source reaching the layer without one of the two clamping
  producers (a direct field write inside an edit lambda, a future producer, a
  precondition violation) read out of bounds in all four.

## Fix (product files, 3)

- `src/core/ModulationLayer.cpp` `validSource()`: refuse `stepCount < 0` or
  `> ModulatorSource::MaxSteps` with a `'steps' count %1 is outside 0..%2` why. This is
  the cause-level gate: load, create, rate_set and insert all consult it. In-tree
  producers write 0..16 only, so no legitimate caller is newly rejected.
- Bound every reader to the array regardless of how the source arrived:
  `saveSource` and `extraShape` in `src/core/ModulationLayer.cpp`,
  `modulationSourceJson` in `src/core/ControlModulationSupport.cpp`,
  `rateSetInverse` in `src/core/ControlCommandsModulator.cpp`
  (`std::clamp(stepCount, 0, MaxSteps)` / `std::min` under the existing `> 0` guard).
  `outputAt`/`extraShape` gains no allocation, lock or log - a clamp only.
- Formatting only, in the touched `validSource`: the phase why-message collapsed to the
  file's single-line style so the file-length gate stays green (it sat at the 500-line
  limit; my first form took it to 513 gate lines and gates-1/gates-2 show the FAILs).

No control commands added; undo untouched (sources still captured/restored by value);
old projects load identically (loader clamp pinned by the new test).

## Regression test

`ModulationLayerValueTest::anOversizedStepCountCannotIndexPastTheStepsArray`
(`tests/src/core/ModulationLayerValueTest.cpp`), deterministic, no Engine/threads/sleeps.
A Steps source with `stepCount = MaxSteps + 5` must: fail `validSource` (why names
'steps'; negative count too), serialize to exactly MaxSteps values in
`modulationSourceJson` and in `saveSettings`, return steps[1] from
`outputAt(17.5)` (cycle 17 mod clamped 16), while a 20-value project XML still loads
clamped to 16 and a normal 3-step source validates/serializes/plays unchanged.

Test matrix: normal path (3 steps + 20-value XML clamp) covered; failure (oversized +
negative rejected and bounded in JSON, save, outputAt) covered; exhaustion (count at
MaxSteps boundary - JSON/save size asserted at exactly 16) covered; reconfiguration (not
applicable - pure value test, no reconfiguration path); audio thread (outputAt clamp is
branch-only arithmetic, existing `ModulationAudioViewTest` in the family run passes);
platforms (Linux/Qt6 here; code uses only std::clamp/std::min, no new Qt API).

## Commands run (unpiped exit codes, logs in the run log folder)

RED first (test written before the fix):
- `cmake --build build --target ModulationLayerValueTest -j4` EXIT=0 (build-1.log)
- `ctest -R ModulationLayerValueTest --output-on-failure` (from build/tests) EXIT=8 (test-1.log: `!layer.validSource(oversized, &why)` returned FALSE)

GREEN:
- rebuild same target EXIT=0 (build-2.log); same ctest EXIT=0 (test-2.log)

Procedure 4b proof with the final patch (regenerated after the file-length condensation):
- `git diff -- <3 product files> > .../logs/fix.patch` EXIT=0; `git apply -R .../fix.patch` EXIT=0
- rebuild EXIT=0 (build-11.log); ctest EXIT=8 (test-10-red-final.log) - fails without the fix
- `git apply .../fix.patch` EXIT=0; rebuild family + zene EXIT=0 (build-12.log)
- `ctest -R "Modulation|Modulator" --output-on-failure` EXIT=0 (test-11-family-final.log, 8 tests: ModulationLayerValueTest, ModulationLayerTest, ModulationAudioViewTest, ControlModulatorCommandsTest, ModulationLayerProjectRoundTripTest, ModulationRateTest, ModulatorToolsTest, ModulatorPanelTest)

Gates:
- `python3 .../feature_check.py <worktree>` first EXIT=1 (gates-1.log: file-length 513),
  after condensation EXIT=1 (gates-2.log: 505), final EXIT=0 (gates-3.log: all PASS,
  including complexity and file-length)

## Self-check

- Red/green proof: with the product fix reverted (`git apply -R fix.patch`, rebuild) the
  new test FAILS, ctest EXIT=8 (test-10-red-final.log); with it applied (`git apply`,
  rebuild) it PASSES, ctest EXIT=0 (test-11-family-final.log). First RED before any fix
  was likewise EXIT=8 (test-1.log).
- Determinism: pure value test - no Engine, threads, sleeps or wall clock. Injected
  values only: `stepCount = MaxSteps + 5` (and -3), `outputAt` evaluated at the fixed
  time 17.5s at rate 1Hz, steps[0]=1 / steps[1]=-0.5.
- Cause and siblings: cause is the missing stepCount check in `validSource`
  (`ModulationLayer.cpp`); every reader of `stepCount` in `src/core` was enumerated
  (`saveSource`, `extraShape`, `modulationSourceJson`, `rateSetInverse`, plus the two
  already-clamping writers `readSource`/`readExtraSource`) and all four unbounded
  readers are now bounded, so a source that bypasses validation still cannot index
  past `steps[]` anywhere.
- Sibling commands (all reply through the now-bounded `modulationSourceJson`/
  `modulationLayerJson`): `modulator.create` and `modulator.rate_set` consult
  `validSource` (now incl. stepCount) and their arg parser already clamped;
  `modulator.get_state` is read-only over the bounded serializer; `modulator.remove`,
  `modulator.target_set`, `modulator.target_remove`, `modulator.depth_set`,
  `modulator.per_sample_set` never write a source (routes/depth only);
  `modulator.formula_set` and `modulator.trigger_set`
  (`ControlCommandsModulatorTools.cpp:130-162`) copy the existing source and change
  only formula/shape resp. triggerTrack, preserving stepCount;
  `modulator.voice_set` and `modulator.instrument_target_set`
  (`ControlCommandsModulatorVoices.cpp`) likewise preserve the existing source.
  `ModulatorToolsTest`, `ControlModulatorCommandsTest` and `ModulatorPanelTest` all
  pass in the family run (test-11-family-final.log EXIT=0).
- ALREADY-FIXED/FALSE-POSITIVE item: not applicable - verdict is FIXED. (The loading
  half was already clamped at `ModulationLayer.cpp:173` pre-fix; cited above.)
- Registration: no new product file; the three changed product files are fork-NEW and
  already listed in `tests/fork-sources.txt` (ControlCommandsModulator.cpp:1876,
  ControlModulationSupport.cpp:2041, ModulationLayer.cpp:2210); test file already
  registered. Gates fork-sources/all-sources-reproduce PASS (gates-3.log).
- Realtime: only `extraShape` runs on the audio path; change is `std::min` on an int -
  no allocation, lock, wait or log added.
- Undo/commands: no command added or changed; undo capture/restore by value untouched.
- Compatibility: loaders unchanged (already clamped); in-range sources byte-identical;
  family round-trip tests pass (test-11-family-final.log EXIT=0).
- Gates/weakenings: no test, gate or baseline weakened; complexity PASS, file-length
  PASS after condensing only my touched function's formatting (gates-3.log EXIT=0).

## Other findings

- `ModulationLayer::setSource` and `addModulator` still accept any source when called
  directly (precondition-based API); the bounded readers now make that safe for
  stepCount, but rate/phase still rely on callers consulting `validSource`. Not changed
  here - out of scope for this finding.
