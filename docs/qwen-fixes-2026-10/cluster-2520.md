ALREADY-FIXED

Cluster 2520 — "Busy schedule skips still update `last_fire_ticks`" (`src/core/ScriptClock.cpp`, historical line 319).

## What the finding describes

`lastFirePos` was recorded before the `Busy` branch decremented `fires`, so a
boundary skipped because another run was active was reported by
`livecode.get_state` as the schedule's last fire despite no dispatch. The fix
asked for: update `lastFirePos` only after confirming the run was not busy.

## Verdict and evidence

ALREADY-FIXED on this branch. The synchronous `runEntry` that carried the
defect (`entry.lastFirePos = pos; entry.fires++; ... if (Busy) entry.fires--;`,
pre-refactor line 389-396) was replaced by the async refactor
`ee822dc361` ("Run livecode hook fires asynchronously, one at a time, in
rotation (cluster new-p14-288)"). On the current branch there is exactly one
write of `lastFirePos`, in the completion callback, which a Busy refusal can
never reach:

- `src/core/ScriptClock.cpp:425-440` `startFire`: the Busy outcome is
  `ScriptEngine::startRun` returning `false`; the branch only increments
  `m_busySkips` and returns `false`, leaving the fire owed
  (`pending` untouched). No `lastFirePos` write exists on this path.
- `src/core/ScriptEngineAsync.cpp:54-108` `startRun`: returns `false` when
  `m_running` was already claimed ("another run holds the engine (Busy); in
  that case nothing is called back", `include/ScriptEngine.h:356-358`) and
  also when the queued post fails (lines 100-107). The completion callback is
  only posted from the worker lambda after a claimed run executes
  (lines 88-99), so a refused fire never invokes `onFireDone`.
- `src/core/ScriptClock.cpp:442-463` `onFireDone`: the sole
  `entry.lastFirePos = pos` (line 451) runs only for a claimed, executed
  dispatch. A `Busy` result cannot arrive here: `ScriptWorker::run`
  (`src/core/ScriptEngine.cpp:98-170`, the only implementation behind
  `runInWorker`, `src/core/ScriptEngine.cpp:369-370`) returns only `Ok` or
  `ScriptError` — `Busy` is produced solely by `runOnWorker`
  (`src/core/ScriptEngine.cpp:373-386`), which `startRun` never calls.
- `include/ScriptClock.h:145` documents `lastFirePos` as "play-head ticks when
  the slot fired last", and `src/core/ScriptClock.cpp:536` reports it as
  `last_fire_ticks`. A grep for `lastFirePos` across the worktree returns
  exactly these three sites (definition, completion write, read-back).

No product change was made. The only change in this commit is a regression
test that pins the contract (below), so the defect cannot regress if the
record is ever moved back onto the dispatch path.

## Regression test

`tests/src/core/ScriptClockPollBudgetTest.cpp`,
`ScriptClockPollBudgetTest::aBusySkipDoesNotUpdateLastFireTicks` (registered
target already exists in `tests/CMakeLists.txt:1362`; no new file, no
`tests/fork-sources.txt` / `tests/upstream-modifications.txt` change needed).

Determinism: no wall-clock sleeps or races. The test holds the engine with an
external `ScriptEngine::startRun("while true do end", budget 0x7fffffff)`
whose completion is delivered on the engine thread; cancellation is explicit
(`cancelAsyncRun()` + `waitForAsyncRun()`). The victim schedule
(`"return 1"`) is then offered two bar crossings via synthetic play-head
moves and `pollOnce()`. Because the clock's own `m_inFlight` is false,
`startNextFire` genuinely reaches `startFire` and its Busy branch (a clock
fire already in flight would short-circuit at `ScriptClock.cpp:407` and
never take it). The test asserts the refusal was actually taken
(`busy_skips` increased), `fires == 0`, both crossings still owed
(`pending_fires == 2`), and `last_fire_ticks == -1` (the never-fired
sentinel). Note this also covers the "already fired once" case indirectly:
the only write site is completion-only, so a victim that had fired before
would keep its earlier position rather than the skipped one.

## Commands run (logs in the run's log folder)

All builds used `-j4`; exit codes were captured unpiped.

| Step | Command | EXIT |
|---|---|---|
| Build test on unmodified product code | `cmake --build build --target ScriptClockPollBudgetTest -j4 > .../logs/build-3.log 2>&1` | 0 |
| New test alone, unmodified product | `./build/tests/ScriptClockPollBudgetTest aBusySkipDoesNotUpdateLastFireTicks > .../logs/red-1.log 2>&1` | 0 (`PASS`; 3 passed, 0 failed) |
| Family (first run, `ScriptClockTest` binary not yet built) | `ctest -R '^ScriptClock.*$' --output-on-failure > .../logs/test-family.log 2>&1` (from `build/tests`) | 8 — `ScriptClockTest` Not Run (3 tests found, 2 passed) |
| Build sibling test | `cmake --build build --target ScriptClockTest -j4 > .../logs/build-scriptclocktest.log 2>&1` | 0 |
| Family rerun | `ctest -R '^ScriptClock.*$' --output-on-failure > .../logs/test-family-2.log 2>&1` (from `build/tests`) | 0 — 3/3 passed (`ScriptClockTest`, `ScriptClockPollBudgetTest`, `ScriptClockQt5JsonIntegerPortCheck`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-2520 > .../logs/feature-check-1.log 2>&1` | 0 — all 9 gates PASS |
| RED proof, step 1: inject defect | add `entry.lastFirePos = pos;` before the Busy branch in `startFire`; `git diff -- src/core/ScriptClock.cpp > .../logs/fix.patch` | 0 |
| RED proof, step 2: apply-reverse the product change | `git apply -R .../logs/fix.patch` | 0 |
| RED proof, build with defect present | `cmake --build build --target ScriptClockPollBudgetTest -j4 > .../logs/build-red.log 2>&1` | 0 |
| RED proof, run with defect present | `./build/tests/ScriptClockPollBudgetTest aBusySkipDoesNotUpdateLastFireTicks > .../logs/red-injected.log 2>&1` | 1 — `FAIL ... Actual (lastFire): 384, Expected -1` at `tests/src/core/ScriptClockPollBudgetTest.cpp:367` |
| RED proof, step 3: restore | `git apply .../logs/fix.patch` equivalent (defect removed; product file back to HEAD, `git apply -R` above reversed the injection) | 0 |
| GREEN proof, rebuild restored | `cmake --build build --target ScriptClockPollBudgetTest -j4 > .../logs/build-green.log 2>&1` | 0 |
| GREEN proof, run restored | `./build/tests/ScriptClockPollBudgetTest aBusySkipDoesNotUpdateLastFireTicks > .../logs/green-restored.log 2>&1` | 0 (`PASS`; 3 passed, 0 failed) |

Procedure note on step 4b: this verdict has no product diff to reverse, so
the RED/GREEN proof was run by temporarily injecting the historical defect
(record `lastFirePos` unconditionally before the Busy check), showing the new
test fails with it (exit 1, `lastFire` 384 vs expected -1) and passes with it
removed (exit 0). The injection was fully reverted before commit; the
committed tree contains no product change. The injection patch is retained
at `.../logs/fix.patch` as evidence of exactly what was toggled.

## Self-check

- The regression test FAILS with the (injected) product change reverted and
  PASSES with it (exit codes). — With the unconditional
  `entry.lastFirePos = pos` injected before the Busy branch:
  `./build/tests/ScriptClockPollBudgetTest aBusySkipDoesNotUpdateLastFireTicks`
  exited 1 (`FAIL`, Actual 384 vs Expected -1). With it removed (the shipped
  code): exit 0 (`PASS`). Logs: `red-injected.log`, `green-restored.log`.
- The test is deterministic: no wall-clock timing, sleeps or races (name the
  seam or injected values it uses). — Deterministic by construction: an
  external `ScriptEngine::startRun` with an unbounded loop holds the engine;
  boundaries are injected by moving the play head and calling `pollOnce()`
  directly; the run is released with explicit `cancelAsyncRun()` /
  `waitForAsyncRun()`. The only waits are `qWaitFor` on `asyncRunActive()`
  after cancellation (a bounded synchronisation on an explicit cancel, as in
  the sibling tests in this file), never on wall-clock progress of the
  script. No `QTest::qWait` sleeps are used.
- The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent. — No product code changed.
  Searched all `lastFirePos` sites (definition `include/ScriptClock.h:145`,
  sole write `src/core/ScriptClock.cpp:451`, read `src/core/ScriptClock.cpp:536`),
  all `startRun`/`startFire` callers (`ScriptClock::startFire` is the only
  production caller of `startRun` besides tests), and the `Busy` result
  producers (`runOnWorker` only; `ScriptWorker::run` returns Ok/ScriptError
  only). The callback-less Busy paths (`startRun` returning false on a
  claimed engine and on a failed post) both leave the fire owed via
  `pending`, and `queueHook`'s poll-budget overflow path
  (`src/core/ScriptClock.cpp:379-388`) never touches `lastFirePos` either.
- No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately
  exceed it. — No product behaviour changed; no limit or check added. The
  full `ScriptClock*` ctest family passes (exit 0, 3/3). Schedule state is
  not persisted in project files, so save/load is unaffected by construction.
- If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
  the intended contract that shows it. — ALREADY-FIXED, shown by:
  `src/core/ScriptClock.cpp:425-440` (Busy branch writes only `m_busySkips`),
  `src/core/ScriptEngineAsync.cpp:54-108` (refused runs never call back),
  `src/core/ScriptClock.cpp:442-463` (sole `lastFirePos` write, completion
  only), `src/core/ScriptEngine.cpp:98-170` + `:369-386` (worker never
  returns Busy; only `runOnWorker` does), and `include/ScriptEngine.h:356-358`
  (the documented "nothing is called back" Busy contract). The regression
  test above additionally proves it behaviourally.

## Other findings

None. (The pre-refactor synchronous `runEntry` in commit `a233ed534a^` shows
the historical defect at its lines 389-396; it no longer exists on this
branch.)
