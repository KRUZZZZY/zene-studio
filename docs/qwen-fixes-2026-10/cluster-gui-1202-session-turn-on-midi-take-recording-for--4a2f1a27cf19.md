FALSE-POSITIVE

# cluster gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19: "MIDI take recording misses render deadlines"

gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19: FALSE-POSITIVE

## Verdict

The finding says MIDI take recording caused the 2 late periods seen in sweep use
`b-record-midi-takes-on` (run m0-train-60, chunk-07). Luna suggested the audio thread waited on
the model-change mutex at `src/core/AudioEngine.cpp:1226`. Three pieces of evidence rule out both
the cause and the attribution:

1. **The late-period counter cannot see lock wait.** The counter measures time from after the
   lock is taken to the end of the render, so time spent waiting for the lock is not in it.
2. **MIDI take recording adds no measurable work to the render period.** On the audio thread it
   is one relaxed atomic store per period. The capture itself runs on the thread that delivers
   the MIDI, not the render thread, and it takes no lock and allocates nothing.
3. **The run's own timeline does not tie the late periods to recording or to notes.** The first
   late period came before any note was played. The second note caused none. Three of the
   chunk's seven late periods happened with the transport stopped and no recording at all.

The run used a shared machine (the sweep chunk ran next to other build sessions). Isolated late
periods at this rate are scheduling jitter in a wall-clock measurement, not a defect in MIDI take
recording. This report makes no product change and adds no regression test, because there is no
defect to fix. The precedent is the same verdict for the matching cluster
`gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6`
(docs/qwen-fixes-2026-10/cluster-gui-1201-session-launch-clips-from-the-session-vi-e7d694fc07a6.md).

## Evidence

### 1. The late counter excludes the mutex wait (code)

- `src/core/AudioEngine.cpp:1226`: `const auto lock = std::lock_guard{m_changeMutex};` is the
  lock the finding names.
- `src/core/AudioEngine.cpp:1236`: `m_profiler.startPeriod();` comes **after** the lock is taken.
  `include/AudioEngineProfiler.h:48-51`: `startPeriod()` is `m_periodTimer.reset();`.
- `src/core/AudioEngine.cpp:1311-1312`: `m_profiler.finishPeriod(...)` and then `noteLatePeriod()`.
  `src/core/AudioEngineProfiler.cpp:49-50`: `m_lastPeriodMicros = m_periodTimer.elapsed();`.
- `src/core/AudioEngine.cpp:1145-1146`: a period counts as late only when
  `m_profiler.lastPeriodMicros()` is over the period budget.

So a late period is wall time spent rendering, measured from after the lock is held. A wait on
`m_changeMutex` cannot raise the counter. Luna's hypothesis would show as a delayed period start,
which this metric does not measure.

### 2. What MIDI take recording puts on the audio thread (code)

- `src/core/Song.cpp:524`: `MidiTakeCapture::publishPosition(...)` runs once per period.
  `src/core/MidiTakeCapture.cpp:143-147` shows it is a single `g_position.store(..., std::memory_order_relaxed)`.
  It runs on every played period, whether or not a take is armed.
- `src/tracks/InstrumentTrack.cpp:563`: `m_midiTakeCapture.capture(event)` runs on the thread that
  delivers the MIDI event. For the on-screen keyboard that is the GUI thread
  (`src/core/Piano.cpp:102`, which uses the default `Source::External` from `include/MidiEvent.h:46`).
  `capture()` and `push()` (`src/core/MidiTakeCapture.cpp:72-115`) are lock-free and allocation-free.
  They are atomics on a ring allocated in advance by `arm()` (`src/core/MidiTakeCapture.cpp:48-58`,
  control thread).
- Draining (`MidiTakeRecorder::drain`, timer) and committing the take (`MidiTakeRecorder::finish`,
  after Stop) run on the main thread (`src/core/MidiTakeRecorder.cpp:101-110`, `drain` at `:164`, `finish` at `:173`). Neither
  takes `m_changeMutex` while a period renders.

The note that is heard comes from the same `processInEvent` note-on path that every live note
takes, armed or not (`InstrumentTrack::processInEvent`, `src/tracks/InstrumentTrack.cpp:553`). Arming adds nothing to that path
on the render side.

### 3. Timeline of the run (data)

The evidence was copied with `cp -p` (mtimes kept) into the run's log folder,
`logs/evidence-chunk-07/` (perf.jsonl, marks.jsonl, final.md, shot-41/48/49/50/51.png). The copies
hash identically to the originals: perf.jsonl sha256 `84f9d581…0f5cea3`, shot-49.png sha256
`9d0c57b4…bd8051a092`. Analysis script: `logs/late-timeline.py`.

```
cd /home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19.r1/logs && python3 -I late-timeline.py evidence-chunk-07 > 01-late-timeline.log 2>&1; echo EXIT=$?
EXIT=0
```

Excerpt of `logs/01-late-timeline.log` (sha256 `b779a4fb…0ed7b7`):

```
idx=417 t=1796217790.791 use=b-record-midi-takes-on playing=True engine_cpu=16 late 0->1
idx=419 t=1796217792.799 use=b-record-midi-takes-on playing=True engine_cpu=15 late 1->2
idx=556 t=1796217930.375 use=b-panel-scoped-shortcuts playing=False engine_cpu=2 late 2->3
idx=688 t=1796218062.533 use=b-modular-synth-instrument playing=False engine_cpu=3 late 3->4
idx=893 t=1796218268.356 use=b-piano-roll-draw-preview playing=False engine_cpu=9 late 4->5
idx=1084 t=1796218459.946 use=b-cpu-diagnostics-dialog playing=True engine_cpu=31 late 5->6
idx=1093 t=1796218469.192 use=b-cpu-diagnostics-dialog playing=True engine_cpu=5 late 6->7
mark b-record-midi-takes-on t=1796217719.371
shot-41 1796217720.816
shot-48 1796217785.217
shot-49 1796217793.393
shot-50 1796217803.396
shot-51 1796217812.351
samples=1172 playing_samples=47
```

