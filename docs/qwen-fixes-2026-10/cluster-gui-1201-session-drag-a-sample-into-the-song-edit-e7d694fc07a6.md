FALSE-POSITIVE

# cluster gui-1201-session-drag-a-sample-into-the-song-edit-e7d694fc07a6

Finding: "Overlapping sample tracks exceed full scale without a master ceiling" (Mixer.cpp:930).

## Verdict and evidence

The observation is true arithmetic, not a defect. Two clips at bar 1 (bass drum plus kick.wav) were summed, and their combined peak was 1.299. The sweep expectation "master stays at or under 0 dBFS" is a sweep invariant, not a product contract. The mixer contract is the opposite: it sums in float without a ceiling, and it reports overs through the clip light.

- `src/core/Mixer.cpp:930` and `:919-944` sum routed audio with `MixHelpers::addMultiplied*` (`src/core/MixHelpers.cpp:123-126`, a plain `dst += src * coeff`). That is ordinary float summing, and float has headroom.
- `src/core/MixerStrip.cpp:341` sets `m_clipped` when `peak * volume >= 1.f`. The clip light latches when the metered level reaches full scale, so it is the indicator of a mix over 0 dBFS (my reading of the code; no comment states it). It is cleared by `mixer.clear_clips` (`src/core/ControlCommandsMixerStrip.cpp:322`).
- `tests/src/core/MixerStripTest.cpp:190-200` (`theMetersAndTheClipLight`) pins that contract: "0.9 x 2 is over full scale" must turn `m_clipped` on. So the existing suite expects the mixer to carry >1.0 sums and light the clip LED. It does not expect a clamp.
- The audible output stage already protects the device: `src/core/audio/AudioDevice.cpp:202` clips with `AudioEngine::clip` during S16 conversion. A float or exporting path keeps the real values and the user keeps the headroom decision.
- The finding's own proposed remedy, a ceiling in the channel sum, would change the rendered audio of every existing project that peaks over 0 dBFS (limiting or clipping before FX and the fader, and before the post-fader sidechain taps and sends). That breaks the "old projects render exactly as before" requirement. It would also hide the over from the very meter that reports it.
- Nothing is wrong with the readings. The reproduction (two full-scale kicks summed at the same bar) is the clip light working as designed. The correct user action is to lower a fader or insert a limiter, not an automatic master ceiling.

Verification this session: I read Mixer.cpp 990-1044 and 2540-2603, MixHelpers.cpp 120-141, MixerStrip.cpp:341, AudioDevice.cpp 185-215 and MixerStripTest.cpp 180-201. I did not run the GUI sweep or rebuild anything, because no product code changed.

No code changed, so there is no regression test, no red/green run and no fix.patch.

## Commands

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1
EXIT=0   (RESULT: PASS, 0 changed files; all 8 gates PASS)
```

## Self-check

ASK items from submit_check.py (EXIT=0, RESULT: PASS, logs/submit-1.log):

- Regression test fails reverted and passes with the fix: not applicable. No fix exists, so there are no red or green exit codes.
- Test is deterministic: not applicable, no test was added.
- Fix is at the cause and complete: not applicable. I checked the siblings of the sum anyway: Mixer.cpp:919-944 (the five `addMultiplied*` variants), Mixer.cpp:2568/2573 (the master into the output buffer) and RingBuffer.cpp:337/344 all follow the same float-sum contract, and I changed none.
- No collateral damage: nothing was changed, so saved projects load and render exactly as before. Adding a ceiling would have broken that, which is the reason for the verdict.
- FALSE-POSITIVE contract: `tests/src/core/MixerStripTest.cpp:196`, `src/core/MixerStrip.cpp:341`, `src/core/MixHelpers.cpp:123-126`, `src/core/audio/AudioDevice.cpp:202` (all described above).

Other points:

- Verdict has evidence: yes, the file:line citations above, including the existing test that pins the contract (`MixerStripTest.cpp:196`).
- Regression test: not applicable, because the verdict is FALSE-POSITIVE and no product code changed.
- Realtime, undo, commands: nothing changed.
- Registration: no new or modified product files.
- Unverified: I did not replay the 1.299 sweep run (the evidence folder is outside the worktree). I rely on the finding's own description that it was two coherent clips at bar 1.

Delegation: none. I delegated no build or test runs because none were needed (no code change). The only command was the gate script, which is shorter to run than to brief.

## Other findings

None.
