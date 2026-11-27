FALSE-POSITIVE

# Cluster new-p23-65: `ConvolutionReverbEffect::tailFrames` and a null `Engine::audioEngine()`

Finding: `tailFrames` dereferences `Engine::audioEngine()` without a null check, so it could crash during teardown. Patrol confidence was low.

## Evidence (all read this session, no code changed)

1. **The code is as described.** `plugins/ConvolutionReverb/ConvolutionReverb.cpp:262-266` calls `Engine::audioEngine()->outputSampleRate()` with no null check.
2. **The effect cannot exist without an engine, so the guard would protect nothing.**
   - The constructor calls `loadImpulse(QString())` (`ConvolutionReverb.cpp:173`).
   - That reaches `buildKernel`, which does `Engine::audioEngine()->outputSampleRate()` unconditionally (`ConvolutionReverb.cpp:224`).
   - It then calls `connect(Engine::audioEngine(), ...)` (`ConvolutionReverb.cpp:177`).
   - `install` takes `requestChangeInModel()` on the engine (`ConvolutionReverb.cpp:197-200`).
   - An engine-less instance would have crashed in its constructor.
3. **The only production caller derefs the engine first.**
   - Searches for `tailFrames(` found one caller outside tests and overrides: `Effect::timeout()` at `include/Effect.h:215`.
   - `timeout()` reads `Engine::audioEngine()->outputSampleRate()` at `include/Effect.h:211`, before calling `tailFrames()`.
   - It reads `Engine::audioEngine()->framesPerPeriod()` again at `include/Effect.h:217`.
   - A null engine therefore crashes in `timeout()` before or after `tailFrames`. Guarding `tailFrames` alone would not make anything safer.
   - Other callers are tests only: `tests/src/plugins/ConvolutionFftwPlanScopeTest.cpp:205,212,295,302` and `tests/src/plugins/ClapEffectIntegrationTest.cpp:723`. All run with a live engine.
4. **Teardown order keeps the engine alive for every effect.** `Engine::destroy()` in `src/core/Engine.cpp`:
   - Line 114: `s_song->clearProject()` destroys the tracks and their effect chains.
   - Line 120: `deleteHelper(&s_mixer)` destroys the mixer channels' chains.
   - Line 121: `deleteHelper(&s_audioEngine)` destroys the engine last.
   - Effects are therefore gone, and no audio thread runs (`stopProcessing()` at the top of the function), before the engine pointer goes null.
5. **Contract in the sibling code.** `plugins/ConvolutionReverb/ConvolutionFftw.cpp:52-54` does null-check the engine, for a different reason. It runs in the kernel's destructor, which can fire from the effect's late destruction. It says: "The engine is gone only at shutdown, when no audio thread runs any more." That is the only place where an effect-owned object can legitimately run with no engine, and it is already guarded.

## Commands

No build or test was run and no product file was changed. There is no RED or GREEN, because there is no defect to reproduce. A regression test that "fails without the fix" would have to construct the effect with a null engine, which crashes in the constructor (evidence 2) before `tailFrames` is reached.

## Self-check

- Verdict is FALSE-POSITIVE, backed by the file:line references above.
- No proof of RED/GREEN is claimed, and none exists.
- Unverified: I did not run the code with a null engine. The conclusion rests on reading the code.

## Other findings

None.

Delegation: none. The work was reading about ten code locations, which was smaller than writing the delegation requests, and no build or test was needed.

## Self-check (answers to the completion check's items)

- **Regression test fails without and passes with the fix:** Not applicable. The verdict is FALSE-POSITIVE and no product code changed, so there is no fix to revert. The reason a null-engine test is impossible is evidence 2 above.
- **Deterministic test:** Not applicable, because no test was added.
- **Fix at the cause and complete:** Not applicable. Every caller of `tailFrames()` was checked (evidence 3), and the only production caller already derefs the engine itself.
- **No collateral damage:** Nothing changed except this report, so saved data and behaviour are untouched.
- **FALSE-POSITIVE code reference:** `plugins/ConvolutionReverb/ConvolutionReverb.cpp:173,177,224` (the constructor path needs an engine), `include/Effect.h:211,215,217` (the only caller derefs the engine), `src/core/Engine.cpp:114,120,121` (effects are destroyed before the engine).

## Gate status

`feature_check.py` could not run. Its baseline step runs `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the lane guard refused that command (`bunny-guard: ... is not allowed in a Bunny lane`). The script exited with a `CalledProcessError` traceback; EXIT=1. Log: `logs/gates-1.log`.
The change is a single new markdown file, so no complexity, file-length or registration item can be affected. The gate result itself is unverified. I did not work around the refusal.
