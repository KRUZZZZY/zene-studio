FALSE-POSITIVE

# Cluster new-p15-137: Monstro scratch buffers can be too small after a period-size change

The finding says that Monstro's shared LFO and envelope scratch vectors are sized once from `m_fpp` when the
instrument is built (`plugins/Monstro/Monstro.cpp:1050-1058`). It says a later render could write past them if
the audio device's period size grows while the instrument is still alive.

That cannot happen in this codebase, because the engine period size never changes after the engine is built.
Every render call is also limited to one engine period. No product code is changed.

## Evidence

1. **The period size is fixed for the whole life of the engine.**
   - `m_framesPerPeriod` is assigned in exactly one place: the `AudioEngine` constructor's initialiser list,
     `src/core/AudioEngine.cpp:491` (`m_framesPerPeriod(std::min(m_framesPerAudioBuffer, DEFAULT_BUFFER_SIZE))`).
     `m_framesPerAudioBuffer` is read from the config once, in the same initialiser (`src/core/AudioEngine.cpp:487-490`).
   - The member is declared at `include/AudioEngine.h:868`. Its only accessor is the const getter
     `framesPerPeriod()` (`include/AudioEngine.h:539`). There is no setter.
   - A fff search for `m_framesPerPeriod` over `src/` returned only line 491 as a write. Every other hit is a
     read (`src/core/AudioEngine.cpp:546-549, 855, 919-920, 1127`). An awk scan for `m_framesPerPeriod *=` or
     `m_framesPerAudioBuffer *=` over `src/core/*.cpp` and `src/core/audio/*.cpp` returned no matches.
   - The engine itself depends on this invariant. `BufferManager::init(m_framesPerPeriod)` and the output and
     hardware-out buffers are allocated once, at `src/core/AudioEngine.cpp:546-549`. A runtime period change
     would break all of those buffers before it reached Monstro.
   - The `AudioEngine` is built once per process, in `Engine::init` (`src/core/Engine.cpp:72`). It is deleted only in
     `Engine::destroy` (`src/core/Engine.cpp:121`), and that runs after `s_song->clearProject()` (`:114`) has
     destroyed every instrument. So no instrument outlives one engine and then runs under another.
   - Monstro listens only for `sampleRateChanged()` (`plugins/Monstro/Monstro.cpp:1048`). A sample-rate change
     does not touch `m_framesPerPeriod`.

2. **Each render writes at most one engine period.**
   - `MonstroInstrument::playNoteImpl` gets its frame count from `nph->framesLeftForCurrentPeriod()`
     (`plugins/Monstro/Monstro.cpp:1077`).
   - `NotePlayHandle::framesLeftForCurrentPeriod()` (`src/core/NotePlayHandle.cpp:454-458`) returns
     `std::min(framesLeft(), framesPerPeriod() - offset())` on the first period, and
     `std::min(framesLeft(), framesPerPeriod())` after that. The result is never more than `framesPerPeriod()`.
   - The scratch vectors are resized to `m_fpp = framesPerPeriod()` (`plugins/Monstro/Monstro.cpp:1050, 1056-1057`).
     `renderOutput` writes `m_lfo[i][f]` and `m_env[i][f]` only for `f < frames` (`updateModulators(..., _frames)`
     at `plugins/Monstro/Monstro.cpp:345` and the per-frame loop that follows it). That index always stays
     inside the vectors.

3. **The same invariant was already confirmed for a sibling finding.** `docs/qwen-fixes-2026-10/cluster-new-p21-118.md`
   (CrossoverEQ scratch sized once from `framesPerPeriod()`) reached FALSE-POSITIVE on the same grounds, with
   the same file:line evidence.

The finding's suggested fix, resizing the scratch buffers when the period size changes, would add
synchronisation and resize logic for an event that the engine does not support. A regression test would
need a period change that no product path can cause, so none is added.

## Commands and exit codes

No build or test was run, because no product code or test changed.

- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-137 > .../logs/gates-1.log 2>&1; echo EXIT=$?`
  gave **EXIT=1**. The script never printed its PASS/FAIL table, because the lane guard refused its own baseline checkout:
  `bunny-guard: 'git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane`.
  It then raised `subprocess.CalledProcessError ... returned non-zero exit status 97` (`feature_check.py:60`, `base_listings`).
  This gate step is **BLOCKED** by the harness guard, not by this change. I did not try to get around the guard.
  The diff contains only this report, with no product, test or registration file, so none of the gates (registration,
  complexity, file length) has anything new to check.

## Self-check

Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-137 > .../logs/submit-1.log 2>&1; echo EXIT=$?`
gave EXIT=1. It passed commits, clean tree, report and the claim-only closure. It failed `gates (feature_check.py)`, for the guard
refusal shown above. That FAIL cannot be cleared from this lane without getting around the guard, so this one item stays
**BLOCKED** by the harness, not by the verdict.

- *Regression test fails without the fix and passes with it:* not applicable. The verdict is FALSE-POSITIVE, no
  product code changed, and there is no fix to revert. No test can drive a period-size change, because no product path performs one
  (`src/core/AudioEngine.cpp:491` is the only write).
- *Deterministic test:* not applicable, since no test was added.
- *Fix at the cause and complete; callers and siblings checked:* there is no fix. Callers that could pass a larger frame
  count were checked: Monstro's only render entry is `playNoteImpl` (`plugins/Monstro/Monstro.cpp:1075-1111`). It always uses
  `framesLeftForCurrentPeriod()` (`src/core/NotePlayHandle.cpp:454-458`), which is never more than `framesPerPeriod()`. A sibling
  with the same pattern, CrossoverEQ, was closed FALSE-POSITIVE on the same invariant (`cluster-new-p21-118.md`).
- *No collateral damage:* nothing changed except this report, so project loading and saved data are untouched.
- *FALSE-POSITIVE evidence:* `src/core/AudioEngine.cpp:491` (the only write to `m_framesPerPeriod`), `include/AudioEngine.h:539`
  (a const getter, with no setter), `src/core/Engine.cpp:72/114/121` (one engine per process, destroyed only after
  `clearProject()`), `src/core/NotePlayHandle.cpp:454-458` (render frames ≤ period), and `plugins/Monstro/Monstro.cpp:1050-1057`
  (scratch sized to `framesPerPeriod()`).

Delegation: Haiku ran the `feature_check.py` gate run and reported its table and exit code (I confirmed them in
`logs/gates-1.log`). I did the diagnosis myself because it took only a few targeted reads. Sonnet was not used:
with no product change and no regression test, there was no engineering work to hand over.

## Other findings

- None.