The sweep agent's commands for this use (from `events.jsonl` in the run folder) were, in order:
arm (`click 933 632`), open the instrument (`dclick 348 260`), `click 1250 911`, **Record**
(`click 154 59` → shot-48), **note 1** (`click 745 694` → shot-49), **note 2** (`click 780 695`
→ shot-50), **Stop** (`click 122 59` → shot-51). Each command clicks and then takes a screenshot
in the same shell line. The mark→click→shot sequence that opened the use took 1.44 s
(`mark` 719.371 → shot-41 720.816), so a click lands under about 1 s before its screenshot.

- Recording started at t≈784.7 (sample 411 is the first `playing=True` sample; shot-48 is at 785.217).
- **Late period 1** fell in the sample window 789.79–790.79. Note 1 was clicked at about 792.4–793.4
  (shot-49 at 793.393). So the first late period came while the take was recording **with no note
  played and no GUI input**: the sweep agent was between commands.
- **Late period 2** fell in the window 791.80–792.80, around the first note.
- **Note 2** (about 802.4–803.4, shot-50 at 803.396) and **Stop** (shot-51 at 812.351) did not move
  the counter. It stays at 2 through sample 432 and until sample 556.
- Across the chunk, 3 of the 7 late periods (samples 556, 688 and 893) were counted with
  `playing=False`. That includes `b-panel-scoped-shortcuts`, which only opened a
  keyboard-shortcuts dialog. Two more came during `b-cpu-diagnostics-dialog`, plain playback with no
  take armed, which that sweep judged PASS.

The `engine_cpu` jump at the same samples (16, 15) fits one long period, not a sustained load.
The profiler's load is `m_cpuLoad = newCpuLoad * 0.1f + m_cpuLoad * 0.9f`
(`src/core/AudioEngineProfiler.cpp:57-58`). Going from about 2 to 16 needs one period at about 140% of
the budget (about 8 ms of a 5.8 ms period), and the next sample is back at 2.

## Commands and exit codes

| Command | EXIT |
|---|---|
| `python3 -I late-timeline.py evidence-chunk-07 > 01-late-timeline.log 2>&1` (in the log folder) | 0 |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/02-feature-check.log 2>&1` | see Self-check |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19 > logs/03-submit-check.log 2>&1` | see Self-check |

No build or ctest was run: this verdict changes no product code and adds no test.

Delegation: Haiku copied the sweep evidence with mtimes kept, wrote and ran `late-timeline.py`, and
hashed the copies. I read the code, read the timeline and decided the verdict. Sonnet and DeepSeek
were not used, because there was no fix or test to implement.

## Self-check

Gates, run in the log folder `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19.r1/logs`:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 02-feature-check.log 2>&1`: **EXIT=0**, `RESULT: PASS`. All 8 rows pass: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1202-session-turn-on-midi-take-recording-for--4a2f1a27cf19 > 03-submit-check.log 2>&1`: **EXIT=0**, `RESULT: PASS - submit`. It was run on the report commit before this section was added.

ASK items:
- *The regression test fails without the fix and passes with it.* Not applicable. This is FALSE-POSITIVE, so there is no product change and no test. No `fix.patch` was made and no build or ctest was run.
- *The test is deterministic.* Not applicable: no test was added. The evidence is code (file:line) and a script that only reads the recorded `perf.jsonl` (EXIT=0, above). It does no timing of its own.
- *The fix is at the cause and complete.* Not applicable: no product code changed. The only change is this report. I checked every path MIDI take recording has into the audio thread: `Song.cpp:524` (publishPosition) and `InstrumentTrack.cpp:563` (capture, which runs on the thread delivering the MIDI). I also checked the main-thread drain and commit (`MidiTakeRecorder.cpp:164`, `:173`). None takes `m_changeMutex` on the render thread or allocates there.
- *No collateral damage.* Nothing in the product changed, so project loading and saved data are untouched. No limit or check was added.
- *For ALREADY-FIXED or FALSE-POSITIVE, the code or contract that shows it:*
  - `src/core/AudioEngine.cpp:1226` (lock) comes before `:1236` (`m_profiler.startPeriod()`), and `:1145-1146` counts a late period only from `m_profiler.lastPeriodMicros()`. So the finding's mutex-wait cause cannot produce the counted late periods.
  - `src/core/Song.cpp:524` together with `src/core/MidiTakeCapture.cpp:143-147` is the whole per-period audio-thread cost of MIDI take recording: one relaxed store.
  - Data: `logs/01-late-timeline.log` shows late period 1 (window 789.79–790.79) before note 1 (shot-49 at 793.393), no late period for note 2 or for Stop, and 3 of the chunk's 7 late periods with `playing=False`.
  - Precedent: cluster gui-1201 (same finding shape), FALSE-POSITIVE.

## Other findings

- Not a defect, but it is why these findings keep recurring: the late-period counter is wall clock
  from `startPeriod()` to `finishPeriod()`. On a shared machine with the Dummy backend, OS
  preemption counts against the period. A sweep threshold of 2 late periods per use cannot tell
  jitter from a real stall. The sweep would need a per-period CPU-time measure (for example
  `CLOCK_THREAD_CPUTIME_ID` next to the wall clock) to attribute a late period to DSP work.
