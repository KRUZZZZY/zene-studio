FALSE-POSITIVE

# cluster gui-1203-session-launch-clips-from-the-session-vi-3121c182d6f2: "Session playback exceeded render-period deadlines"

gui-1203-session-launch-clips-from-the-session-vi-3121c182d6f2: FALSE-POSITIVE

## Verdict

The finding attributes nine late render periods during the sweep use
`a-session-view-clip-launch-grid` (run `m0-train-62`, chunk-01) to Session View clip playback.
The run's own data does not support that. The late-period counter is a wall-clock measurement
of the whole engine period. In this run it rose at a similar rate when the song was stopped and
nothing was launched, and it was flat for the first 346 s of the run (to t=1796319076), including heavier playback:

- From t=0 to t=346 s (uses `start` through `undo`) the run has **0** late periods, even though
  those uses include 109 playing samples. That playback included effects (`mixer`, `effect`,
  `undo` with engine_cpu 4–7 %).
- From `save-reopen` onwards the counter rose about once every 10–30 s **with the transport stopped**:
  `save-reopen` 2, `labels` 3, `explore` 4 (115 samples, none playing), `a-undo-redo-basic` 1,
  `a-piano-roll-note-entry` 5. That is 15 of the 17 late periods counted before the session use
  began. Two more came in the session use before playback started (late 18 and 19).
- 6 of the 9 late periods counted while playing in the session use (late 23–28, t=1406–1432)
  fell **after the sweep's last GUI interaction**: `shot-112.png`, mtime 1796319402.335.
  Nothing was being launched or stopped at that point, so the song and the launched cell were just playing.
- Engine load stayed low. During the session use's 67 playing samples, engine_cpu was 6–21 %,
  and the window showed `CPU 10–12%` (shot-108 and shot-112). The output device was
  **Dummy (no sound output)**: see the status bar of `shot-108.png` / `shot-112.png`. Dummy
  renders on a plain `QThread` started with the default (inherited, non-realtime) priority
  (`include/AudioDummy.h:93-95`, `start()`), and its loop is paced by `sleep_until`
  (`include/AudioDummy.h:103-123`).
- The process RSS swung between 300 MB and 50 MB in steady state with no project change (for
  example 305.8 → 65.1 MB during `loop`). That is the host reclaiming memory: the brief notes that several
  sessions share this machine's RAM. Preemption or page faults on a non-realtime render
  thread count as late periods. That is consistent with sporadic overruns at an average load of about 10 %.

A Session View code defect would show up as late periods tied to launch or stop actions, or as a
load increase. This run shows neither. There is no product defect to fix, so this report adds no
product change and no regression test. The same finding from the earlier sweep run `m0-train-58` was judged
FALSE-POSITIVE for the same reason:
`docs/qwen-fixes-2026-10/cluster-gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6.md`.

## Evidence

### 1. Timeline (from the run's own perf samples)

The sweep folder `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-62/chunk-01/`
was copied with `cp -p` (mtimes kept) into this run's log folder at `logs/evidence-chunk-01/`.
The copy contains `perf.jsonl`, `marks.jsonl`, `final.md`, `zene-log-tail.txt` and
`shot-103.png` to `shot-112.png`. The `perf.jsonl` sha256 is
`4bf0add52f20bc7d8c8b2283c832d6e12131024b0380a313377ea78e1a3d6c19`, identical to the original.
The analysis script is `logs/late-timeline.py`.

```
python3 -I late-timeline.py evidence-chunk-01 > 01-late-timeline.log 2>&1; echo EXIT=$?   (cwd = logs/)
EXIT=0
```

Excerpt of `logs/01-late-timeline.log` (use, playing samples, idle samples, late while playing, late while stopped):

```
loop 18 14 0 0
mixer 22 30 0 0
effect 22 0 0 0
undo 27 0 0 0
save-reopen 28 48 0 2
labels 0 13 0 3
explore 0 115 0 4
a-undo-redo-basic 0 16 0 1
a-piano-roll-note-entry 10 55 2 5
a-session-view-clip-launch-grid 67 20 9 2
...
idx=628 t=1796319361.167 use=a-session-view-clip-launch-grid playing=False engine_cpu=5 rss_mb=124.8 late=18
idx=633 t=1796319366.185 use=a-session-view-clip-launch-grid playing=False engine_cpu=7 rss_mb=124.2 late=19
idx=636 t=1796319369.195 use=a-session-view-clip-launch-grid playing=True engine_cpu=14 rss_mb=120.4 late=20
idx=651 t=1796319384.242 use=a-session-view-clip-launch-grid playing=True engine_cpu=9 rss_mb=107.3 late=21
idx=657 t=1796319390.304 use=a-session-view-clip-launch-grid playing=True engine_cpu=21 rss_mb=103.4 late=22
idx=673 t=1796319406.361 use=a-session-view-clip-launch-grid playing=True engine_cpu=9 rss_mb=66.1 late=23
idx=686 t=1796319419.403 use=a-session-view-clip-launch-grid playing=True engine_cpu=11 rss_mb=63.4 late=24
idx=690 t=1796319423.427 use=a-session-view-clip-launch-grid playing=True engine_cpu=8 rss_mb=63.4 late=26
idx=696 t=1796319429.440 use=a-session-view-clip-launch-grid playing=True engine_cpu=18 rss_mb=62.4 late=27
idx=699 t=1796319432.451 use=a-session-view-clip-launch-grid playing=True engine_cpu=11 rss_mb=62.4 late=28
```

