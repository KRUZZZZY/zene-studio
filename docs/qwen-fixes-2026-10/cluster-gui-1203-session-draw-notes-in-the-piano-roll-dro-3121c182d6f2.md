FALSE-POSITIVE

# cluster gui-1203-session-draw-notes-in-the-piano-roll-dro-3121c182d6f2: "Piano Roll playback misses the render deadline"

gui-1203-session-draw-notes-in-the-piano-roll-dro-3121c182d6f2: FALSE-POSITIVE

Verdict: FALSE-POSITIVE. The finding says that Piano Roll playback makes the engine miss its render
deadline. I re-ran the finding's scenario on this branch: an instrument clip with notes, open in the
Piano Roll, played twice with a real TripleOscillator synthesizing. Across about 120 s of playback
(roughly 20,000 periods of 256 frames at 44.1 kHz) on this shared, loaded machine (load average
10.7–13.5), the engine recorded **0** late periods. The sweep's late periods are a background rate:
87% of them came with the transport stopped, and they began before the Piano Roll step. The finding
also equates late periods with dropouts, which the engine's documented contract says they are not.
No product code was changed.

Round 1 sent this back as NEEDS-CONTEXT with no test. This round adds the controlled reproduction with
real synthesis, which round 1 lacked. That reproduction turns "cannot attribute" into "the claimed
cause does not reproduce". No regression test is added because there is no defect to guard: a test
written now would pass without any fix, the "wrong test" the brief forbids.

## Code and contract evidence

- `src/core/AudioEngine.cpp:1138-1147` `AudioEngine::noteLatePeriod()` only *measures*. It records a
  mark when `m_profiler.lastPeriodMicros()` exceeds `1e6 * m_framesPerPeriod / rate`. It skips exports
  and a zero rate (`:1143`), and records through relaxed atomics into a fixed ring
  (`LatePeriodLog`, `include/RenderDiagnostics.h:102`). It contains no Piano Roll or note path.
- `src/core/AudioEngine.cpp:1226-1236` The period timer starts *after* `m_changeMutex` is taken, so
  the GUI's model-change lock (note edits in the Piano Roll) is not counted against a period. It stops
  at `:1311` (`finishPeriod`), and `noteLatePeriod()` runs at `:1312`.
- `src/core/AudioEngineProfiler.cpp:46-50` `finishPeriod()` takes the period's duration from
  `m_periodTimer.elapsed()`, which is wall-clock time. A period in which the render thread was
  preempted by another process counts as late even when the render work was cheap. The sweep ran on a
  machine shared with other sessions' builds.
- `include/RenderDiagnostics.h:94-97` (contract): "These are the ENGINE's late periods, not the audio
  backend's xruns (… a late render can still be absorbed by the device's buffer)". This contract is
  restated at `include/AudioDeviceDiagnostics.h:44-45`. The finding's "late periods / xruns → dropouts"
  reading conflates the two. The sweep's perf samples hold only the engine's late counter (key `late`),
  not a device xrun count.
- `src/core/ControlCommandsTrackLooks.cpp:219-234` `mixer.cpu_load` → `late_periods` exposes each
  mark's `took_us`, `period_us`, `tick` and `playing`. The sweep stored only the running count, so no
  mark from the failing run survives to tie a miss to playback.

## Evidence 1: controlled repro on this branch (new in round 2)

Script: `logs/repro_pianoroll.py`, driven through `tests/control_socket_harness.py`. It adds an
instrument track with `instrument: "tripleoscillator"` and a clip with 8 notes (`note.add_many`). It
opens the clip in the Piano Roll (`window.note_editor_set`) and loops it across 64 bars. Then it runs
`transport.play` for 60 s, stops for 60 s, and plays for another 60 s. It samples `mixer.cpu_load`,
`transport.get_state` and `/proc/loadavg` once a second.

Prerequisite: this build tree had no instrument plugins, so the round-2 first run (`repro-1`) had a
"dummy" instrument and synthesized nothing. I built the plugin and re-ran.

From `logs/repro-2.log` (sha256 `8bd689b6…b403e`) and `logs/repro-2.jsonl` (180 rows, sha256
`de6e9a4d…8e0b`):

```
track.add {"type": "instrument", "name": "repro", "instrument": "tripleoscillator"} -> ok=True ... "track": "trk-9"
plugin.list instruments: ["TripleOscillator", ...] counts_by_format={"builtin": 1, "ladspa": 10}
play1: samples=60 late_first=0 late_last=0 mean_engine_percent=3.05 mean_loadavg1=10.66 playing_samples=60
idle: samples=60 late_first=0 late_last=0 mean_engine_percent=1.383 mean_loadavg1=13.45 playing_samples=0
play2: samples=60 late_first=0 late_last=0 mean_engine_percent=1.267 mean_loadavg1=11.45 playing_samples=60
late count baseline=0 final=0 marks=0
```

The final `cpu_load` lists the repro track as `"instrument": "TripleOscillator"` with non-zero
`synthesis_percent`. Playback really advanced: `position_ticks` went 0 → 2241 → 4481 in play1 and
0 → 2240 → 4480 in play2, sampled every 20 s. The set of `late_count` values over all 180 rows is `{0}`.

