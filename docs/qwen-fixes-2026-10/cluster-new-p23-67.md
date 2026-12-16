FIXED

# cluster new-p23-67 — recorded-device attach failure unregisters pre-registered models

**Decision: REAL; FIXED.**

## Evidence

`attachRecordedDevice()` (src/core/ControlStructuralSupport.cpp:496) registers a freshly built device's `AutomatableModel`s with the audio engine before appending it to its chain. The loop explicitly skips models that are already registered (`if (!model->isRegisteredWithAudioEngine())`, :508), so an already-registered model is a state the function accepts. But the failure cleanup looped over *every* model found (`models`) and unregistered any that `isRegisteredWithAudioEngine()` (:513-519 in the pre-fix code) — including models registered before this call started, not just the ones this call published. When a later model failed registration, the cleanup removed the pre-existing registrations too and then discarded the device.

Only one such cleanup site exists: `unregisterAutomatableModel` callers are `AutomatableModel::~AutomatableModel` (src/core/AutomatableModel.cpp:208, its own model) and this loop (fff grep, this session). Both callers of `attachRecordedDevice` propagate `false`: `recreateEffectFromState()` (src/core/ControlStructuralSupport.cpp:543) and the removal-undo closure (:755).

## Fix

src/core/ControlStructuralSupport.cpp:496-534: track the models this attach actually registered in `registeredByThisAttach` (appended only after a successful `registerAutomatableModel`), and on failure unregister only those. The success path, the `deleteLater()` discard, the recorded `Refused` restore failure, and the chain append order are unchanged. No audio-thread code, no new control commands, no allocation change on realtime paths (this is control-thread build/attach code; the added list is a small control-thread `QList` on failure cleanup only).

## Regression test

`ScriptDawModelRegistrationTest::attachFailureKeepsModelsRegisteredBeforeTheAttach` (tests/src/core/ScriptDawModelRegistrationTest.cpp), in the existing test file for this area. It builds a detached amplifier via `control::instantiateRecordedDevice`, pre-registers its first model, then drives `control::attachRecordedDevice` (declared in the test TU; tests link the lmmsobjs objects directly) on a worker thread. Failure injection is deterministic, no sleeps: a holder thread owns the audio change lock; the attach thread's first registration attempt is signalled by the existing attempt-state seam (`AudioEngine::setAutomatableModelRegistrationAttemptStateForTest`, src/core/AudioEngine.cpp:653) *after* its failure check (`m_failAutomatableModelRegistrationForTest`, :662) and before it blocks on `m_changeMutex` (:684). The holder then turns the failure seam on and releases the lock, so the first model registers and the next one fails from inside the attach. The test asserts the pre-registered model is still registered, the model registered by this attach was cleaned up, `attachRecordedDevice` returned false, and the device was not appended. No QSKIP/QEXPECT_FAIL added; ran 5 direct repeats, EXIT=0 each (logs/test-6-repeat.log).

## Commands and EXIT codes

All logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p23-67.r1/logs.

