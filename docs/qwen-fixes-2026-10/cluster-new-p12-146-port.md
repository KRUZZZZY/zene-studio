FIXED

# cluster new-p12-146-port: Modulation edits can race audio writes to their targets

Verdict: REAL, fixed on `bugs/qwen-new-p12-146-port-port`.

## The defect (code read this session at the base commit 3f0657056d)

- `include/ModulationLayer.h:378-395` (base): `ModulationLayerPublisher::edit()` ran its callback
  (`const bool changed = fn(m_layer, m_runtime);`) and only then `publishView(staged)`.
- `src/core/ModulationLayerPublisher.cpp:174` (base) is `publishView()`: it is where each slot's
  writer gate (`m_targetWriters[slot]`, the closing bit) is set, the pinned writers are drained,
  the watches are disconnected and `m_alive[slot]` is cleared. That is exactly what makes
  `targetAlive()` / `beginTargetWrite()` (`include/ModulationLayer.h:409-441` at the base) refuse a
  write. It ran AFTER the callback.
- `src/core/ControlModulationSupport.cpp:216-223`: `editModulationLayer()` - the single path of
  every `modulator.*` edit and of their undo steps - calls `rebuildModulationRuntimeRestoring()`
  INSIDE that callback.
- `src/core/ModulationLayer.cpp:625-640`: `rebuildModulationRuntimeRestoring()` first writes every
  target back to its recorded base (`restoreModulationBases` -> `writeModulationBase` ->
  `AutomatableModel::setValue`), then re-captures (the base is the model's current value).
- `src/core/ModulationLayerPublisher.cpp:291-318` (base): the audio path
  `applyModulationBlock(publisher, view, ...)` writes a target whenever `targetAlive()` and
  `beginTargetWrite()` succeed for the PUBLISHED view's token. During the callback those tokens were
  still open, so an audio block in flight could write a modulated value after the restore: the
  parameter stayed parked at the modulated value (a removed/deactivated route never handed it back),
  or the modulated value was re-captured as the new base - the user's own value lost and offset on
  every later block.
- Intended contract it violates, docs/MODULATION.md section 3: "The models are at their unmodulated
  values when the new base is read, so editing a modulator cannot bake a modulated value into it".
- Sibling checked: `Song::stop()` (`src/core/Song.cpp:1253-1262`) restores under
  `Engine::audioEngine()->requestChangeInModel()`, so no audio block runs there. It is unaffected and
  unchanged.
- Precedent: commit `330f50dbae` ("Modulation: retire old writer gates before an edit's restoring
  callback (cluster new-p12-146)") holds this fix, but
  `git merge-base --is-ancestor 330f50dbae HEAD` printed `ANCESTOR_EXIT=1`: it is not on this branch.
  This job re-applies it by hand to the newer line, where `publishView()` had grown the watch
  disconnects and the `m_alive` clear inside the same loop.

## The fix (at the cause)

- `src/core/ModulationLayerPublisher.cpp:177-208`: new private `retireTargets()`. It holds the
  existing per-slot close-and-drain of the writer gates, the two watch disconnects and the `m_alive`
  clear, moved unchanged out of `publishView()`. `publishView()` (`:211`) now only rebuilds the
  staged view and re-issues tokens and watches.
- `include/ModulationLayer.h:389`: `edit()` calls `retireTargets()` BEFORE `fn`, so no audio write
  can pin a target between the callback's restore and the republish. `:521` declares the new private
  member; the comments at `:361-384` and `:516-526` state the new order.
- The slots still drain one at a time, so a later slot stays open while an earlier one drains: the
  existing `anEditWaitingForAnActiveWriterKeepsTheOldViewsTriggerPhase` contract holds. The
  reader-visible write window is untouched (the version stays even during the wait), so
  `anEditWaitingForAnActiveWriterKeepsTheReaderVisibleVersionEven` also holds.
- Audio thread: nothing new runs on it. `targetAlive()`, `beginTargetWrite()`,
  `endTargetWrite()` and `applyModulationBlock()` are unchanged - no new allocation, lock, wait or
  log there. The drain/yield stays on the control thread, where it already was.
- No control command was added (the ControlCommandsSnapshot canary is untouched). Undo is unchanged:
  one `control.undo` still reverses one edit, and the edit's recorded step is the same. Saved data is
  untouched: no format, no attribute, no reader change.
- `tests/upstream-modifications.txt`: the two product files (both inherited/declared paths) and the
  test file carry this cluster's reason; the file still ends with a newline.

## Regression tests (deterministic, no sleeps, no wall clock)

`tests/src/core/ModulationAudioViewTest.cpp`:

- `anEditsRestoreIsNotOverwrittenByTheOldView` (`:617`): the old view's block
  (`applyModulationBlock`, the real audio path, taken from a real `snapshot()`) runs INSIDE the edit
  callback, immediately after `restoreModulationBases` - the exact interleaving the audio thread can
  produce. Assertions: the old token is dead inside the callback, and the model is still at its base
  (0), so the base the callback re-captures is the user's value.
- `anEditsRestoreWaitsForAPinnedWriter` (`:644`): a second thread pins slot 0 with
  `beginTargetWrite()` before the edit, releases a semaphore, then waits for the slot to read closed,
  writes 50 and releases the pin. The assertion (model == 0) can only hold if the edit drained that
  pinned write BEFORE its callback restored the base. The ordering is produced by the gate state
  (closing bit + writer count) and a `testsupport::BinarySemaphore`; there is no sleep and no clock.

## Test matrix

| path | test / evidence | result |
| --- | --- | --- |
| normal path (an edit with no old-view write) | same test, first `QCOMPARE(valueOf(model), 50.0f)` after a plain block | PASS |
| failure path (the defect: old-view write inside the callback) | `anEditsRestoreIsNotOverwrittenByTheOldView` | FAIL before the fix, PASS after |
| exhaustion / in-flight pin (a write that already pinned the target) | `anEditsRestoreWaitsForAPinnedWriter` | FAIL before the fix, PASS after |
| reconfiguration (the edit removes the route) | both tests end with `runtime = ModulationRuntime{}`, no token re-issued | PASS |
| the other reconfiguration family (rebind, republish, destruction) | existing `aRepublishRetiresEveryOlderView`, `targetDestructionWaitsForAnInFlightAudioWrite`, `rebindDuringDestructionIgnoresAStaleTargetClosure`, `anInstrumentTargetIsRetiredWhenDestroyed` in the same binary | PASS (18/18) |
| audio-thread constraints | product diff touches no audio-thread function; `retireTargets()` is called from `edit()` (control thread) | by construction, diff inspected |
| supported platforms | only `std::this_thread::yield`, `<QObject>` and the existing atomics; no Qt-6-only API, no new header | builds here (GCC 16 / Qt 6.12) |

## Commands and EXIT codes (all logs in the run's log folder)

| Step | Command (working directory) | EXIT |
| --- | --- | ---: |
| RED build | `cmake --build build --target ModulationAudioViewTest -j4` (worktree) -> `build-red-1.log` | 0 |
| RED test | `ctest -R '^ModulationAudioViewTest$' --output-on-failure` (`build/tests`) -> `test-red-1.log` | 8 |
| | failed: `'!oldViewCouldWriteInCallback' returned FALSE` (test:633); `Actual (valueOf(model)): 50, Expected (0.0f): 0` (test:676) | |
| GREEN build | `cmake --build build --target zene ModulationAudioViewTest ModulationLayerTest ModulationLayerValueTest ModulationLayerProjectRoundTripTest ModulationRateTest ControlModulatorCommandsTest ModulatorToolsTest ModulatorPanelTest -j4` -> `build-green-1.log` | 0 |
| GREEN test | `ctest -R '^ModulationAudioViewTest$' --output-on-failure` -> `test-green-1.log` | 0 |
| GREEN direct | `./ModulationAudioViewTest` -> `test-green-direct-1.log`, `18 passed, 0 failed` | 0 |
| family | `ctest -R 'Modulat' --output-on-failure` -> `test-family-1.log`, 8/8 passed | 0 |
| extra includers build | `cmake --build build --target InstrumentLayersCommandsTest InstrumentRoutingTest MidiInputTransformTest ProjectOpenIntegrityTest InstrumentSetupUiTest -j4` -> `build-extra-includers-1.log` | 0 |
| family incl. every other includer | `ctest -R 'Modulat\|InstrumentLayersCommandsTest\|InstrumentRoutingTest\|MidiInputTransformTest\|ProjectOpenIntegrityTest\|InstrumentSetupUiTest' --output-on-failure` -> `test-family-2.log`, 13/13 passed | 0 |
| 4b save patch | `git diff -- include/ModulationLayer.h src/core/ModulationLayerPublisher.cpp > logs/fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene ModulationAudioViewTest -j4` -> `build-revert-1.log` | 0 |
| 4b RED | `ctest -R '^ModulationAudioViewTest$' --output-on-failure` -> `test-reverted-1.log` | 8 |
| | `16 passed, 2 failed`: the two new tests, same two assertions as the RED run above | |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene ModulationAudioViewTest -j4` -> `build-reapply-1.log` | 0 |
| 4b GREEN | `ctest -R '^ModulationAudioViewTest$' --output-on-failure` -> `test-reapplied-1.log` | 0 |
| final rebuild | `cmake --build build --target zene ModulationAudioViewTest ... -j4` (the eight targets above) -> `build-final-1.log` | 0 |
| final test | `ctest -R '^ModulationAudioViewTest$' --output-on-failure` -> `test-green-2.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `feature-check-1.log` | 0 |
| | both runs `RESULT: PASS` (8 gates: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length). The second run includes the ledger change. | |

A full `cmake --build build -j4` is refused by the shared build guard (full builds belong to the
parent), so the includers of `include/ModulationLayer.h` were enumerated with the search tool and
built individually: `zene` (Song.h, SongSections.cpp, ModulatorPanel.cpp, ControlCommandsModulator*),
the eight `Modulat*` targets and `InstrumentLayersCommandsTest`, `InstrumentRoutingTest`,
`MidiInputTransformTest`, `ProjectOpenIntegrityTest`, `InstrumentSetupUiTest`. The change adds a
private non-virtual member function and no data member, so the class layout of every other includer
is unchanged.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R logs/fix.patch` EXIT 0, rebuild EXIT 0, `ctest -R '^ModulationAudioViewTest$'`
  EXIT 8 (`16 passed, 2 failed`, the two new tests, `test-reverted-1.log`). Restored:
  `git apply logs/fix.patch` EXIT 0, rebuild EXIT 0, same ctest EXIT 0 (`test-reapplied-1.log`).
  The patch contains only the two product files (`git diff -- include/... src/...`), so the test file
  is identical in both runs.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No `sleep`, no
  `QTest::qWait`, no elapsed-time assertion. The first test is single-threaded: it calls the real
  `applyModulationBlock(publisher, snapshot(), ...)` at one exact point inside the edit callback. The
  second orders its two threads on the production gate state itself: a `testsupport::BinarySemaphore`
  for "the pin is taken", then a yield loop on `targetAlive()`, which only the edit's own close (and
  its drain) moves, and the writer releases the pin only after that. The seam is the publisher's
  public gate API, not a new hook; no product test seam was added.
- **The fix is at the cause and complete.** The cause is the order in `edit()`; it is changed there,
  so every caller of `edit()` gets it: `editModulationLayer` (every `modulator.*` command and their
  undo steps, `src/core/ControlModulationSupport.cpp:216`), `Song::clearProject`
  (`src/core/Song.cpp:1900`), the `<modulation-layer>` project load
  (`src/core/SongSections.cpp:148`). `publishView()`'s only caller is `edit()` (checked with the
  search tool: declaration, definition, call). Siblings checked and left alone: `Song::stop()`'s
  restore already runs under `requestChangeInModel()`; `retireTarget()` (the target-destruction
  wait) and the audio-thread functions are unchanged. Every other includer of the header rebuilt.
- **No collateral damage.** No file format, attribute or reader changed, so old projects and saved
  data load exactly as before (`ModulationLayerProjectRoundTripTest` and
  `ProjectOpenIntegrityTest::modulationLayerIsRestoredByOpeningTheFixtureProject` pass in
  `test-family-2.log`). No limit or check was added at all - the change is an ordering change - so
  no caller that legitimately exceeds something can be hit. Behaviour outside the bug is unchanged:
  the same per-slot close-and-drain, the same tokens, the same wait, only moved before the callback.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, and the code above is the
  evidence of the defect at the base commit.

## Other findings

- `Song::clearProject()` (`src/core/Song.cpp:1900-1904`) clears the layer and empties the runtime
  WITHOUT restoring the bases first, so a parameter that was being modulated when a project is
  cleared can stay at its last modulated value. It is outside this finding (not an edit of the
  layer) and is left alone here.
- Local TSan does not run on this box. The race analysis is by design reading: after
  `retireTargets()` every slot carries the closing bit and a zero writer count, and
  `beginTargetWrite()` refuses a closed slot (`include/ModulationLayer.h:418-445`), so no audio write
  can land between the callback's restore and the republish.
