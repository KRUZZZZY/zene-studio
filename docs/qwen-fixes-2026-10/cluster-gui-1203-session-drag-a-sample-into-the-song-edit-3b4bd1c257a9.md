FALSE-POSITIVE

# Cluster gui-1203-session-drag-a-sample-into-the-song-edit-3b4bd1c257a9 — "RMS-only samples misreported a rendered kick as silence"

Finding: `src/core/Mixer.cpp:901` (050/m0-train-61, use `a-add-sample-to-song-editor`). No product code changed.

## Evidence

- Contract: `include/Mixer.h:154-157` documents the strip meters as "pre-fader peak (held), RMS after the fader". `src/core/MixerStrip.cpp:335-336` raises the held pre-fader peak (`MeterValue::raise`, keeps the larger value). `src/core/MixerStrip.cpp:340-341` overwrites `m_rmsLeft/m_rmsRight` with the current period's RMS on every period. `tests/src/core/MixerStripTest.cpp:195` pins RMS to the current block. `mixer.strip_get` (`src/core/ControlCommandsMixerStrip.cpp:268-271`) returns both: `pre_peak_*` (held) and `rms_*` (per period). The GUI level meters read the same per-period value (`src/gui/shell/ChannelLevelMeter.cpp:100`, `src/gui/MixerWindows.cpp:93`). The line the finding cites, `Mixer.cpp:901`, only computes the channel peak and is correct.
- The recorded run shows the meter chain works and the reading was a sampling miss. From `perf.jsonl` (m0-train-61/chunk-14), counting playing samples that have a meters reading, per use (`python3 -I` script, read-only):
  - `a-add-sample-to-song-editor`: 7 samples, 0 with rms > 0, held peak 1.54779 (clipped true) from the first sample.
  - `a-mixer-fader-and-meter` (same kicks replayed right after): 111 samples, 1 with rms > 0, same held peak.
  So the per-period RMS is nonzero for roughly 1% of 1 Hz polls of a short kick, while the held peak and the clip light stay up. The agent's own note in `final.md` for this use says the second kick track's meter "lit during playback", and the next use says "the master meter lit".
- Limit of the evidence: the held peak was already 1.54779 at the first sample of this use (it was raised by the earlier save use, where the kick also played), so the peak alone does not prove that the second kick sounded in this use. The nonzero RMS reading in the next use, with the same two clips, and the track meter noted in `final.md` do. I did not replay the sweep, so the duty cycle is inferred from the recorded counts.
- The false flag is in the harness. `ux-sweep/session/uxperf.py` documents (lines 187-190) that `peak` is the held pre-fader peak and `rms` the current period's post-fader RMS, but decides audio-silence from the RMS values (`DEFAULTS["silence_peak"]` comment at line 53 reads "master RMS (live meter) or peak (render)"). Polling a one-period value once a second misses a short kick. That file is outside this repository, so there is nothing to change here.
- Changing RMS to a windowed or held value would change documented meter semantics and the pinned test above; that is a behaviour change beyond this finding. The same verdict was reached for the sibling finding `cluster-gui-1201-session-play-and-stop-silence-e7d694fc07a6.md` (FALSE-POSITIVE).

## Commands run

- Read-only inspection of `perf.jsonl` and `uxperf.py` with short `python3 -I` scripts. EXIT 0.
- `cd build/tests && ctest -R MixerStripTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?`  : EXIT=8, test "Not Run": the `MixerStripTest` binary is not built in this worktree. I did not build it, because no product code changed and the claim about `MixerStripTest.cpp:195` rests on reading the test source, not on a run.

## Self-check

- Regression test: none, because the verdict is FALSE-POSITIVE and no product code changed.
- No skips added; no new functions; no new files in `src/`; no control commands added; nothing on the audio thread changed.
- Unverified: that the second kick specifically produced the 1.54779 peak (see the limit above); the duty cycle of the kick.

Delegation: Haiku ran the `MixerStripTest` ctest (it found the binary unbuilt, EXIT=8). The log reading and the verdict were mine.

## Other findings

- `uxperf.py` should judge `audio-silence` from the held peak as well as RMS, resetting the held peak with `mixer.strip_clear` at the start of each use so a rise in it is attributable to that use (same as the gui-1201 note).
