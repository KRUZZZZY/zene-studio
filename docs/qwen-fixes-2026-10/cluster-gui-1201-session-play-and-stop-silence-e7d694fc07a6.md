FALSE-POSITIVE

# Cluster gui-1201-session-play-and-stop-silence-e7d694fc07a6 — "Zero RMS spot readings do not establish silence"

Finding: `src/core/MixerStrip.cpp:339` (050/m0-train-58, use `play-stop`). No product code changed.

## Evidence

- Contract: `include/Mixer.h:154-157` documents the meters as "pre-fader peak (held), RMS after the fader". `src/core/MixerStrip.cpp:334-335` raises `m_prePeakLeft/Right` with `MeterValue::raise` (`include/MixerStrip.h:52`, keeps the larger value). The only reset is `mixer.strip_clear` (`src/core/ControlCommandsMixerStrip.cpp:316-325`). `MixerStrip.cpp:339-340` sets the RMS to the current period's value, overwritten every period. Held peak and per-period RMS are separate on purpose.
- The recorded run does show signal. `perf.jsonl` (m0-train-58/chunk-01), the first playing `play-stop` samples: `meters.peak` 0.7368, then 0.8831 and 0.8831, with `rms` 0. The held peak rose during playback, so signal passed through the master. The same file has nonzero RMS in other uses (`a-session-view-clip-launch-grid` 202 samples, `a-piano-roll-note-entry` 16). The meter chain works.
- The false flag is in the harness. `ux-sweep/session/uxperf.py:187-190` says peak is "the held pre-fader peak" and rms is "the post-fader RMS of the current period". Yet `uxperf.py:529-533` decides `audio-silence` from the RMS values alone and ignores the peak it already collected. Sampling a one-period value once a second misses short notes, so all-zero RMS readings do not show silence. That file is outside this repository, so there is nothing to fix here.
- Changing RMS to a windowed or held value would alter documented meter semantics. `tests/src/core/MixerStripTest.cpp:195` pins RMS to the current block, and `src/gui/MixerWindows.cpp:93` draws it. That would be a behaviour change beyond this finding.

## Commands run

- Read-only inspection of `perf.jsonl` with a short `python3 -I` script (counts per use of playing samples with rms > 0, and the first playing samples). EXIT 0. No build or test run: nothing was changed.

## Self-check

- Regression test: none, because the verdict is FALSE-POSITIVE and no product code changed.
- No skips added; no new functions; no new files in `src/`; no control commands added; nothing on the audio thread changed.
- Unverified: the exact notes of the swept clip. I did not replay it, so "short notes" is Luna's explanation, not something I measured. The held peak rising is measured.

Delegation: none. The finding needed only reading and a log query, which cost less than writing a request. No build or test was needed.

## Other findings

- `uxperf.py` should judge `audio-silence` from the held peak as well as RMS (or reset the held peak with `mixer.strip_clear` at the start of the use and require both to stay at the floor).
