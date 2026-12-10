FIXED

# Cluster new-p9-49 — "Modulator route handlers may dereference a stale pointer after editing the layer"

Finding: `src/core/ControlCommandsModulatorRoutes.cpp:356` (historical line) — `target_remove`
keeps a `Modulator*` captured before `editModulationLayer` and uses it afterwards; `depth_set`
was said to have the same pattern. The line numbers had moved.

Verdict: REAL. On this branch the two named commands had already been changed to re-read the
count after the edit, but the pointer variable still lived across the edit boundary, and the
third handler of the same family, `modulator.per_sample_set`, still DEREFERENCED it after the
edit:

    src/core/ControlCommandsModulatorRoutes.cpp:406 (before this fix)
    result.insert(QStringLiteral("target_count"), modulator->routeCount());

where `modulator` was captured at line 372 and `editModulationLayer` runs at line 390. The edit
restores the targets' bases first; `restoreModulationBases` (`src/core/ModulationLayer.cpp:639-647`)
calls `AutomatableModel::setValue(base, true)`, which emits `dataChanged()` synchronously. A slot
on that signal may edit the layer from inside the restore (`ModulationLayerPublisher::edit`,
`include/ModulationLayer.h:378-395`). `Modulator` lives in `std::vector<Modulator> m_modulators`
(`include/ModulationLayer.h:255`), so such an edit can reallocate the vector and free the object
the captured pointer names.

What this fix does (all three handlers in the file, `depth_set`, `per_sample_set`,
`target_remove`): the pre-edit block keeps only the modulator INDEX and route VALUES (route
index, depth/per-sample flag, or a copy of the route), and the post-edit reply re-resolves
`songModulationLayer().layer().modulator(index)` and treats nullptr as zero routes. No
`Modulator*` is in scope across `editModulationLayer` any more.

## Regression test

`tests/src/core/ControlModulatorCommandsTest.cpp`:
`routeCountIsReadFromAfterTheEditMovesTheLayer` (rewritten; the name it had since new-p21-33 is
kept). For each of `modulator.depth_set`, `modulator.per_sample_set` and
`modulator.target_remove` it:

1. Releases the layer's vector buffer (`releaseLayerStorage`, a move-assign of an empty layer), then
   binds Gain and Panning to modulator 0 and applies a real modulation block, so the models differ
   from the captured bases and the edit's restore will emit `dataChanged()`.
2. Connects a one-shot `dataChanged()` hook that performs ONE nested edit: it keeps modulator 0
   and its routes, clears the layer and refills it to `MaxModulators`. Because the buffer was
   released and two elements cannot have capacity 16, the refill must reallocate whatever the
   growth factor or the capacity an earlier test left behind.
3. Asserts the command's `target_count` is the post-edit count (2, 2, 1) - the moved-from object
   reads 0.

## Evidence (commands and EXIT codes; logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-49.r4/logs/)

Build/test of the fix:
    cmake --build build --target ControlModulatorCommandsTest -j4   -> build-1.log, EXIT=0
    ctest -R '^ControlModulatorCommandsTest$' (from build/tests)    -> test-1.log,  EXIT=0
    git diff -- src/core/ControlCommandsModulatorRoutes.cpp > LOGS/fix.patch
                                                                    -> fix.patch, 7451 bytes

4b proof (revert the product change, test must fail; re-apply, test must pass):
    git apply -R LOGS/fix.patch                                     -> EXIT=0
    cmake --build build --target ControlModulatorCommandsTest -j4   -> build-2.log, EXIT=0
    ctest -R '^ControlModulatorCommandsTest$' (from build/tests)    -> test-2.log,  EXIT=8
      FAIL: actual target_count 0, expected 2
    git apply LOGS/fix.patch                                        -> EXIT=0
    cmake --build build --target ControlModulatorCommandsTest -j4   -> build-3.log, EXIT=0
    ctest -R '^ControlModulatorCommandsTest$' (from build/tests)    -> test-3.log,  EXIT=0

    The same loop with the final assertion message:
    git apply -R LOGS/fix.patch                                     -> EXIT=0
    cmake --build build --target ControlModulatorCommandsTest -j4   -> build-4.log, EXIT=0
    ctest -R '^ControlModulatorCommandsTest$' (from build/tests)    -> test-4.log,  EXIT=8
      FAIL!: 'count == one.expectedCount' returned FALSE.
             (modulator.per_sample_set reported target_count 0, expected 2)
    git apply LOGS/fix.patch                                        -> EXIT=0
    cmake --build build --target ControlModulatorCommandsTest -j4   -> build-5.log, EXIT=0
    ctest -R '^ControlModulatorCommandsTest$' (from build/tests)    -> test-5.log,  EXIT=0

