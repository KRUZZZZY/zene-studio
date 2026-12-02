FALSE-POSITIVE

# Cluster gui-1201-session-schedule-lua-live-coding-on-the--005dcb217181

Finding: "Scheduled Lua can cause late render periods" (`src/core/ScriptEngine.cpp:422`).
Luna's root cause: the livecode timer calls `runString` per boundary fire, `runOnWorker`
waits in a caller-side loop, and that "can contend with the realtime renderer".

No code change was made. The cited mechanism cannot touch the render path, and the sweep's
own samples do not tie the late periods to the livecode fires.

## Code evidence

1. The wait loop is not a spin and does not run on the audio thread.
   `src/core/ScriptEngine.cpp:422-429`: `while (!finished) { if (m_applyRequest.tryAcquire(1, 2)) {...} }`.
   `QSemaphore::tryAcquire(n, timeout)` blocks on a condition variable for up to 2 ms
   per iteration, so a script that issues no commands parks the caller rather than burning CPU.
   The caller is the poll timer: `src/core/ScriptClock.cpp:252-254` (`new QTimer`, connected to
   `pollOnce`), a Qt event-loop thread, never the render thread. `pollOnce` (`ScriptClock.cpp:418-445`)
   reads only `isPlaying`, `getPlayPos`, `ticksPerBar` and the time-signature model.
2. The render path never references the script engine. An `fff` search of `src/` for
   `ScriptEngine` returns only `src/core/Script*.cpp`, `ControlCommands{Livecode,Script}.cpp`,
   `ControlRegistryRegistrations.cpp`, `main.cpp` and `src/gui/{LivecodePanel,MainWindow,ScriptBudgetAction}.cpp`.
   There is no hit in `AudioEngine*`, `Mixer*`, `Song.cpp` or any play handle. So there is no lock, queue,
   allocation or other shared state between a Lua fire and a render period.
3. The repro script (`local x = 1 + 1`) enqueues no commands. `ScriptWorker::run`
   (`ScriptEngine.cpp:97-169`) builds a private `lua_State` (own allocator, `ScriptMemoryState`), runs
   and closes it on `zene-lua-script-worker`. `applyCommands` has nothing to drain
   (`ScriptEngine.cpp:433-436`, `processCommands`). The apply pump (`:418-430`) is therefore idle.
4. The suggested fix (making the scheduler not wait) would change contracts that callers rely on: `Busy`
   accounting in `ScriptClock::runEntry` (`ScriptClock.cpp:392-399`), `takeLogMessages()` after each
   fire (`:388`) and the engine-owned apply of queued commands. It would not remove any shared state
   with the renderer, because there is none.

## Sweep evidence (`.../ux-sweep/session/runs/m0-train-57/chunk-04/perf.jsonl`, read this session)

`late` is a cumulative counter. While `playing` was true (samples 526-548):
- It was already 1 on the first playing sample (526), the transport-start sample, before a bar fire
  could have run.
- It went 1 -> 2 at sample 533 and 2 -> 3 at sample 544. Sample 544 was recorded under the
  `a-session-tuning-menu` use, after the livecode use had ended, so it cannot be attributed to the
  livecode panel's interaction.
- Playing-sample `engine_cpu` was 1-3 throughout, with the process at ~20% CPU while the machine was
  shared. One increment per ~10 s of playback is consistent with load noise and transport start, not
  with the three Lua fires.

Not verified: I did not reproduce the sweep (no GUI/audio device run in this session), and the
perf samples carry no fire timestamps, so the exact time of each fire against each late period is
unknown. The verdict rests on the code structure above (items 1-3), which makes the
claimed contention impossible, with the samples as supporting evidence.

## Commands run

No build or test was needed. Searches used the fff tools. Perf samples were read with `python3 -I`
over `perf.jsonl` (read-only).

## Self-check

- Verdict has evidence: yes, `ScriptEngine.cpp:422-429`, `ScriptClock.cpp:252-254,386`, the absence
  of any `ScriptEngine` reference under the render-path sources, and `perf.jsonl` samples 526-548.
- Regression test: none, because no product change was made (FALSE-POSITIVE).
- Realtime/undo/commands: nothing changed; no control command added.

Delegation: none. The job was reading five code ranges and one data file, which was smaller than writing
briefs; no build or test run was needed, so there was nothing to hand to Haiku.

## Other findings

- None.