The sweep agent's actions in this use come from `events.jsonl` (items 114–122), with each screenshot's mtime:
`seed scenes` → shot-105 (…349.7); `click 621 962` open the Clip Launcher → shot-106 (…356.5);
`click 1146 329` launch a cell → shot-107 (…363.5); `click 90 59` transport Play → shot-108
(…370.0, shows the playing `▶ S…wav` cell, `CPU 12%`, "Dummy (no sound output)"); `click 1141 362`
→ shot-110 (…382.5); `click 1140 297` → shot-111 (…396.8); the final `shot-112` (…402.3).
After that the sweep took no further GUI action, and late 23–28 were counted during plain playback.

### 2. What the counter measures (code)

- `src/core/AudioEngine.cpp:1226` takes `m_changeMutex` for the whole period in
  `AudioEngine::renderNextPeriod`. The profiler window closes at
  `src/core/AudioEngine.cpp:1311` (`m_profiler.finishPeriod`), and `noteLatePeriod()` runs at `:1312`.
- `src/core/AudioEngine.cpp:1138-1147` (`AudioEngine::noteLatePeriod`) compares the profiler's
  wall-clock `lastPeriodMicros()` with the period length and records a mark on every overrun.
  This happens whether or not the song plays: `m_periodSongPlaying` is only a tag on the mark. Any
  host preemption of the render thread or of the workers it waits on counts.
- `src/core/ControlCommandsTrackLooks.cpp:290` documents the counter as "the engine's deadline
  misses, not the audio device's xruns". The finding itself notes that it does not identify a slow stage.

### 3. Audio-thread audit of the session clip path

The Sonnet engineer did a read-only audit. I re-read the two entry points below.
- `src/core/Song.cpp:469-488`: the session block in `Song::processNextBuffer` runs
  `m_sessionScheduler.processAudio` and `audioRecorder().push`. It is documented as lock- and
  allocation-free, and that is guarded by `SessionSchedulerTest::audioThreadPathDoesNotAllocate`
  (`tests/src/core/SessionSchedulerTest.cpp:471`).
- The audit found no allocation, lock, wait or log on the per-period session path. It found only bounded scans of
  fixed `std::array` tables (64 active slots, 128 slot-content entries) and a drain of at most 256 queued commands per
  period. The GUI launch path (`session.launch_slot`) does not take the engine lock.
- Not audited: the MIDI-cell path into `Track::play`. It is the same pattern path the
  arrangement uses, so it is not specific to sessions.

## Why there is no regression test

No product code changed, because there is no defect to fix. A deterministic test would need a
session render path that deterministically exceeds its deadline, and neither the code nor the run
shows one. The proof manifest records `code-reference` and `log` artifacts, which is what the brief
asks for with a FALSE-POSITIVE verdict.

## Commands run (EXIT codes copied from this session's logs)

`logs/` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-launch-clips-from-the-session-vi-3121c182d6f2.r1/logs/`

- `cp -p <sweep chunk-01>/{perf.jsonl,marks.jsonl,final.md,zene-log-tail.txt,shot-103..112.png} logs/evidence-chunk-01/`
  The `sha256sum` values of the copy and the original `perf.jsonl` match (`4bf0add5…`).
- `python3 -I late-timeline.py evidence-chunk-01 > 01-late-timeline.log 2>&1; echo EXIT=$?` gave **EXIT=0**.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/02-feature-check.log 2>&1; echo EXIT=$?`:
  the result is in the Self-check below.
- No build or ctest was run: no product or test file changed.

Delegation: Sonnet did the read-only audit of the session clip-launch audio-thread path and the GUI
launch path (section 3). Haiku ran the gates (feature_check, then submit_check after the commit) and
reported the tables. I did the timeline analysis, the screenshot review and the verdict myself.

## Self-check

- **Regression test fails with the fix reverted and passes with it:** not applicable. The verdict is
  FALSE-POSITIVE, so no product file changed and there is no fix to revert. The only file in the
  commit is this report (`feature_check.py` header: "1 changed files").
- **Deterministic test, no wall-clock, sleeps or races:** not applicable, because no test was added. The evidence is
  a deterministic offline analysis of the recorded samples: `python3 -I late-timeline.py evidence-chunk-01`
  gave EXIT=0, and its output is in `logs/01-late-timeline.log` (sha256 `263e8241…6ef`).
- **Fix at the cause and complete, callers and siblings checked:** no product change was made. The
  siblings of the observed path were checked: the per-period session path (`src/core/Song.cpp:469-488`,
  guarded by `tests/src/core/SessionSchedulerTest.cpp:471`) and the counter (`src/core/AudioEngine.cpp:1138-1147`,
  `:1311-1312`). The same verdict was given for the same finding from run m0-train-58 (cluster gui-1201).
- **No collateral damage:** no product, test or data file changed, so project loading is unchanged.
  `feature_check.py` gave EXIT=0, `RESULT: PASS`, with all 8 gates PASS (`logs/02-feature-check.log`).
- **Code or contract that shows FALSE-POSITIVE:**
  - `src/core/AudioEngine.cpp:1138-1147`: the counter is a wall-clock overrun of the whole period,
    recorded whether or not the song is playing.
  - `src/core/ControlCommandsTrackLooks.cpp:290`: the contract states it counts "deadline misses, not the
    audio device's xruns".
  - `include/AudioDummy.h:93-95,103-123`: the sweep's Dummy backend renders on a default-priority
    `QThread` paced by `sleep_until`, so host preemption counts as late.
  - Run data, `logs/01-late-timeline.log`: 0 late periods in 109 playing samples for the first 346 s;
    15 late periods with the transport stopped before the session use; 6 of the session use's 9 playing-time
    late periods came after the sweep's last GUI action (shot-112, t=1796319402.335).
