NEEDS-CONTEXT

# cluster gui-1203-session-draw-notes-in-the-piano-roll-dro-3121c182d6f2: "Piano Roll playback misses the render deadline"

Verdict: NEEDS-CONTEXT. The engine did record late periods during the sweep, but the evidence does not
tie them to Piano Roll playback or to any render stage. No product code was changed. Finding a defect
would need a per-mark stage attribution captured on an unloaded machine, which this run did not have.

## What the finding points at

- `src/core/AudioEngine.cpp:1138-1147` `AudioEngine::noteLatePeriod()` records a mark when
  `m_profiler.lastPeriodMicros()` exceeds `1e6 * m_framesPerPeriod / rate`. This only *measures* a miss.
  It has no defect of its own: it skips exports and a zero rate (`:1143`) and does not allocate or lock
  (`LatePeriodLog::record`, `src/core/RenderDiagnostics.cpp:66-74`, writes relaxed atomics into a
  fixed slot ring).
- `src/core/AudioEngineProfiler.cpp:46-50` `finishPeriod()` takes `periodElapsed` from
  `m_periodTimer.elapsed()`, which is wall-clock time. A period in which the render thread was preempted
  by another process counts as "late" even when the render work itself was cheap. The sweep ran on a
  machine shared with other sessions' builds.
- `src/core/ControlCommandsTrackLooks.cpp:221-235` `cpu.load` exposes each mark's `took_us`,
  `period_us`, `tick` and `playing`. The sweep's perf sampler stored only the running `count`
  (perf.jsonl key `late`), so no mark from the failing run survives. The finding itself says the
  measurement "does not identify which render stage caused them".

## Evidence that the misses are not specific to Piano Roll playback

Source: `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-62/chunk-*/perf.jsonl`
(the samples the finding cites). Each late-counter increment is attributed to the playing state of the
sample that observed it. The analysis is saved in the log folder as `analysis-3.log`.

```
chunk-01 playing_samples 214 late_playing 11 stopped_samples 488 late_stopped 17
chunk-06 playing_samples 0 late_playing 0 stopped_samples 931 late_stopped 30
chunk-08 playing_samples 335 late_playing 2 stopped_samples 1317 late_stopped 18
chunk-12 playing_samples 0 late_playing 0 stopped_samples 978 late_stopped 6
TOTAL playing_samples 905 late_playing 20 stopped_samples 11959 late_stopped 134
```

1. 134 of the sweep's 154 late periods (87%) happened with the transport **stopped**. Chunk-06 had 30
   late periods and no playback at all.
2. In chunk-01 (the finding's chunk), the counter stayed at 0 for the first 343 samples, which
   included 137 samples of playback with notes (`play-stop`, `meters`, `seek`, `loop`, `mixer`,
   `effect`, `undo`). The first miss is at sample 344, during `save-reopen`. From then on, misses
   arrive every 2-42 s, playing or not (samples 344, 376, 394, 396, 428, 455, 497, 499, 516 were all
   stopped, before the Piano Roll step began).
3. The Piano Roll step (`a-piano-roll-note-entry`, samples 551-615) had 7 late periods. Only 2 of them
   (samples 600 and 608) fell on playing samples, and both of those samples also carry
   `"clipped": true` with peak 3.0 on the master from other tracks in the session. The other 5 were
   with the transport stopped.
4. Chunk-08 played for 335 samples with only 2 late periods, so normal playback does not reliably
   produce misses.

Conclusion: the deadline misses are a background rate that started after the save/new/reopen step in
chunk-01 (process CPU and idle `engine_cpu` were also higher from then on). Wall-clock preemption on a
shared box would explain them, and so would an unknown per-project cost after reload. Piano Roll
playback does not explain them. With only a cumulative count and no `took_us` or stage per mark,
"which stage" cannot be decided. Any fix I wrote would be a guess, and a deterministic red/green
regression test cannot be written for a wall-clock jitter count.

## Context needed to make this actionable

- A capture of `cpu.load` → `late_periods.marks` (`took_us`, `period_us`, `playing`, `tick`) together
  with the per-stage detail loads, sampled right after each increment, ideally on an unloaded machine
  or with the render thread at realtime priority.
- A repro that runs save → New project → reopen and then compares the idle late rate with a fresh
  launch. In chunk-01, that sequence is where misses begin.

## Commands run (EXIT codes as observed)

- `python3 -I -c '<per-chunk late-period split, playing vs stopped>' > logs/analysis-3.log 2>&1; echo EXIT=$?` → `EXIT=0`
  (two earlier attempts, analysis-1 and analysis-2, exited 1 on malformed/null `late` values in other
  chunks; the script was corrected to skip them, and the stale logs were removed)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` → `EXIT=0`,
  `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures: exit 0; complexity and file-length: no new item in your files)

