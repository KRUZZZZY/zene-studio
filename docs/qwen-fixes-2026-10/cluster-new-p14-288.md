NEEDS-CONTEXT

# cluster new-p14-288: one transport poll can run too much Lua synchronously (round 2)

new-p14-288: NEEDS-CONTEXT. The multi-schedule part is fixed and the starvation regression from round 1 is
fixed. Making a single legal high-budget run non-blocking needs an owner decision on the script engine's
threading contract.

## What the reviewer sent back, and where each point stands

| point | status on this branch |
|---|---|
| [regression] A heavy schedule ahead of another one used up the poll budget on every crossing, so the later schedule was starved forever. | **FIXED** in round 2. Unaffordable fires are now owed, not dropped, and the next poll resumes with the next schedule in round-robin order. The regression test is red without the fix and green with it (below). |
| Coverage for "repeated crossings with multiple schedules" | **Done:** `onePollBoundsHookWorkAcrossSchedules` and `aHeavyScheduleCannotStarveTheOnesAfterIt` in `tests/src/core/ScriptClockPollBudgetTest.cpp`. |
| [not-fixed] A single first run can use the legal per-script budget (up to 0x7fffffff instructions) while the poll thread waits. | **NEEDS-CONTEXT**, see the next section. No test was added for this, because I have not implemented the behaviour. |

## Why a single high-budget run can't be made non-blocking within a bug fix

1. **Every Lua run blocks the apply (UI) thread until it ends.** This is how the engine is built, not
   something ScriptClock added. `ScriptEngine::runOnWorker` (`src/core/ScriptEngine.cpp:400-431`) posts the
   run to the worker thread. The caller then loops in a pump until `finished` is set, serving only the
   worker's `flushCommandsForRead()` requests. `script.run`, the explicit command, takes the same path with
   the same budget range. A scheduled fire with budget B therefore blocks exactly as long as `script.run`
   with budget B. `src/core/ScriptClock.cpp:5-10` records that hook fires deliberately reuse this route.
2. **The blocking is what keeps worker-side reads safe.** Script bindings read engine QObjects directly on
   the worker thread. Examples are `LuaBoolModel::value()` reading `m_model->value()`
   (`src/core/ScriptBindings.cpp:554-562`) and the track name read at `:596-599`. Both rely on the apply
   thread being parked in that pump: the only engine mutation possible during a run is one the worker asked
   for. If the poll returned to the event loop while a hook ran, UI edits (track delete, project replace,
   renames) would race those reads. `QPointer` does not make cross-thread deletion safe. This is a data race
   by design, not a bounded-latency trade-off.
3. **The budget limit is a published contract.** `livecode.schedule` accepts `budget` up to `0x7fffffff`
   (`src/core/ControlCommandsLivecode.cpp:315,322`; the read-back schema at `:412` says the same), which is
   the same upper limit `script.run` accepts (`src/core/ControlCommandsScript.cpp:459`). Clamping a fire below that, or lowering the schema maximum, would turn legal schedules into
   errors or refusals. Lowering the maximum would also move the commands snapshot canary. The brief forbids
   both: "a limit or check you add must not reject other callers that legitimately exceed it".

Ways to fix this, each a design decision for the owner:

- **(a) Cooperative slicing.** Run hook chunks as coroutines under `lua_resume`, and yield from the count
  hook every N instructions. Keep the `lua_State` across polls. Each poll resumes its owed runs for at most N
  instructions while the apply thread is parked. This needs answers to several questions:
  - It means persistent states beside the engine's one-state-per-run rule (`ScriptEngine.cpp:96-115`).
  - `ScriptBindings::beginRun()` and `ScriptDawBindings::beginRun()` keep per-run static state.
  - `m_running` would be held across polls, so `script.run` would answer Busy for the whole sliced run.
  - A script would see UI edits between slices.
  - `ScriptEngine.cpp` is grandfathered at its current length (`tests/file-length-baseline.tsv`: 662), so
    the code has to live in a new file.
- **(b) A thread-safe read model for the bindings.** Snapshots or locks would let a run proceed while the UI
  thread is live, and hooks could then be truly asynchronous. This changes the whole scripting thread model
  (spec sections 4 and 10, which the `runOnWorker` comments cite).
- **(c) A separate, lower budget limit for scheduled hooks than for `script.run`.** This is a contract change
  for existing schedules and moves the commands snapshot.

I cannot choose between these without the owner. Guessing one would change a threading or API contract under
the label of a bug fix.

## Fixed on this branch: the multi-schedule part (rounds 1 and 2)

Line numbers are for this round's code.