- RED build: `cmake --build build --target ScriptDawModelRegistrationTest -j4 > logs/build-2-red.log 2>&1` EXIT=0 (build-1-red.log EXIT=2 was a compile error in the new test itself, `effects()` returns a vector; fixed to `std::find`).
- RED run: `ctest -R ScriptDawModelRegistrationTest --output-on-failure > logs/test-1-red.log 2>&1` (from build/tests) EXIT=8 — the new case failed with `Actual (preRegisteredKept): 0 / Expected (true): 1`; the two pre-existing cases passed.
- GREEN build: `cmake --build build --target ScriptDawModelRegistrationTest -j4 > logs/build-3-green.log 2>&1` EXIT=0.
- GREEN run: `ctest -R ScriptDawModelRegistrationTest --output-on-failure > logs/test-2-green.log 2>&1` EXIT=0 (1/1 passed).
- 4b prove: `git diff -- src/core/ControlStructuralSupport.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; rebuild `cmake --build build --target ScriptDawModelRegistrationTest -j4 > logs/build-4-reverted.log 2>&1` EXIT=0; `ctest -R ScriptDawModelRegistrationTest --output-on-failure > logs/test-3-reverted.log 2>&1` EXIT=8 (fails without the fix). Then `git apply logs/fix.patch` EXIT=0; rebuild including zene: `cmake --build build --target ScriptDawModelRegistrationTest zene -j4 > logs/build-5-restored.log 2>&1` EXIT=0; `ctest -R ScriptDawModelRegistrationTest --output-on-failure > logs/test-4-restored.log 2>&1` EXIT=0.
- Related family: `cmake --build build --target ReversibilityUndoDeviceTest ScriptDawRemovalUndoTest -j4 > logs/build-6-related.log 2>&1` EXIT=0; `ctest -R 'ReversibilityUndoDeviceTest|ScriptDawRemovalUndoTest' --output-on-failure > logs/test-5-related.log 2>&1` EXIT=0 (2/2 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` EXIT=0 — RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

Registration: src/core/ControlStructuralSupport.cpp already listed in tests/upstream-modifications.txt; appended a new-p23-67 entry with the reason in the same commit. The test file was already a registered fork source; no new product file, no fork-sources.txt change.

## Self-check

- **Regression test fails without the fix, passes with it.** RED (test added, product untouched): `ctest -R ScriptDawModelRegistrationTest` EXIT=8, `Actual (preRegisteredKept): 0 / Expected (true): 1` (logs/test-1-red.log). 4b: `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, ctest EXIT=8 (logs/test-3-reverted.log); `git apply logs/fix.patch` EXIT=0, rebuild (test + zene) EXIT=0, ctest EXIT=0 (logs/test-4-restored.log).
- **Deterministic, no wall-clock/sleeps/races.** Synchronization uses the existing test seams: the attempt-state seam signals after the failure check and before the change-lock acquisition in `AudioEngine::registerAutomatableModel` (src/core/AudioEngine.cpp:662-684); a holder thread owns `m_changeMutex` via `requestChangeInModel()` and flips `setAutomatableModelRegistrationFailureForTest` only after that signal, so the first attach registration deterministically succeeds and the next deterministically fails. Thread hand-off is via `std::promise` + atomic polling with `yield` (the pattern already used by `aRecordedDeviceIsBuiltWithoutTheAudioChangeLock`), and results are recorded before `processEvents()` flushes the failed device's `deleteLater()`. Five direct repeats of the new case all EXIT=0 (logs/test-6-repeat.log).
- **Fix at the cause, complete.** The only unregister-on-failure cleanup site is this loop (fff grep this session: the only other `unregisterAutomatableModel` caller is `AutomatableModel::~AutomatableModel`, src/core/AutomatableModel.cpp:208, for its own model). Both `attachRecordedDevice` callers were read: `recreateEffectFromState` (src/core/ControlStructuralSupport.cpp:543) returns nullptr on false, and the removal-undo closure (:755) clears its result and returns — both unchanged and still correct with the narrower cleanup. The success path (register all, append, place) is byte-identical in behavior.
- **No collateral damage.** No saved-data, project-load, or limit behavior changes: success-path registration order and the failure result (`Refused`, device discarded, not appended) are unchanged; only the set of models unregistered during a failed attach shrinks to those this call registered. Related families re-run green: ReversibilityUndoDeviceTest and ScriptDawRemovalUndoTest EXIT=0 (logs/test-5-related.log), plus the full ScriptDawModelRegistrationTest family EXIT=0.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — verdict is FIXED (REAL), evidence above.
- **Realtime/undo/commands:** the change is control-thread attach code only; nothing added to any per-period path. Undo stays one structural step (cleanup list is local to the attach). No control commands added. Local TSan does not run on this box (per brief); races were reasoned about above — the flag read/write ordering is guaranteed by the atomic attempt signal between them.

## Other findings

None.
