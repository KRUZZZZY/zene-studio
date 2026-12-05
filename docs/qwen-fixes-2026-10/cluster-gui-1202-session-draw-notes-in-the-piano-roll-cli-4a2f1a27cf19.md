FALSE-POSITIVE

# cluster gui-1202-session-draw-notes-in-the-piano-roll-cli-4a2f1a27cf19

Finding: "Master mix exceeds full scale during note playback" (Mixer.cpp:2633; still at `src/core/Mixer.cpp:2633`, the master-add block is 2620-2633).

## Verdict and evidence

The measured peak is real, but it is the designed behaviour of a float mixer with a clip indicator, not a defect. The sweep's "master stays at or under 0 dBFS" is a sweep invariant, not a product contract.

- `src/core/Mixer.cpp:2628` and `:2633` add the master channel into the output with `MixHelpers::addMultiplied*` at the fader gain. `src/core/MixHelpers.cpp:123-126` is a plain `dst += src * coeff`; float has the headroom, and no ceiling exists anywhere in that path by design.
- `src/core/MixerStrip.cpp:341` latches `m_clipped` when `peak * volume >= 1.f`. That is the contract for a mix over 0 dBFS: report it, do not alter it. `tests/src/core/MixerStripTest.cpp:196` (`theMetersAndTheClipLight`) pins it ("0.9 x 2 is over full scale" must turn `m_clipped` on and `mixer.clear_clips` must clear it).
- The device stage protects the output: `src/core/audio/AudioDevice.cpp:202` calls `AudioEngine::clip` during integer conversion. This is the "clips only afterward" in the finding's root cause; it is the intended place.
- The sweep data (`.../ux-sweep/session/runs/m0-train-60/chunk-01/perf.jsonl`, which I read this session) shows the master `meters.peak` was 0.737 during `play-stop` and then 1.078 with `clipped: true` at the first sample of `a-piano-roll-note-entry`, rising to 1.198 later. Those meters are held peaks, so the 0.737 -> 1.078 step is the sweep's held value across the polyphonic sum of the drawn notes at the default instrument level; the later `rms` of ~1e-9 right next to the 1.078 peak shows the value was a hold, not a live level. Nothing in the data shows a non-finite value (`nonfinite: False` on every sample) or a gain that is wrong; the clip light came on as designed.
- A ceiling in the master add would change the rendered audio of every existing project that peaks above 0 dBFS (this includes exports, which keep float values), and would hide the over from the clip light that reports it. That breaks "old projects render exactly as before". The same verdict was reached for the sibling finding gui-1201 (docs/qwen-fixes-2026-10/cluster-gui-1201-session-drag-a-sample-into-the-song-edit-e7d694fc07a6.md), on the same code.

Verification this session: I read `Mixer.cpp` 2590-2680, `MixerStrip.cpp` 330-350, `MixerStripTest.cpp` 185-202, `AudioDevice.cpp` 195-210, `MixHelpers.cpp` 118-128 and the sweep perf samples. I did not rerun the GUI sweep, and I did not rebuild, because no product code changed. Unverified: which exact notes the sweep drew (the note count is not in perf.jsonl), so "polyphonic sum" is my reading of the data.

No code changed, so there is no regression test, red/green run or fix.patch.

## Commands

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1
EXIT=0   (RESULT: PASS, 0 changed files; all 8 gates PASS)
```

## Self-check

(ASK items answered below; filled with the submit_check results in logs/submit-1.log.)

- Regression test fails reverted and passes with the fix: not applicable. FALSE-POSITIVE, no fix, no red or green exit codes.
- Test is deterministic: not applicable, no test added.
- Fix is at the cause and complete: not applicable. Siblings of the sum follow the same float-sum contract (`Mixer.cpp:2628`/`:2633` master add, `MixHelpers.cpp:123-126`), and I changed none.
- No collateral damage: nothing changed, so projects load and render exactly as before. A ceiling would have broken that.
- FALSE-POSITIVE contract: `tests/src/core/MixerStripTest.cpp:196`, `src/core/MixerStrip.cpp:341`, `src/core/MixHelpers.cpp:123-126`, `src/core/audio/AudioDevice.cpp:202`.
- Realtime, undo, commands: nothing changed.
- Registration: no new or modified product files.

Delegation: none. No build or test run was needed (no code change); the gate script and the reading were shorter than briefing a helper.

## Other findings

None.
