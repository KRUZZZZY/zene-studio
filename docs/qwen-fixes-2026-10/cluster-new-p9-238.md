ALREADY-FIXED

# cluster new-p9-238: LV2 latency polling races with the plug-in's latency-port writes

new-p9-238: ALREADY-FIXED

## Finding
Luna reported that `Lv2Effect::checkLatency` (a 500 ms GUI `QTimer`) reads the LV2 latency output
port while the plug-in writes that port inside `run()` on the audio thread, with no atomic
publication. The fix it proposed was for the processing side to publish a bounded latency snapshot
through an atomic, and for the GUI to poll that snapshot.

## Evidence (this branch, HEAD 3f0657056d)
The code already does exactly what the finding asks for:

- `include/Lv2Proc.h:222-225`: `Lv2Ports::Control* m_latencyPort` and
  `std::atomic<int> m_latencySnapshot{0}`, documented as "stored by the audio thread, read by
  latencyFrames() on the control thread, so neither reads the port the plug-in is writing".
- `src/core/lv2/Lv2Proc.cpp:404-421` (`Lv2Proc::run`, audio thread): after `lilv_instance_run`, the
  same thread that the plug-in wrote the port on reads `m_latencyPort->m_val`. It clamps the value
  to `[0, 1<<30]`, maps NaN and infinity to 0, and stores it with
  `m_latencySnapshot.store(..., relaxed)`. That is one atomic store: no allocation, lock or logging.
- `src/core/lv2/Lv2Proc.cpp:1017-1022` (`Lv2Proc::latencyFrames`, control thread): returns
  `m_latencySnapshot.load(std::memory_order_relaxed)` and never touches the port.
- `src/core/lv2/Lv2ControlBase.cpp:277-281`: `Lv2ControlBase::latencyFrames` takes the max of
  `proc->latencyFrames()` over the procs, so it reads only the atomics.
- `plugins/Lv2Effect/Lv2Effect.cpp:73-83`: `Lv2Effect::latencyFrames` and `checkLatency` (the timer
  slot) go only through `Lv2ControlBase::latencyFrames()`.
- fff search for `m_latencyPort` across the tree: the only uses are `Lv2Proc.cpp:414,418` (inside
  `run()`) and `Lv2Proc.cpp:763` (assigned once in `createPort` at instantiation). No path off the
  audio thread reads the port.

History (from `git log -S` and `git log -L`):
- `5ea8b37f0a` (wip 050 L01) brought in the racy version: `latencyFrames()` returned
  `static_cast<int>(m_latencyPort->m_val)` straight from the control thread.
- `d92e543437` ("0.5.0 catch-up wave 1") added `m_latencySnapshot` and the store in `run()`.
  `git merge-base --is-ancestor d92e543437 HEAD` gave ANC=0, so it is on this branch.
- `57980beef4` ("0.5.0 round 6") added the bound: the `MaxReportedLatency` clamp and the NaN guard.

The finding's line is "0" and its text says "new `checkLatency`/timer code", so it describes the
code as it stood at `5ea8b37f0a`, before those two follow-up commits.

Concurrency reasoning (local TSan does not run on this box): the only shared object is a
`std::atomic<int>`, written by the audio thread and read by the GUI thread. Relaxed ordering is
enough because the value carries no dependent data. A reading one period stale only delays the PDC
re-alignment until the next 500 ms poll.

## Commands
- `git merge-base --is-ancestor d92e543437 HEAD; echo ANC=$?` gave ANC=0
- `git log --format='%h %s' -S MaxReportedLatency` gave 57980beef4
- `git log -L '/int Lv2Proc::latencyFrames/,+6:src/core/lv2/Lv2Proc.cpp'` gave d92e543437, 5ea8b37f0a
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?`: EXIT=0, RESULT: PASS (0 changed files, run before this report existed)
- the same command, after adding the report and its fork-sources entry, `> logs/gates-2.log`: EXIT=0, all 8 gates PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
  doc-figures, complexity, file-length)

No product code changed, so there is no regression test and no red/green run. The commit holds this
report and its `tests/fork-sources.txt` registration.

## Self-check
- **Regression test fails without the fix and passes with it:** does not apply. The verdict is
  ALREADY-FIXED and this commit changes no product code, so no fix exists to revert. The fix came
  in `d92e543437` and `57980beef4`, which are already on the branch.
- **Deterministic test:** does not apply, because no test was added. The closure rests on the cited
  code alone.
- **Fix at the cause and complete, callers and siblings checked:** no change was made. Every path
  that reads the latency was checked: `Lv2Effect::checkLatency` / `Lv2Effect::latencyFrames`
  (`plugins/Lv2Effect/Lv2Effect.cpp:73-83`) go to `Lv2ControlBase::latencyFrames`
  (`src/core/lv2/Lv2ControlBase.cpp:277-281`), then to `Lv2Proc::latencyFrames`
  (`src/core/lv2/Lv2Proc.cpp:1017`), which is an atomic load. The only accesses to `m_latencyPort`
  are `Lv2Proc.cpp:414,418`, inside `run()` on the audio thread, and `Lv2Proc.cpp:763`, the
  assignment at instantiation.
- **No collateral damage:** no product file changed. The commit holds only this report and its
  `tests/fork-sources.txt` entry, so saved data and project loading are untouched.
- **ALREADY-FIXED evidence:** `include/Lv2Proc.h:222-225` (the `std::atomic<int> m_latencySnapshot`),
  `src/core/lv2/Lv2Proc.cpp:413-421` (the bounded snapshot stored in `run()`) and
  `src/core/lv2/Lv2Proc.cpp:1017-1022` (`latencyFrames()` loads the atomic). They arrived in
  `d92e543437` (`git merge-base --is-ancestor d92e543437 HEAD` gave ANC=0) and `57980beef4`.

Delegation: Haiku ran the first feature_check gate run (gates-1.log) and summarised the table; I
reran it myself (gates-2.log) after adding the report, a single ~40 s command. I did the diagnosis
myself: it took three file reads and a `git log` lookup, which was less work than writing a
delegation request for it.

## Other findings
None.