- **Round 1.** `ScriptEngine` publishes each run's executed instruction count, set inside `recordRunMemory`
  and read through `lastRunInstructions()` (`include/ScriptEngine.h`). `ScriptClock::runEntry`
  (`src/core/ScriptClock.cpp:372`) charges that count to `m_pollSpent`, and a poll stops starting new runs
  at `PollInstructionBudget` (10M). One poll costs at most 10M plus the budget of the run that crossed the
  limit. Before round 1 it was 64 × 4 × budget.
- **Round 2: fairness (the starvation regression).**
  - `queueHook` (`:414`) adds crossed boundaries to a per-schedule `pending` count, capped at
    `MaxPendingFires` = `CrossCap`. Only the excess beyond the cap counts as `poll_budget_skips`.
  - `dispatchOrder` (`:425`) lists transport schedules, then bar, then beat, in registry order within each.
    This is the same order the old `fireHook` calls produced.
  - `drainPending` (`:440`) runs owed fires starting from `m_cursor`. When the budget runs out, the next poll
    resumes at the schedule after the last one served, so every schedule is reached within N polls.
  - `pollOnce` (`:469`) queues, then drains.
  - The first fire of every poll still runs with its full budget.
  - With no budget pressure, all owed fires run in the same poll and in the old order, so behaviour is
    unchanged.
- **Read-back.** Each schedule entry in `livecode.get_state` gains `pending_fires` (and keeps
  `poll_budget_skips`). The aggregate `counters` keys are unchanged; `tests/control-livecode-commands.py:206`
  pins them, and ControlLivecodeCommands passes. No command or command description changed.
- **Test split.** `tests/src/core/ScriptClockTest.cpp` had reached 528 code lines and failed the file-length
  gate. I restored it to its base content (`git diff 23cd3568d9 -- tests/src/core/ScriptClockTest.cpp` is
  empty). Both poll-budget tests moved to the new `tests/src/core/ScriptClockPollBudgetTest.cpp`, which is
  registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`.
- **Round-1 test assertions.** `onePollBoundsHookWorkAcrossSchedules` asserted round 1's drop contract, which
  the reviewer rejected. It now asserts the owed contract at the same strength: `pending > 0`,
  `runs + pending + skips + busy == 16`, and also `skips == 0`. All other assertions are unchanged.

## Commands and EXIT codes (round 2; logs in `~/.config/kads/zene/state/runs/new-p14-288.r2/logs/`)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ScriptClockTest -j4 > 01-build-red.log` (new starvation test, round-1 product code) | 0 |
| RED run | `ctest -R ScriptClockTest --output-on-failure > 02-test-red.log` | 8 — `FAIL! aHeavyScheduleCannotStarveTheOnesAfterIt() 'lightFires >= Bars - 1' returned FALSE`; Totals 21 passed, 1 failed |
| GREEN build | `cmake --build build --target zene ScriptClockTest ScriptEngineTest LivecodePanelTest -j4 > 03-build-green.log` | 0 |
| GREEN family | `ctest -R "ScriptClock\|ScriptEngine\|Livecode" --output-on-failure > 04-test-green.log` | 0 (5/5) |
| file-length (before split) | `bash tests/file-length-gate.sh --check > 17-file-length.log` | 1 — `REGRESSION: new file over 500 lines: tests/src/core/ScriptClockTest.cpp (528)` → fixed by the split |
| split build | `cmake --build build --target ScriptClockTest ScriptClockPollBudgetTest -j4 > 19-build-split.log` | 0 (the first attempt returned 2 because the target did not exist until regeneration; the rerun returned 0) |
| 4b save + revert | `git diff -- include/ScriptClock.h src/core/ScriptClock.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b reverted build | `cmake --build build --target ScriptClockPollBudgetTest -j4 > 26-build-reverted.log` | 0 |
| 4b reverted run | `ctest -R ScriptClockPollBudgetTest --output-on-failure > 27-test-reverted.log` | 8 — `onePollBoundsHookWorkAcrossSchedules() 'pending > 0' returned FALSE` (`ScriptClockPollBudgetTest.cpp(173)`) and `aHeavyScheduleCannotStarveTheOnesAfterIt() 'lightFires >= Bars - 1' returned FALSE` (`(249)`); Totals 2 passed, 2 failed |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b re-applied build | `cmake --build build --target zene ScriptClockTest ScriptClockPollBudgetTest ScriptEngineTest LivecodePanelTest -j4 > 28-build-reapplied.log` | 0 |
| 4b re-applied run | `ctest -R ScriptClockPollBudgetTest --output-on-failure > 29-test-reapplied.log` | 0 |
| family | `ctest -R "ScriptClock\|ScriptEngine\|Livecode" --output-on-failure > 30-test-family.log` | 0 — ScriptEngineTest, ScriptClockTest, ScriptClockPollBudgetTest, LivecodePanelTest, ControlLivecodeCommands, ScriptClockQt5JsonIntegerPortCheck all passed |

## Gates

The gate wrapper `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` returned EXIT 1
without printing a table (`39-feature-check.log`). The log reads: `bunny-guard: 'git -C …/gate-baselines/tree
checkout -q --detach 23cd3568d9…' is not allowed in a Bunny lane`. The wrapper cannot run in this lane, and I
did not work around the guard. I ran each gate the wrapper wraps directly:

