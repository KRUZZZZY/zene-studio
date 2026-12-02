FALSE-POSITIVE

# cluster gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6: "Session clip playback misses render deadlines"

gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6: FALSE-POSITIVE

## Verdict

The finding blames the two late periods recorded during the sweep use
`a-session-view-clip-launch-grid` on Session View clip playback. The run's own data rules that out.
Both late periods were counted **before any clip was assigned or launched**, while the
arrangement was still playing from the previous use (`a-piano-roll-note-entry`). The engine load
was 3% of the period at the time. The output was the Dummy backend on a shared machine. After the
clip was launched, played and stopped, the counter did not move: zero late periods from
t=1500.513 to the end of the use at t=1673.859. That window covers the launch at about t=1606 and
the Stop at about t=1623. There is no defect in session clip playback to fix, so this report adds
no product change and no regression test.

## Evidence

### 1. Timeline: the late periods come before the launch

Source: the sweep run `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/chunk-01/`.
It contains `perf.jsonl` (one sample per second), `marks.jsonl`, the `events.jsonl` agent command
list, and `shot-NN.png` files, each with an mtime equal to the moment its step was captured.
In round 2, `perf.jsonl`, `marks.jsonl`, `final.md` and `shot-82.png`…`shot-99.png` were copied
with `cp -p` (mtimes kept) into this run's log folder at `logs/evidence-chunk-01/`, so the proof
lies inside the run. The copies hash identically to the originals: `perf.jsonl` sha256 `113e5c0c…0bee3`,
`shot-97.png` sha256 `51f021a3…93db7`. I wrote the analysis script `logs/late-timeline.py` and ran it
on the copies:

```
python3 -I logs/late-timeline.py logs/evidence-chunk-01 > logs/01-late-timeline.log 2>&1; echo EXIT=$?
EXIT=0
```

Its output is byte-identical to the round-1 run on the original folder (`diff` reported no
differences; sha256 `08d65cdc…5cf8e` both times).

Excerpt of `01-late-timeline.log`:

```
idx=724 t=1796147471.466 use=a-session-view-clip-launch-grid playing=True engine_cpu=3 late=11
idx=753 t=1796147500.513 use=a-session-view-clip-launch-grid playing=True engine_cpu=3 late=12
shot-83 1796147471.652   (step 1: `click 614 962`, open the Clip Launcher)
shot-86 1796147501.113   (step 4: `click 735 516`, the grid-sizing dialog)
shot-96 1796147595.937   (pattern assigned to the slot)
shot-97 1796147606.088   (`click 674 263`: Pattern 0 launched; the screenshot shows the playing slot, CPU 2%, "Dummy (no sound output)")
shot-99 1796147623.682   (`click 669 296`: Stop)
session use samples: 202, first t=1796147470.464, last t=1796147673.859
```

- Late period 11 fell in the sample window 1470.46–1471.47, which is the first action of the use
  (opening the Clip Launcher panel, a GUI action). Late period 12 fell in 1499.5–1500.5, during the
  grid-sizing step. In `final.md` the sweep agent records that the slot was launched only near the
  end of its steps (shots 96–99).
- `playing=True` across the 202 samples is the **song transport** that was already running from
  the piano-roll use (samples 712–723 are `playing=True` too). It is not clip-launcher playback.

### 2. The late-period rate does not depend on the workload

From the same log, late periods per use while playing:

```
play-stop: 3 late / 16 playing samples
meters: 1 late / 10 playing samples
loop: 1 late / 25 playing samples
tempo: 1 late / 37 playing samples
a-piano-roll-note-entry: 3 late / 16 playing samples
a-session-view-clip-launch-grid: 2 late / 202 playing samples
```

The session use has the **lowest** rate in the run. Two other late periods (idx 62 `notes` and
idx 116 `play-stop`) were counted with `playing=False`, so the counter also ticks while the
transport is stopped. The recorder's `engine_cpu` was 2–3% for 185 of the 202 session samples.
This pattern is sporadic wall-clock overruns from scheduling on a loaded, shared host running the
Dummy backend. It is not a cost that clip playback adds.

### 3. What the counter measures (code)

- `src/core/AudioEngine.cpp:1226` takes `m_changeMutex`. The profiler window then opens at
  `src/core/AudioEngine.cpp:1236` (`m_profiler.startPeriod()`) and closes at
  `src/core/AudioEngine.cpp:1311` (`m_profiler.finishPeriod`). `noteLatePeriod()` at
  `src/core/AudioEngine.cpp:1312` compares that wall-clock span with the period length
  (`src/core/AudioEngine.cpp:1144-1146`). It records every period, whether or not the song is
  playing (`m_periodSongPlaying` is only a tag on the mark). Any preemption of the render thread
  or of a worker it waits on (`startAndWaitForJobs`, `src/core/AudioEngine.cpp:1118`, `:1157`) by
  the host counts as a late period.

### 4. Audio-thread audit of the session-launch playback path

A read-only audit of the per-period session path (done by the Sonnet engineer; I re-read the
two entry points it cited) found no allocation, lock, wait, log or queued emit:
- `src/core/Song.cpp:475-488`: `Song::processNextBuffer` calls `m_sessionScheduler.processAudio`
  and then `audioRecorder().push`, which is one atomic load while nothing is recording. The comment
  at `src/core/Song.cpp:474` points to the existing guard test
  `SessionSchedulerTest::audioThreadPathDoesNotAllocate`.
