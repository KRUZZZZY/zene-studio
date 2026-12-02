NEEDS-CONTEXT

# gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: Piano Roll playback misses render-period deadlines

gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6: NEEDS-CONTEXT

No product code was changed. The recorded samples hold only the running count of late periods. They do not
show how long each late period took or which render stage overran. They also tie the overruns to neither the
Piano Roll nor ReverbSC. A fix would be a guess, so this report names the missing context instead.

## What the finding claims

The `perf|a-piano-roll-note-entry|dropouts` row of sweep 050/m0-train-58 (chunk-01) counted 3 late periods
in 16 playing samples (threshold 2). Luna's root cause says outright: "The samples do not identify which
stage caused the overruns." It points at `src/core/AudioEngine.cpp:1242`. On this branch that location is
`AudioEngine::renderNextPeriod()`, `src/core/AudioEngine.cpp:1223-1316`.

## Evidence (all seen this session)

### 1. How a "late period" is measured

- `src/core/AudioEngine.cpp:1138-1147` (`noteLatePeriod`) records a late period when
  `m_profiler.lastPeriodMicros()` > the period length.
- `src/core/AudioEngineProfiler.cpp:48-50` (`finishPeriod`) sets `m_lastPeriodMicros = m_periodTimer.elapsed()`.
  That is **wall-clock** time from `m_profiler.startPeriod()` (`AudioEngine.cpp:1235`) to `finishPeriod`
  (`AudioEngine.cpp:1311`). Any time the OS spends running something else on that thread counts as render time.
- The engine keeps each late period's `took_us`, `period_us` and position in `LatePeriodLog`, and reports
  them as `late_periods.marks` from `cpu.load` (`src/core/ControlCommandsTrackLooks.cpp:221-235`). The sweep
  sampler saved only the `late` count. The keys of `chunk-01/perf.jsonl` rows are `t, use, rss_mb, threads,
  cpu, ping_s, playing, busy, engine_cpu, late, meters`, with no marks.

### 2. The sweep ran on the Dummy backend, on an ordinary-priority thread

- `chunk-01/events.jsonl`, use `start`: "The status bar identified Dummy as the active output."
- `include/AudioDummy.h:93-96` starts the render thread with plain `QThread::start()`, so it inherits the
  caller's priority and is not real-time scheduled. `include/AudioDummy.h:103-124` paces `renderNextPeriod()`
  with `sleep_until`. Nothing waits on a device deadline. On a host shared with other sessions' builds, the
  OS can run another process on this thread mid-period, and that time counts as late.

### 3. The overruns are not tied to the Piano Roll or to ReverbSC

Summarised from `chunk-01/perf.jsonl`, grouped by use. `late` is a cumulative counter:

| use (in order) | samples | playing samples | `late` from -> to |
|---|---|---|---|
| notes (first note entry, stopped) | 53 | 0 | 0 -> 1 |
| play-stop | 42 | 16 | 1 -> 4 |
| meters | 11 | 10 | 4 -> 5 |
| seek | 17 | 17 | 5 -> 5 |
| loop | 49 | 25 | 5 -> 6 |
| tempo | 37 | 37 | 6 -> 7 |
| audio-import ... a-export-wav-render (incl. `effect`, where ReverbSC was added) | 434 | 1 | 7 -> 7 |
| **a-piano-roll-note-entry** | 69 | 16 | 7 -> 10 |
| a-session-view-clip-launch-grid | 202 | 202 | 10 -> 12 |

- Seven late periods were counted **before** ReverbSC existed. The `effect` use, which added ReverbSC to
  Master (`events.jsonl`), started at t=1796147111, after play-stop, meters, loop and tempo had already
  counted theirs.
- Within `a-piano-roll-note-entry`, the note-entry phase (samples 654-706, 52 s, stopped) counted **0**
  late periods. The 3 came during playback, at +5 s, +6 s and +10 s after Play (samples 712, 713, 717), with
  `engine_cpu` = 3, 4, 4 % and process `cpu` about 20-23 %. Playback of a TripleOscillator track and the
  Piano Roll editing are not distinguished by anything in the samples.