## Evidence 2: the sweep's misses are not tied to Piano Roll playback (round 1 analysis, unchanged)

Source: `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-62/chunk-*/perf.jsonl`.
Each increment of the late counter is attributed to the playing state of the sample that observed it
(round-1 `analysis-3.log`).

```
chunk-01 playing_samples 214 late_playing 11 stopped_samples 488 late_stopped 17
chunk-06 playing_samples 0 late_playing 0 stopped_samples 931 late_stopped 30
chunk-08 playing_samples 335 late_playing 2 stopped_samples 1317 late_stopped 18
TOTAL playing_samples 905 late_playing 20 stopped_samples 11959 late_stopped 134
```

1. 134 of 154 late periods (87%) happened with the transport stopped. Chunk-06 had 30 of them and no
   playback at all.
2. In chunk-01, the counter stayed at 0 through 137 samples of playback with notes. The first miss is
   at sample 344, during `save-reopen`, well before the Piano Roll step. Misses then arrive every
   2–42 s, playing or not.
3. The Piano Roll step (samples 551-615) had 7 misses. Only 2 of them were on playing samples, and the
   other 5 were with the transport stopped.

## Commands run (EXIT codes as observed)

Round 2 (this session; logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-draw-notes-in-the-piano-roll-dro-3121c182d6f2.r2/logs`):
- `cmake --build build --target tripleoscillator -j4 > logs/build-1.log 2>&1; echo EXIT=$?` → `EXIT=0`
  (`Built target tripleoscillator`, `build/plugins/libtripleoscillator.so`)
- `cd tests && REPRO_N=2 REPRO_PHASE_S=60 python3 logs/repro_pianoroll.py ../build/zene > logs/repro-2.log 2>&1; echo EXIT=$?` → `EXIT=0`
- `repro-1` (same script, 30 s phases, before the plugin was built): `EXIT=0`, 0 late periods, but the
  instrument was "dummy", so it is not counted as evidence.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?` → `EXIT=0`, `RESULT: PASS` (all eight gates PASS).

Round 1: `analysis-3.log` (per-chunk split) → `EXIT=0`. `gates-1.log` → `EXIT=0`, `RESULT: PASS`.

No ctest was run, because no product or test code changed.

## Self-check

- Verdict with evidence: FALSE-POSITIVE. The code and contract references are above
  (`AudioEngine.cpp:1138-1147`, `:1226-1236`, `AudioEngineProfiler.cpp:46-50`,
  `RenderDiagnostics.h:94-97`). The reproduction is `repro-2.log`/`.jsonl`, with 0 late periods in
  120 s of real Piano Roll playback.
- *Each new test FAILS with the product change reverted, then PASSES restored:* not applicable. There
  is no product change (`git diff --stat 8e48d6bd35..HEAD` touches only this report), so there is no
  red/green pair. This is a claim-only closure, and independent QA can re-run `repro_pianoroll.py`.
- *Every acceptance criterion proven by a test you ran:* the criterion "playback runs with no late
  periods" was checked directly by `repro-2` (EXIT=0, `late count baseline=0 final=0 marks=0`).
- *Deterministic test:* no test was added. A wall-clock overrun count cannot be asserted
  deterministically without a known cause to inject.
- *Fix at the cause, callers and siblings checked:* no fix. I checked the measuring path end to end:
  `startPeriod` (`AudioEngine.cpp:1236`) → `finishPeriod` (`AudioEngineProfiler.cpp:46`) →
  `noteLatePeriod` (`AudioEngine.cpp:1138`) → `latePeriods()` reader
  (`ControlCommandsTrackLooks.cpp:220`).
- *No collateral damage / realtime / undo / control commands:* nothing changed outside this report.
- *Skips added to tests:* none.
- Proof manifest: `logs/proof.json`, with code-reference and log artifacts.
- Caveat (unverified): I cannot reproduce the sweep machine's exact load. The background late rate seen
  there after `save-reopen` could still have a cause inside the process, such as a per-project cost
  after a reload. That would be a different finding, about idle late periods after reopen. It is not
  Piano Roll playback, which is what this cluster claims.

Delegation: a Haiku agent built the `tripleoscillator` plugin target (build-1.log, EXIT=0) and ran the
repro (repro-2.log, EXIT=0). I re-read both logs and the jsonl myself; the numbers above are from my
read. Round 1 also used Haiku for the per-chunk sweep split. I did not use Sonnet or DeepSeek because
there was no fix or test to write.

## Other findings

- The sweep's perf sampler records only the cumulative late count, not the `cpu_load` late marks
  (`took_us`, `playing`). As a result, "late periods while playing" can count misses that happened
  while stopped. This is a harness limitation, outside the product.
- In chunk-01, misses begin after `save-reopen`, and they persist while stopped. That is worth a
  targeted look, with `late_periods.marks` captured: idle late rate after New → reopen compared with a
  fresh launch.
- chunk-01's master shows `clipped: true` with peak 3.0 during the Piano Roll step (the separate
  "audio-clipping on mixer" flag). It is unrelated to this cluster.
