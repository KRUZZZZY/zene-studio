FALSE-POSITIVE

# Cluster gui-1204-session-drag-a-sample-into-the-song-edit-3121c182d6f2 - "RMS polling mistakes the short kick tail for silence"

Finding: `src/core/MixerStrip.cpp:340` (050/m0-train-62, use `a-add-sample-to-song-editor`). No product code changed.

## Evidence

- Contract: `include/Mixer.h:154-157` documents the strip meters as "pre-fader peak (held), RMS after the fader". `src/core/MixerStrip.cpp:335-336` raises the held pre-fader peak (`MeterValue::raise`); `src/core/MixerStrip.cpp:339-341` overwrites `m_rmsLeft/m_rmsRight` with the current period's RMS on every period. `tests/src/core/MixerStripTest.cpp:195` pins RMS to the current block (0.5 x 2 = 1.0). `mixer.strip_get` (`src/core/ControlCommandsMixerStrip.cpp:268-271`) returns both `pre_peak_*` (held) and `rms_*` (per period). The GUI meters read the same per-period value (`src/gui/shell/ChannelLevelMeter.cpp:100`).
- The kick did reach the master in this use, so the master was not silent. `perf.jsonl` (chunk-14, 551 rows, 31 rows with `meters`, read with `python3 -I`): no row with a nonzero held peak exists before `a-add-sample-to-song-editor`. The first nonzero held peak (1.54779, clipped true) appears in that use, at the first playing sample (about 479 s into the chunk). The peak was therefore raised inside this use. This closes the gap the gui-1203 report left open, where the peak could have come from an earlier use.
- The RMS zeros are a sampling miss. In that use: 3 playing samples, all `rms` 0, peak 1.54779. In the next use `a-mixer-fader-and-meter`: 18 playing samples, 1 with rms 0.0248, 17 with 0. Across the chunk, 2 of 31 playing samples have rms > 0. This is what a one-period value (a few ms) read once a second looks like for a short kick. The held peak stays up, and the same peak is what makes the harness's own `audio-clipping` check fire.
- The false flag is in the harness. `ux-sweep/session/uxperf.py` documents (line 9, line 189) that `peak` is held and `rms` is the current period's value, but judges `audio-silence` from the RMS alone (lines 529-532; `DEFAULTS["silence_peak"]` comment at line 53). That file is outside this repository, so there is nothing to change here.
- I did not change RMS to a held or decaying value. It would change the documented meter semantics read by `mixer.strip_get`, the GUI meters and tests, and the held peak already exists for polling. It is a design change beyond this finding. Same verdict as `cluster-gui-1203-session-drag-a-sample-into-the-song-edit-3b4bd1c257a9.md` and `cluster-gui-1201-session-play-and-stop-silence-e7d694fc07a6.md`.
- Limit: I did not replay the sweep, so the duty cycle of the kick is inferred from the recorded counts. No under-load reproduction was done.

## Commands run

- Read-only `python3 -I` scripts over `perf.jsonl` and `uxperf.py`. EXIT 0.
- `cmake --build build --target MixerStripTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?`: EXIT=0 (run by Haiku; the EXIT line was reported by Haiku, the log itself holds only build output).
- `cd build/tests && ctest -R MixerStripTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?`: EXIT=0 (reported by Haiku); `logs/test-1.log` reads "100% tests passed out of 1", `MixerStripTest Passed`. This confirms the per-period RMS pin at `MixerStripTest.cpp:195` holds on this branch.

## Self-check

- Regression test: none, because the verdict is FALSE-POSITIVE and no product code changed.
- No skips added; no new functions; no new files in `src/`; no control commands added; nothing on the audio thread changed.
- Regression test fails without / passes with the fix: not applicable, no fix (FALSE-POSITIVE). The existing `MixerStripTest` passes unchanged (EXIT=0).
- Determinism: nothing new added; the cited pin at `MixerStripTest.cpp:195` uses injected buffers, no timing.
- Fix at the cause / siblings: no change made; the sibling readers (`ControlCommandsMixerStrip.cpp:270`, `ChannelLevelMeter.cpp:100`, `MixerWindows.cpp:93`) all read the same per-period RMS by design.
- Collateral damage: none, no product or saved-data change.
- Contract for the verdict: `include/Mixer.h:154-157`, `src/core/MixerStrip.cpp:335-341`, `tests/src/core/MixerStripTest.cpp:195`.
- Unverified: the kick's duty cycle, and any replay of the sweep.

Delegation: Haiku built `MixerStripTest` and ran its ctest. Reading the data, the verdict and this report were mine.

## Other findings

- `uxperf.py` should also judge `audio-silence` from the held peak, and clear it with `mixer.strip_clear` at the start of each use, so a rise in it is attributable to that use (same note as gui-1201 and gui-1203).
