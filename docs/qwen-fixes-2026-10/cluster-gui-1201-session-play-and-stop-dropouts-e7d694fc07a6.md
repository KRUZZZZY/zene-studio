NEEDS-CONTEXT

# gui-1201-session-play-and-stop-dropouts-e7d694fc07a6: Playback misses render-period deadlines

gui-1201-session-play-and-stop-dropouts-e7d694fc07a6: NEEDS-CONTEXT

No product code was changed. I found no code defect, and the recorded data cannot point to one.
The finding says the same ("these samples do not isolate which stage is slow"). The evidence below
matches a busy, paging, shared host driving an unprivileged Dummy-device render thread. Assigning
the late periods to playback code would need a capability that neither the build nor the sweep has
(see "What is missing").

## What the sweep measured

- The harness starts Zene on the Dummy device. It sets no realtime priority, nice level or cgroup
  (`ux-sweep/gui.py:218` `audiodev=H.DUMMY_DEVICE`; `control_socket_harness.py:187-192` writes an
  `lmmsrc.xml` with only `audiodev`; `control_socket_harness.py:257-259` uses a plain `Popen`).
  `uxperf.py:375-377` reads `late` from `mixer.cpu_load` → `late_periods.count`, a cumulative
  counter. `uxperf.py:513-519` adds up its increases while `playing`, and the threshold is
  `dropout_min: 2` (`uxperf.py:51`). These locations come from a Haiku read of the harness. I did
  not open those files myself.
- No buffer size is configured, so the period is `DEFAULT_BUFFER_SIZE = 256` frames
  (`include/AudioEngine.h:77`), about 5.3–5.8 ms.

## Evidence (file:line, and the perf log analysed in `logs/01-perf-analysis.log`)

1. **The measured window excludes lock waits.** `renderNextPeriod` takes `m_changeMutex` at
   `src/core/AudioEngine.cpp:1226`. The period timer starts later, at `src/core/AudioEngine.cpp:1236`
   (`m_profiler.startPeriod()`), and stops at `:1311` (`finishPeriod`). `noteLatePeriod` at
   `:1144-1146` compares only that span with the period length. A GUI edit that holds the engine lock
   therefore cannot produce a "late period". Each one is render work plus whatever the OS takes from
   the render and worker threads: preemption, page faults.
2. **The render thread has no realtime priority on this device.** `AudioDummy::startProcessingImpl`
   calls plain `start()` (`include/AudioDummy.h:93-95`), and its loop
   (`include/AudioDummy.h:103-121`) renders and then sleeps. It never drives a sound card, so no
   device deadline exists. The engine workers ask for `QThread::TimeCriticalPriority`
   (`src/core/AudioEngine.cpp:558`), which does nothing for an unprivileged SCHED_OTHER process on
   Linux.
3. **Periods go late with no playback running.** Across all 14 chunks of m0-train-58 there are 44
   late periods in 12010 idle samples, against 14 in 616 playing samples (`logs/01-perf-analysis.log`,
   line `TOTAL ...`). In chunk-01 itself, `late` went 0→1 at t=805.3, while notes were being drawn
   with `playing=false`. It went 3→4 at t=859.4, seven seconds after stop. An idle period does almost
   no render work (`engine_cpu` 1–3 %), yet it overran the whole 5.8 ms period.
4. **Average load is far below the deadline.** During the playing samples `engine_cpu` was 4–12 %,
   which is about 0.3–0.7 ms per 5.8 ms period. Each late period was therefore at least 8–20 times
   the average: a one-off stall, not steady algorithmic cost.
5. **The process was being paged out.** `rss_mb` started at about 298 MB (fresh start) and sat at
   31–55 MB through the play-and-stop window. Every chunk bottomed out at 20–33 MB
   (`logs/01-perf-analysis.log`). A Qt DAW with a TripleOscillator loaded does not fit in 30 MB of
   resident memory. The host was reclaiming its pages (this box runs several build sessions at once),
   and a render thread touching reclaimed pages blocks on page faults. That is exactly an occasional
   multi-millisecond overrun at idle and while playing.