- The other playing uses count late periods at the same sporadic rate, about 1 per 10-40 s of playback,
  with no Piano Roll open. The sweep's own `PERF.md` flags `play-stop` and
  `a-session-view-clip-launch-grid` for dropouts too.

### 4. Why no code defect can be named from this

A sporadic period taking more than 25x the mean render time (3-4 % mean) can come from OS preemption of the
non-RT Dummy thread on a loaded host (point 2). It can also come from an engine-wide stall, such as a
worker-thread wait or an occasional allocation in a play handle. The samples cannot tell these apart: no
`took_us`, no stage breakdown, no host load. The engine-wide stall would not be Piano Roll specific
(point 3). Changing the render path without knowing the stage would be a guessed fix, which the brief
forbids.

## The missing context (what would settle it)

1. The `cpu.load` `late_periods.marks` (`took_us`, `period_us`, `position`, `playing`) captured next to each
   perf sample, so a late period shows its size and song position.
2. A per-stage time for the late period (note setup / instruments / effects / mix). Stage timing is not
   recorded per mark today, so adding it is a diagnostics feature, not a bug fix.
3. The same use rerun on a real-time backend (JACK/ALSA with an RT-priority thread), or on an unloaded host,
   to separate OS preemption from engine work.

## Commands run (EXIT codes as seen)

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-draw-notes-in-the-piano-roll-dro-e7d694fc07a6`
  > logs/submit-check-1.log, before the report: EXIT=1. FAILs were: no commit, report missing, no
  Self-check, tests added or changed. Gates: PASS.
- The same command after committing this report, > logs/submit-check-2.log: EXIT=1. PASS: commits on the
  branch, working tree clean, report, gates (feature_check.py). The only FAIL is `tests added or changed`. The
  script exempts only `ALREADY-FIXED|FALSE-POSITIVE` verdicts from that item (`submit_check.py:146-148`), not
  NEEDS-CONTEXT. With no cause identified there is no bug to regress, and the existing late-period contract is
  already covered by `tests/src/core/TrackSynthesisLoadTest.cpp:208-268`. A test that passes both before and
  after would only satisfy the script, and relabelling the verdict would misreport it. So this FAIL is left
  standing on purpose and is reported here.
- The read-only analysis of `chunk-01/perf.jsonl`, `events.jsonl` and `results.jsonl` used `python3 -I`
  scripts that read those single files. Results are in the table above.
- No build or ctest run: no product or test file was changed.

## Self-check

- **Regression test fails without the fix and passes with it:** not applicable. The verdict is NEEDS-CONTEXT
  and no product file changed (`git diff` against the base touches only this report), so there is nothing
  to regress. Adding a test that passes before and after would prove nothing.
- **Test is deterministic:** not applicable, because no test was added. For the record, a test for this
  area would need injected period timings, not wall-clock time. `MicroTimer` in `AudioEngineProfiler` is
  wall-clock, which is part of why the sweep's count cannot be pinned to a cause.
- **Fix at the cause and complete:** no fix was made, because the cause is not identified (Evidence 4).
  Callers checked for the measurement: `noteLatePeriod` is called only from `renderNextPeriod`
  (`src/core/AudioEngine.cpp:1312`), and `lastPeriodMicros` is read only there (`AudioEngine.cpp:1145`).
- **No collateral damage:** no product, project-format or test file changed, so old projects and saved data
  load exactly as before. No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE code reference:** the verdict is neither. The code that bounds what the
  finding can show is `src/core/AudioEngineProfiler.cpp:48-50` (wall-clock period time),
  `include/AudioDummy.h:93-124` (non-RT Dummy render thread) and
  `src/core/ControlCommandsTrackLooks.cpp:221-235` (the per-mark detail the sweep did not capture).

Delegation: none. The work was reading one perf log and five short code ranges, with no build, test or edit
to hand off. Writing a request would have cost more than the reads.

## Other findings

- The same chunk flags `audio-clipping` on `a-piano-roll-note-entry` (master held peak 0.883 -> 1.278). This
  is a level or gain question, separate from deadline misses, and was not investigated here.
- The sweep's `meters` use was NOT-TESTED and `play-stop` reports `audio-silence` (`PERF.md`). These are
  unrelated to this cluster.