| gate | command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh > 31-fork-sources.log` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh > 32-all-sources.log` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh > 33-no-upstream.log` | 0 |
| check-namespace | `tests/scripted/check-namespace > 34-namespace.log` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh > 35-no-tautology.log` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py > 36-doc-figures.log` | 0 |
| complexity | `bash tests/complexity-gate.sh --check > 37-complexity.log` | 2 — "lizard is not installed". **Not run.** |
| file-length | `bash tests/file-length-gate.sh --check > 38-file-length.log` | 0 (no ScriptClock file listed) |

Complexity counted by hand, not verified by the gate:

| function | decision points | CCN |
|---|---|---|
| `runEntry` | for, `&&`, two `budget > 0`, `!= Busy`, `== Ok`, `== Busy`, kind | 9 |
| `drainPending` | — | 6 |
| `dispatchOrder` | — | 4 |
| `queueHook` | — | 3 |

All are ≤ 10.

## Self-check

- **Does the regression test fail with the product change reverted and pass with it?** Yes, for the part
  fixed here. Reverted run: `27-test-reverted.log`, EXIT 8, with both tests failing as quoted above.
  Re-applied run: `29-test-reapplied.log`, EXIT 0. The single high-budget run has no regression test,
  because it is not fixed (NEEDS-CONTEXT above).
- **Is the test deterministic?** Yes. It uses no sleeps, no wall clock and no QTimer. It moves the play head
  with `Song::setPlayPos` by exact `ticksPerBar` steps and calls `ScriptClock::pollOnce()` itself. Each
  fire's work is a fixed Lua loop (`for i = 1, 11000000 do end` / `4000000`), and its instruction count is
  exact. The worker thread is joined inside `runOnWorker` before each `runString` returns.
- **Is the fix at the cause and complete?**
  - `runEntry` is private and reached only from `drainPending`, which is reached only from `pollOnce`.
  - The removed `fireHook` had no other callers.
  - A live edit through `setSchedule` keeps the slot's counters and its owed fires.
  - `removeSchedule` drops the entry. `m_cursor` is used modulo the current order size, and `total == 0`
    resets it to 0.
  - `script.run` and the other `runString` callers are not affected.
- **No collateral damage?**
  - No saved data is involved, because schedules are not persisted.
  - No legal caller is rejected: the first fire of each poll runs with its full budget, and owed fires are
    delivered later instead of being dropped.
  - Under no load the order and timing are unchanged, because every owed fire runs in the same poll.
  - The aggregate counters and the command description are unchanged.
- **Realtime, undo and commands:** no audio-thread code changed, no command was added, and undo is not
  touched.
- **Unverified:**
  - The complexity gate could not run because `lizard` is not installed.
  - TSan cannot run on this box. The design adds no new cross-thread state beyond round 1's atomic
    instruction count, which is published before `runOnWorker`'s `finished` release-store and read after the
    acquire.
- **ALREADY-FIXED or FALSE-POSITIVE:** does not apply.

Delegation:
- Sonnet wrote the starvation regression test, proved it red, and implemented the round-robin owed-fire
  design I specified.
- Sonnet then split the tests into `ScriptClockPollBudgetTest.cpp` and registered it.
- Haiku ran the 4b revert/re-apply proofs, the test family and all gate scripts, twice.
- I wrote the design, reviewed the diffs, fixed one stale test comment, and wrote this report.
- DeepSeek was not used.

## Other findings

- `feature_check.py`'s baseline step runs `git checkout` in a shared tree, which the lane guard refuses. In
  agent sessions the wrapper cannot print its table.
- `tests/complexity-gate.sh` needs `lizard`, which is not installed on this box.
- `cmake build` (reconfigure) is refused by the lane guard ("configuring is the parent's job"). A
  `cmake --build` regenerates the tree after a CMakeLists change, but the first build after adding a test
  target reports "No rule to make target" once.