No build or ctest was run: no product or test code was changed, so there is nothing to build or regress.

## Self-check

- Verdict with evidence: NEEDS-CONTEXT. Evidence is in perf.jsonl (paths above), analysis-3.log, and
  the code at `src/core/AudioEngine.cpp:1138-1147`, `src/core/AudioEngineProfiler.cpp:46-50` and
  `src/core/ControlCommandsTrackLooks.cpp:221-235`.
- Regression test: none. No fix was made, so there is no red/green pair. Timing misses are
  wall-clock and cannot be asserted deterministically without a known cause.
- Product files changed: none. Only this report was added.
- Realtime / undo / control commands: untouched.
- Skips added to tests: none.
- Proof manifest: not required for NEEDS-CONTEXT (per the brief).

Completion check (`python3 .../qwen/submit_check.py <worktree> <unit> > logs/submit-1.log 2>&1; echo EXIT=$?` → `EXIT=1`):
PASS on commits, clean tree, report and gates. FAIL on **"tests added or changed"**. The check only
exempts claim-only verdicts that match `ALREADY-FIXED|FALSE-POSITIVE` (submit_check.py:146-149).
NEEDS-CONTEXT is not matched, and this verdict has no product change to test. A test added now would
pass without any fix, which is exactly the "wrong test" the brief forbids, so I left this FAIL standing
rather than pad it. It clears once someone supplies the context above and a real fix lands with its
red/green test.

ASK items:
- *Regression test fails with the product change reverted, passes with it:* not applicable. There is
  no product change (`git diff --stat 8e48d6bd35..HEAD` touches only this report).
- *Test is deterministic:* not applicable, no test. This is also why the verdict is NEEDS-CONTEXT: the
  only signal is a wall-clock overrun count (AudioEngineProfiler.cpp:49), which a deterministic test
  cannot reproduce without a known cause to inject.
- *Fix at the cause, callers and siblings checked:* no fix. I checked the measuring path end to end:
  `noteLatePeriod` (AudioEngine.cpp:1138-1147) → `LatePeriodLog::record` (RenderDiagnostics.cpp:66) →
  the `cpu.load` reader (ControlCommandsTrackLooks.cpp:221-235). It measures correctly. The missing
  piece is attribution data, not a code defect I could identify.
- *No collateral damage:* nothing changed. No product, test, project or serialisation file was touched.
- *ALREADY-FIXED / FALSE-POSITIVE code reference:* not those verdicts. The code references for the
  NEEDS-CONTEXT reasoning are listed above.

Delegation: a Haiku agent computed the per-chunk playing/stopped late-period table across all 14
chunks and checked PERF.md, perf-summary.json and sweep.log for audio-device and period-size data
(there was none). I re-ran the split myself into analysis-3.log, and its numbers match Haiku's.
I did not use Sonnet or DeepSeek because there was no fix or test to write.

## Other findings

- The sweep's perf sampler records only the cumulative late count. It does not record the `cpu.load`
  late marks (`took_us`, `playing`), so "late periods while playing" may count misses that happened
  just before Play. This is a harness limitation, outside the product.
- chunk-01's master shows `clipped: true` with peak 3.0 during the Piano Roll step (another sweep
  flag, "audio-clipping on mixer"). It is unrelated to this cluster.
