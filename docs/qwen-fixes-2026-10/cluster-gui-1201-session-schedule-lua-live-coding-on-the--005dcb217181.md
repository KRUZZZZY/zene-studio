FALSE-POSITIVE

# Cluster gui-1201-session-schedule-lua-live-coding-on-the--005dcb217181

Finding: "Scheduled Lua can cause late render periods" (`src/core/ScriptEngine.cpp:422`).
Luna's root cause: each livecode fire runs `runString` -> `runOnWorker`, and the caller-side wait
"can contend with the realtime renderer".

Round 1 argued only from code structure and was sent back because it did not rule out contention from
the worker's per-fire work (a new `lua_State` and its allocations at `ScriptEngine.cpp:106`, dispatched
at `:407` while `:422` waits). This round measures it, against a control, on the real binary.

No product code was changed. The verdict is FALSE-POSITIVE: with the scheduled script firing, the engine
recorded no late periods, and the sweep's own late periods match baseline noise.

## 1. Direct A/B experiment (real `build/zene`, headless, dummy audio device)

What a "late period" is: `AudioEngine::noteLatePeriod` (`src/core/AudioEngine.cpp:1138-1146`) counts a render
period whose own render time (`m_profiler.lastPeriodMicros()`) exceeded the period length, and
`mixer.cpu_load` reports it as `late_periods` (`ControlCommandsTrackLooks.cpp:221-235`, count + marks with tick
and took_us). So it only moves if the render thread itself is preempted or slow.

Driver: `.../r2/logs/ab_late.py`, built on `tests/control_socket_harness.py`. It starts a fresh
instance per trial and plays the transport for 20 s. Trials alternate baseline and scheduled
(`livecode.schedule` hook `beat`, source `local x = 1 + 1`, the finding's script). A beat fires 4x as often as the
finding's bar hook (~2.3 fires/s at the default 140 bpm), so it is a stress variant, not a replay.
It then reads `mixer.cpu_load` and `livecode.get_state`.

Machine state: `uptime` showed load average 16.99 / 19.32 / 20.40 on 20 CPUs, so the box was saturated by
other sessions, which is the condition under which a competing worker thread would cause late periods.

Result (`ab-run.log`, EXIT=0):

| arm | trials x secs | late periods | fires | script errors |
|---|---|---|---|---|
| baseline (no schedule) | 10 x 20 s = 200 s | 0 | 0 | 0 |
| scheduled every beat | 10 x 20 s = 200 s | 0 | 460 | 0 |

460 fires, each building and closing a Lua state, produced no late period in the scheduled arm. Zero late
periods in 200 s means there is no fire-correlated mark to attribute either.

Limits: this project had no instrument tracks, unlike the sweep session (which sat near 20% CPU), and the
dummy device is not a hardware device. It shows the per-fire worker cost does not make the renderer late
on a saturated host; it does not show that a hardware xrun can never happen.

## 2. The sweep's own samples against a baseline

`perf.jsonl` of every sweep run under `.../ux-sweep/session/runs/*/chunk-*/` (read this session). I summed
the increases of the cumulative `late` counter over samples with `playing: true`.

- All runs and views: 43 late increments over 1497 playing samples (~2.9% of playing seconds), with no livecode
  schedule active in most of them.
- Views that are not livecode, and have playing seconds and late increments, include `a-piano-roll-note-entry`
  6 in 67 and `b-session-land-to-arrangement` 4 in 17. The livecode panel is not special.
- The same `a-livecode-panel` use in the five runs that have it: train-55 0 in 8, train-56 0 in 23,
  train-57 2 in 11, train-58 0 in 8, train-59 0 in 8. That is 2 late in 58 playing seconds, and all 2
  fell in the one run the finding quotes. Identical scenario, same code, 0 in the other 47.
- In train-57 the second `late` increment came at sample 533, the third at sample 544 while the use label
  was `a-session-tuning-menu`.

The samples carry no fire timestamps, so I cannot say which second each fire fell in. I do not claim to
have attributed the two late periods to anything. They are inside the baseline rate and are not repeatable.

## 3. Code reasoning (supporting; not the basis of the verdict)

- `ScriptEngine.cpp:422-429`: the wait is `m_applyRequest.tryAcquire(1, 2)`, a timed semaphore wait, not a spin.
  The caller is the poll `QTimer` (`ScriptClock.cpp:252-254`), a Qt event-loop thread.
- No render-path file references `ScriptEngine` (search of `src/`: only `Script*.cpp`, `ControlCommands{Livecode,Script}.cpp`,
  `ControlRegistryRegistrations.cpp`, `main.cpp`, `LivecodePanel.cpp`, `MainWindow.cpp`, `ScriptBudgetAction.cpp`),
  so no lock or queue is shared with the renderer.
- Per-fire allocation (`ScriptEngine.cpp:106`) is on the worker thread. The renderer's allocator use is a separate
  property (glibc per-thread arenas); I did not verify allocator contention with TSan, which does not run on
  this box. Section 1 is the measured evidence on that point.

## Commands run (from the worktree)

- `QT_QPA_PLATFORM=offscreen python3 -I .../r2/logs/ab_late.py build/zene $PWD/tests 1 1 > ab-smoke.log` EXIT=0
  (driver smoke test: 1 s per arm, 2 fires, no error).
- `QT_QPA_PLATFORM=offscreen timeout 2400 python3 -I .../r2/logs/ab_late.py build/zene $PWD/tests 20 10 > ab-run.log` EXIT=0
  (table in section 1).
- A read-only `python3 -I` summary over the sweep `perf.jsonl` files (section 2).
- `python3 .../submit_check.py ...`: see `submit-1.log` in the r2 log folder.

No build and no test was added or run, because nothing in the product changed.

## Self-check

- Regression test fails without the fix and passes with it: not applicable, no product change (FALSE-POSITIVE).
  The evidence is the A/B run above, EXIT=0, 0 late in 460 fires.
- Deterministic test, no timing: no test was added. The A/B experiment is wall-clock based, so it is evidence
  for the verdict, not a gate.
- Fix at the cause, callers and siblings checked: nothing was changed. The callers of `runString`/`runOnWorker`
  are `ScriptClock::runEntry` (`ScriptClock.cpp:386`) and `script.run` (`ControlCommandsScript.cpp:230`).
- No collateral damage: no product file changed.
- File:line for the verdict: `AudioEngine.cpp:1138-1146` (what late means), `ScriptEngine.cpp:422-429`,
  `ScriptClock.cpp:252-254,386`, plus the measured table in section 1.

Delegation: none. The experiment was a single driver script I wrote and ran myself, and no build or test run
existed to hand to Haiku because nothing in the product changed.

## Other findings

- The sweep's `perf.jsonl` has no per-fire timestamps and no `mixer.cpu_load` late-period marks (which carry
  tick and took_us), so a future late-period finding from the sweep cannot be attributed to a UI action.
  Recording the marks would make the next one decidable.
