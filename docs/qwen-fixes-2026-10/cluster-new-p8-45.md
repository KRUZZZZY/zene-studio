FIXED

# cluster new-p8-45: modulator edits did not mark the project modified

## Verdict: REAL
`modulator.create/remove/rate_set`, `target_set/depth_set/per_sample_set/target_remove`, `voice_set` and the
instrument-route bind all wrote the modulation layer and recorded an undo step but never called
`Song::setModified()`. Only the formula/trigger helper did (`src/core/ControlCommandsModulatorTools.cpp:126`).
Result: closing without a manual save raised no prompt and the modulation state was lost.

## Fix (at the cause: each successful edit's record step)
Each `record*` helper runs exactly once per successful, non-no-op edit (no-op and refused paths return earlier), so
`Engine::getSong()->setModified();` was added to each:
- `src/core/ControlCommandsModulator.cpp`: recordRemoval, recordCreation, recordSource (+ `#include "Engine.h"`)
- `src/core/ControlCommandsModulatorRoutes.cpp`: recordRouteRemoval, recordRouteCreation, recordDepth, recordPerSample (+ include)
- `src/core/ControlCommandsModulatorVoices.cpp`: setVoice (after addUndoStep), recordInstrumentRoute (+ includes)
No control command added; main-thread command code only, nothing on the audio thread.
Undo/redo closures are unchanged, so undo stays one step.

## Regression test
`tests/src/core/ControlModulatorCommandsTest.cpp`, slot `everyModulatorEditMarksTheProjectModified`: marks the project clean
(`noteProjectSaved`), runs each of create/rate_set/target_set/depth_set/per_sample_set/target_remove/remove and requires
`isModified()`; a refused `modulator.remove` of an unknown id must leave the project clean. No timing or sleeps.
Not covered by a test: `voice_set` and the instrument-route bind (they need an instrument track); fixed by the same pattern.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-45.r1/logs)
- RED  `cmake --build build --target ControlModulatorCommandsTest -j4` EXIT=0 (build-red.log); `cd build/tests && ctest -R ControlModulatorCommandsTest --output-on-failure` EXIT=8 (test-red.log): 7 FAIL! "left the project clean".
- GREEN same build EXIT=0 (build-green.log); ctest EXIT=0 (test-green.log), 1/1 passed.
- Family `ctest -R "Modulat"` EXIT=0, 8/8 passed (test-green-family.log; 7 extra targets built first, EXIT=0, build-green-family.log).
- 4b revert: `git diff -- <3 product files> > fix.patch && git apply -R fix.patch` EXIT=0; rebuild EXIT=0 (build-revert.log); ctest EXIT=8, `16 passed, 1 failed` (test-revert.log). Re-apply `git apply fix.patch` EXIT=0; rebuild EXIT=0 (build-reapply.log); ctest EXIT=0 (test-reapply.log).
- Gates `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS, all 8 rows PASS (gates.log).

## Self-check
- Red/green: reverted product change -> ctest EXIT=8 (`16 passed, 1 failed`, test-revert.log); with it -> EXIT=0 (test-reapply.log).
- Deterministic: no timing/sleeps; the test only toggles the clean flag via `Song::noteProjectSaved` and runs commands synchronously through `run()`.
- Complete: every `editModulationLayer` call in a handler path is covered (Modulator.cpp x3, Routes.cpp x4, Voices.cpp setVoice + instrument route); the undo/redo closures call `editModulationLayer` directly and are untouched; formula/trigger already set it (Tools.cpp:126).
- No collateral: only a dirty flag is set; no save format, limit or check changed. No-op/refused paths return before the record helpers, so they stay clean (asserted for a refused remove).
- Siblings: create, remove, rate_set, target_set, depth_set, per_sample_set, target_remove, voice_set, instrument_target_set fixed; formula_set and trigger_set already call setModified (ControlCommandsModulatorTools.cpp:126); get_state is read-only (mutating=false).
- Not ALREADY-FIXED/FALSE-POSITIVE.

## Other findings
None.

Delegation: Haiku ran the RED build/test, the GREEN build/test + family, and the 4b revert/reapply sequence; I verified its claims against the logs and `git status`/`git diff`.
