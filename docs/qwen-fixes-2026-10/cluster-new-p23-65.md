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
