FIXED

# cluster new-p12-147: mutable publisher accessors bypass publication

## Verdict: REAL
`include/ModulationLayer.h` (`ModulationLayerPublisher`) exposed non-const `layer()` and `runtime()`
next to `edit()`. A write through them (`publisher.layer().clear()`) skips the republish that `edit()`
performs (`publishView`, `m_view` swap, `m_hasLayer.store(m_layer.shouldPersist())`, `publishTriggers`),
so `hasLayer()` and `snapshot()` keep describing the old layer. `edit()` is at
`include/ModulationLayer.h` ~L378-395; the mutable accessors were at ~L399/401 (now removed).

## Fix
Removed the two non-const overloads; only `const ModulationLayer& layer() const` and
`const ModulationRuntime& runtime() const` remain. Every mutation must go through `edit()`.
Callers checked (all of them only read, so nothing changes at runtime; they just bind `const`):
- `src/core/ControlCommandsModulator.cpp` (3 handlers) and `src/core/ControlCommandsModulatorRoutes.cpp`
  (4 handlers): `ModulationLayer&` -> `const ModulationLayer&`. Their mutations already use
  `editModulationLayer(...)`.
- `src/core/SongSections.cpp:79-81` (save, const methods), `src/core/Song.cpp:1262`
  (`restoreModulationBases(const ModulationRuntime&)`), `ControlModulationSupport.cpp:285`: already const-compatible.
- Tests: `ControlModulatorCommandsTest.cpp:65` and `ModulationLayerProjectRoundTripTest.cpp:77` helpers now
  return `const ModulationLayer&` (read-only use; compile proved no test mutated through them).
No audio-thread code, no new commands, no save-format change.

## Regression test
`ModulationAudioViewTest::publisherAccessorsAreReadOnlyOutsideEdit`
(`tests/src/core/ModulationAudioViewTest.cpp`): asserts the type returned by `layer()`/`runtime()` on a
non-const publisher is const. Deterministic (type check, no timing).

## Evidence (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-147.r1/logs)
- RED (without fix, test only): `cmake --build build --target ModulationAudioViewTest -j4` EXIT=0
  (red-build.log); `cd build/tests && ctest -R ModulationAudioView --output-on-failure` EXIT=8
  (red-test.log): `FAIL! ModulationAudioViewTest::publisherAccessorsAreReadOnlyOutsideEdit ... (layer() on a non-const publisher hands out a mutable layer that bypasses edit())`, 16 passed 1 failed.
- 4b revert: `git diff -- include src > logs/fix.patch`; `git apply -R logs/fix.patch` EXIT=0;
  build ModulationAudioViewTest EXIT=0 (red2-build.log); `ctest -R ModulationAudioView` EXIT=8 (red2-test.log),
  same failure; `git apply logs/fix.patch` EXIT=0 (git status afterwards showed the fix re-applied).
- GREEN: `cmake --build build --target zene ModulationAudioViewTest ModulationLayerTest
  ModulationLayerValueTest ModulationLayerProjectRoundTripTest ModulationRateTest ControlModulatorCommandsTest
  ControlSuccessPathsTest InstrumentLayersCommandsTest InstrumentRoutingTest ModulatorToolsTest
  ModulatorPanelTest ProjectOpenIntegrityTest MidiInputTransformTest InstrumentSetupUiTest -j4` EXIT=0
  (green3-build.log). Those are every target that includes `ModulationLayer.h` plus the tests using
  `modulationLayer()`.
- `cd build/tests && ctest -R 'ModulationAudioView|ModulationLayer|ModulationRate|ControlModulatorCommands|ControlSuccessPathsTest|InstrumentLayersCommands|InstrumentRouting|ModulatorTools|ModulatorPanel|ProjectOpenIntegrity|MidiInputTransform|InstrumentSetupUi' --output-on-failure`
  EXIT=8 (green3-test.log): 13/14 passed, including ModulationAudioViewTest (new test), ModulationLayerTest,
  ModulationLayerProjectRoundTripTest, ControlModulatorCommandsTest, ModulatorToolsTest. The one failure is
  `ControlSuccessPathsTest` (see below).

## Not verified / gates
- `ControlSuccessPathsTest` fails 3 slots: `controllerFeedbackTakeoverAndTemplates` (controller.template_save),
  `failedBuiltInDocumentKeepsCurrentSession` and `failedBuiltInDocumentSaveKeepsCurrentSession`
  (`QDir().mkpath` returned FALSE). None touch the modulation layer; `modulatorTargetRemove` in the same test
  passes. I did NOT run this C++ test on the base commit, so "pre-existing" is an inference from the failure
  sites (filesystem/controller templates), not a measurement. The python `ControlSuccessPaths` (#944) test
  failed on MIDI import/export with the fix reverted too (base-controlsuccess.log, EXIT=8), i.e. for an
  unrelated environment reason.
- Step 5 gates: `python3 .../feature_check.py <worktree>` EXIT=1 (feature-check.log): it aborted before
  printing a table because the bunny-guard refused its own
  `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`. BLOCKED on that tool; no gate result
  was seen. New code adds no functions and no new files; no file is listed new in the registration lists
  (all changed files were already registered; `include/ModulationLayer.h` is in tests/fork-sources.txt).
- Local TSan does not run here; design reasoning only: the change is compile-time and removes a way to write
  the layer outside the publish path, adding no shared state.

Delegation: Haiku ran the RED build+test, the const-binding edits plus first green build (found no genuine
mutation callers), and the revert/re-apply proof run; it hit the 5-start limit, so the final named-target
green build and test run was done by me.

## Other findings
- `tests/src/core/ControlSuccessPathsTest.cpp` has 3 failing slots in this environment (above).

## Self-check
- Red/green: RED EXIT=8 without the fix (red2-test.log, `FAIL! publisherAccessorsAreReadOnlyOutsideEdit`), GREEN passes with it (green3-test.log: ModulationAudioViewTest Passed); the 4b revert/apply exit codes (all 0 for `git apply`) are listed above.
- Deterministic: the test is a compile-time type property checked with `std::is_const_v` on `decltype(publisher.layer())`/`runtime()`; no threads, clocks, sleeps or races, nothing to inject.
- Complete: callers of publisher `layer()`/`runtime()` found by search and by compiling every target that includes `ModulationLayer.h` (green3-build.log EXIT=0); none mutated through them. A full-tree build is refused by the bunny guard, so the build covered the named targets listed above plus `zene`; any other target that uses the accessors would not have been compiled (unverified, none found by search).
- No collateral damage: no serialisation, command, schema or audio-thread code changed; `layer()`/`runtime()` const reads are identical, so saved projects load as before (ProjectOpenIntegrityTest and ModulationLayerProjectRoundTripTest passed). No limit or check added.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.
- Sibling commands: every modulator.* handler (create, remove, rate_set in ControlCommandsModulator.cpp; target_set, target_remove, depth_set, per_sample_set, trigger_set-style route handlers in ControlCommandsModulatorRoutes.cpp; formula_set/get_state/instrument_target_set/voice_set in the Tools/Voices files) already mutates through `editModulationLayer(...)` (e.g. ControlCommandsModulator.cpp:238,283,372; ControlCommandsModulatorRoutes.cpp:251,321; ControlCommandsModulatorVoices.cpp:83,127,198; ControlCommandsModulatorTools.cpp:56) and only reads through `layer()`, so they are consistent; they now bind `const`. modulator.get_state reads only.
- gates (feature_check.py): BLOCKED, not passed. It crashed with exit 1 before any table because the bunny-guard refused its `git checkout --detach` in gate-baselines/tree (feature-check.log). I cannot fix that tool.