6. **There is no per-stage record.** `AudioEngineProfiler::finishPeriod` keeps only the total of the
   last period (`src/core/AudioEngineProfiler.cpp:50`). The per-stage figures exist only as a 5 %
   exponential average (`:65`), and `LatePeriodLog::record` (`AudioEngine.cpp:1146`) stores tick,
   playing flag, time taken and period length, with no stage breakdown. So nothing recorded can say
   whether a late period was spent in note setup, instruments, effects or the mix.

## What is missing (why NEEDS-CONTEXT and not a fix)

- A code-level cause can only be named with one of two things. One is a late-period record that
  carries the four stage times of that period: a diagnostics feature that adds fields to
  `mixer.cpu_load`, not a bug fix. The other is a run on a host that is not paging, with a
  realtime-scheduled device. Neither exists here, and a wall-clock test on this box would measure
  the box, not the code. The required regression test cannot be deterministic for a timing symptom
  without a known slow stage.
- A policy decision for the sweep's owner: should the perf sweep count late periods on the Dummy
  device on a shared, paging host with a threshold of 2? Idle runs alone produce about 3 per chunk.
- I did not add mlock or realtime scheduling: that is a design decision with platform and permission
  effects, not a fix for this report.

## Commands run (EXIT codes)

- Perf analysis of `m0-train-58/chunk-*/perf.jsonl` (a python3 -I script reading the jsonl files),
  output to `logs/01-perf-analysis.log`: EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-play-and-stop-dropouts-e7d694fc07a6`: see the Self-check below.

No build, test or gate run was needed: no product or test file changed.

Delegation: Haiku read the sweep harness (run.sh, gui.py, control_socket_harness.py, session/uxperf.py)
and reported the audio device, launch command and how `late` and `playing` are sampled, with
file:line. Sonnet and DeepSeek were not used: no code or test was written, so there was nothing to
implement or build.

## Other findings

- `plugins/TripleOscillator/TripleOscillator.cpp` and the note-start path allocate on the audio
  thread in the period that starts a note. `tests/src/core/ArticulationPlaybackTest.cpp`
  (`anArticulationAddsNoAllocationOnTheAudioThread`) asserts that such a period allocates more than
  zero times. This is inherited LMMS behaviour. It does not explain the idle late periods above, but
  it is a realtime concern worth its own item.

## Self-check

Answers to submit_check.py (first run: `logs/02-submit-check.log`, EXIT=1; it passed the report and
`gates (feature_check.py)`. It failed "commits", "working tree clean" and "tests added or changed").

- **Regression test fails without the fix and passes with it:** not applicable. The verdict is
  NEEDS-CONTEXT and no product code changed, so there is no fix to revert. No test was added. A
  late-period symptom with no known slow stage can only be tested against the wall clock, which the
  rules forbid and which would measure this shared host rather than the code (evidence 3–5). That is
  why "tests added or changed" stays FAIL for this verdict.
- **Deterministic:** not applicable, since no test was written. The only analysis is a read of the
  recorded `perf.jsonl` (`logs/01-perf-analysis.log`, EXIT=0), which does not depend on timing.
- **Fix at the cause, callers and siblings consistent:** not applicable, since no product file
  changed. I checked the whole measured path: lock at `AudioEngine.cpp:1226` → timer
  `:1236`–`:1311` → `noteLatePeriod` `:1144-1146`, plus the Dummy device loop
  (`include/AudioDummy.h:93-121`).
- **No collateral damage:** nothing in product, saved data or loading changed. The commit adds only
  this report.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** neither verdict is claimed. The evidence for
  NEEDS-CONTEXT is in items 1–6 above (`AudioEngine.cpp:1226/1236/1311/1146`,
  `AudioDummy.h:93-95`, `AudioEngineProfiler.cpp:50/65`, and idle late periods 44/12010 against
  playing 14/616).