- `src/core/SessionScheduler.cpp:470-482`: `processAudio` runs bounded loops over `std::array`
  members, drains a fixed SPSC command queue (`drainCommands`, `:334`; POD commands), and
  publishes through relaxed/release atomics.
- `src/core/SessionAudioCells.cpp:109`: `SessionCellPlayHandle::play` fills, looks up and copies
  frames, with no resampling or allocation. Loading, resampling and warping clips
  (`sessionaudio::prepare`, `include/SessionAudioCells.h:102`) happens on the model thread, from
  `src/core/SessionPlayback.cpp:217`.
- Not audited: the MIDI-cell path into `Track::play` and note-play-handle creation
  (`src/core/Song.cpp:683`). It is the same pattern path the arrangement uses, so it is not
  specific to sessions.

This matches the timeline: launching and playing the clip added no late period.

## Why there is no regression test

No product code changed: there is no defect to fix. A test would need a session-clip render path
that misses its deadline, and the run shows none (zero late periods from launch through Stop).
The proof manifest records `code-reference` and `log` artifacts instead, as the brief requires for
a FALSE-POSITIVE verdict.

## Commands run (all EXIT codes copied from this session's logs)

Round 2 (`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6.r2/logs/`):
- `python3 -I logs/late-timeline.py logs/evidence-chunk-01 > logs/01-late-timeline.log 2>&1; echo EXIT=$?` gives **EXIT=0**
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/02-feature-check.log 2>&1; echo EXIT=$?` gives **EXIT=0**, `RESULT: PASS`. Every gate passed: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files").

Round 1 (`logs/` = `…/gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6.r1/logs/`):
- `python3 -I logs/late-timeline.py /home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-58/chunk-01 > logs/01-late-timeline.log 2>&1; echo EXIT=$?` gives **EXIT=0**
- `feature_check.py` gives **EXIT=0**, `RESULT: PASS` (all 8 gates).
- `submit_check.py` gives **EXIT=0** after the commit, `RESULT: PASS - submit`. The proof review then
  bounced the round, because two manifest artifacts pointed outside the run folder. Round 2 fixes
  this as described in section 1.
- No build or ctest was run in either round: no product or test file changed.

## Self-check

- *Regression test fails with the product change reverted and passes with it:* not applicable.
  The verdict is FALSE-POSITIVE, so there is no product change and no test (submit_check:
  "claim-only closure"). Evidence for the verdict is in sections 1-4 above.
- *Test is deterministic:* not applicable, since no test was added. The verdict rests on recorded
  data (`perf.jsonl` sha256 `113e5c0c7ca8ba0ae64a10a253d403e474e34749ebe1e4f9850c1b3e5e00bee3`)
  and screenshot mtimes. No timing was measured in this session.
- *Fix at the cause and complete, callers and siblings consistent:* not applicable, since no code
  changed. The session per-period path (`src/core/Song.cpp:475-488`,
  `src/core/SessionScheduler.cpp:470-482`, `src/core/SessionAudioCells.cpp:109`) was audited and
  is realtime-safe.
- *No collateral damage:* the only change is this report file. No product, test, save-format or
  gate file was touched (`git show --stat` of the commit).
- *FALSE-POSITIVE evidence (file:line / contract):* the late-period counter
  (`src/core/AudioEngine.cpp:1138-1147`, called at `:1312`, profiler window `:1236`-`:1311`) counts
  every over-length period, playing or not. In this run both increments in the session use came at
  t=1471.466 and t=1500.513. The clip launch came at about t=1606 (`shot-97.png` mtime
  1796147606.088, sha256 `51f021a3...93db7`), and there were zero late periods from 1500.513 to the
  end of the use (1673.859). The session use's late rate (2/202) is the lowest in the run, and late
  periods were also counted while stopped (idx 62, idx 116).

## Other findings

- About 12 late periods over the roughly 15-minute run (`01-late-timeline.log`), spread across
  unrelated uses and also counted while stopped. Finding their cause (host scheduling, worker
  wake-up latency in `startAndWaitForJobs`, or the Dummy backend's pacing) needs per-stage timing
  of each late period. The current mark (`LatePeriodLog::Mark`, `src/core/RenderDiagnostics.cpp:66`)
  stores only the total time. That is a profiling/diagnostics question for the sweep owner, not a
  session-clip defect. I did not change anything for it here.
- The sweep agent marked this use NOT-TESTED in `final.md` ("Pattern 0 was not established as
  containing audible material"), yet the perf recorder still raised a FAIL for the use's whole
  time window. The perf check attributes late periods to a use by time window, not by the
  feature exercised.

Delegation: Sonnet audited the session-launch audio-thread path for realtime violations (read-only, result in section 4). Haiku ran feature_check.py and reported its table, which I re-read from `02-feature-check.log`. DeepSeek was not used, because there was no mechanical edit or build to hand off. I did the diagnosis, the timeline analysis and the report myself. In round 2, Haiku re-ran `feature_check.py`. The rest of round 2 (copying the evidence into the run folder, re-running the script, fixing the report paths) was a handful of shell commands, smaller than writing a request, so I did it myself.