ASAN:
    A fresh ASAN build tree cannot be configured in this lane:
    cmake -S . -B <scratch>/asan-build -DCMAKE_CXX_FLAGS='-fsanitize=address ...'
                                                                    -> asan-configure.log, EXIT=97
      "bunny-guard: configuring is the parent's job; the lane build tree is already
       configured. Use 'cmake --build build --target <t>'."
    So the ASAN variant was made from the existing configured target: the changed
    translation unit and the test translation unit were compiled with
    `-fsanitize=address -fno-omit-frame-pointer` (asan-compile-*.log, EXIT=0), swapped into the
    test's object response file, and the existing link line was reused with
    `-fsanitize=address` (asan-link-*.log, EXIT=0). The binary needs
    `ASAN_OPTIONS=use_sigaltstack=0`: with ASAN's alternate signal stack enabled it aborts during
    initTestCase with "AddressSanitizer failed to deallocate 0x8000 (32768) bytes ...
    (error code: 22)" (asan-green-1.log, EXIT=1), which is ASAN's 32 KB alt stack meeting the
    application's own signal setup, not a test result.

    ASAN RED (fix reverted):
      ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:use_sigaltstack=0 \
        QT_QPA_PLATFORM=offscreen asan-ControlModulatorCommandsTest -> asan-red-1.log, EXIT=1
      ==ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8
        #0 std::vector<lmms::ModulationRoute>::size()
        #1 lmms::Modulator::routeCount()  include/ModulationLayer.h:180
        #2 operator()  src/core/ControlCommandsModulatorRoutes.cpp:406
        ... ControlModulatorCommandsTest::routeCountIsReadFromAfterTheEditMovesTheLayer()
      0x... is located 296 bytes inside of 336-byte region ...

    ASAN GREEN (fix applied):
      same command                                                -> asan-green-7.log, EXIT=0
      Totals: 17 passed, 0 failed, 0 skipped, 0 blacklisted

Family (all modulation tests):
    cmake --build build --target ModulationLayerValueTest ModulationLayerTest
        ModulationAudioViewTest ModulationLayerProjectRoundTripTest ModulationRateTest
        ModulatorToolsTest ModulatorPanelTest -j4                 -> build-7.log, EXIT=0
    ctest -R 'Modulat|Modulation' --output-on-failure (from build/tests)
                                                                    -> test-7.log, EXIT=0
      100% tests passed out of 8 (ModulationLayerValueTest, ModulationLayerTest,
      ModulationAudioViewTest, ControlModulatorCommandsTest,
      ModulationLayerProjectRoundTripTest, ModulationRateTest, ModulatorToolsTest,
      ModulatorPanelTest)
    (An earlier run, test-6.log EXIT=8, only reported "Not Run" for the seven targets that
     had not been built in this tree yet; they were built, then all passed.)

Gates:
    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
                                                                    -> feature-check-1.log, EXIT=0
      PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
           no-tautology, doc-figures, complexity (no new item), file-length (no new item)
      RESULT: PASS

No header changed; no new file; no new control command; the touched code is control-thread
command handling only. Undo is unchanged: the same `recordDepth` / `recordPerSample` /
`recordRouteRemoval` steps with the same captured values.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it.
  Reverted: build-4.log EXIT=0, test-4.log EXIT=8 - per_sample_set reported 0, expected 2.
  Re-applied: build-5.log EXIT=0, test-5.log EXIT=0. ASAN repeats both:
  asan-red-1.log EXIT=1 (heap-use-after-free at ControlCommandsModulatorRoutes.cpp:406),
  asan-green-7.log EXIT=0 (17 passed).
- The test is deterministic: no wall-clock, sleep, thread or race. The hook is the real
  synchronous `dataChanged()` emission from `restoreModulationBases`, and the one nested edit
  reallocation is forced by releasing the buffer first, independent of growth factor and of
  what an earlier test left in the layer. Only public command results are asserted.
- The fix is at the cause and complete for this family: `depth_set`, `per_sample_set` and
  `target_remove` no longer keep a `Modulator*` across the edit; each re-resolves and handles
  nullptr. The pre-edit reads for validation and the by-value undo captures are unchanged.
- No collateral damage: no file format, schema, undo entry, limit or check changed; when the
  edit does not move the layer every reply is the same number as before. All 8 modulation
  family tests pass (test-7.log).
- Not ALREADY-FIXED: at HEAD, per_sample_set:406 was an actual heap-use-after-free (asan-red-1).
  Not FALSE-POSITIVE: the reentrant edit is a legal use of the public publisher API.
- Sibling commands in the changed files, each checked (every one re-resolves after its edit;
  none carries a Modulator* across it): modulator.create (ControlCommandsModulator.cpp:250-252),
  modulator.depth_set (fixed here), modulator.formula_set (ControlCommandsModulatorTools.cpp:
  editModulator keeps `before` by value at 117 and re-resolves at 122/127), modulator.get_state
  (read-only, fresh JSON at ControlCommandsModulator.cpp:191), modulator.instrument_target_set
  (ControlCommandsModulatorVoices.cpp:237-239 re-resolves; nullptr not checked - Other
  findings), modulator.per_sample_set (fixed here), modulator.rate_set
  (ControlCommandsModulator.cpp: previous source by value at 356, re-resolve at 381),
  modulator.remove (ControlCommandsModulator.cpp:292 re-resolves), modulator.target_remove
  (fixed here), modulator.target_set (ControlCommandsModulatorRoutes.cpp:265-268 re-resolves;
  nullptr not checked - Other findings), modulator.trigger_set (formula_set's shared
  editModulator path), modulator.voice_set (ControlCommandsModulatorVoices.cpp layerResultFor
  at 74/135).

## Other findings

- `src/core/ControlCommandsModulatorVoices.cpp:239` and
  `src/core/ControlCommandsModulatorRoutes.cpp:268` (target_set) re-resolve the modulator after
  the edit but dereference it without a nullptr check; a nested edit that removes it would be a
  null dereference. Not changed here (outside this unit's reported behaviour).

## Files committed

    src/core/ControlCommandsModulatorRoutes.cpp     (the fix; fork-sourced, already in tests/fork-sources.txt)
    tests/src/core/ControlModulatorCommandsTest.cpp (the deterministic regression test)
    tests/upstream-modifications.txt                 (reason for the inherited test file)
    docs/qwen-fixes-2026-10/cluster-new-p9-49.md    (this report)
