FIXED

# cluster new-p14-288 — one transport poll could run schedules × CrossCap × budget of Lua synchronously

## Verdict: REAL, fixed

Evidence on this branch before the fix (line numbers of the pre-fix file):

- `src/core/ScriptClock.cpp` `pollOnce()` calls `fireHook()` for the transport, bar and beat hooks. Each call
  runs every matching schedule (`fireHook`, `:417-423`). `runEntry()` (`:372-415`) loops
  `for (fired < count)`, so a schedule runs once per crossed boundary. `count` can be up to
  `ScriptClockGrid::CrossCap` = 4 (`include/ScriptClock.h`, `CrossCap`).
- Each run goes through `ScriptEngine::runString` → `runOnWorker` (`src/core/ScriptEngine.cpp:366-440`). The
  calling (timer/UI) thread busy-waits there until the worker finishes, so every run is synchronous on the
  thread that owns the QTimer.
- Bounds: `MaxScheduleCount` = 64 and CrossCap = 4. The per-run `budget` is schema-capped at `0x7fffffff`
  (`src/core/ControlCommandsLivecode.cpp:315,322,412`), and the engine default is 5,000,000
  (`include/ScriptEngine.h`, `m_instructionBudget{5000000}`). One poll could therefore run
  64 × 4 × 5M = 1.28e9 instructions at the default budget, and up to 64 × 4 × 2^31 at the maximum.
  Nothing limited the total.
- The RED run below shows this. 4 bar schedules that each need about 4M instructions, after one poll that
  crossed 4 bars, ran all 16 fires in that single poll (`'runs < demand' returned FALSE`).

## Fix (at the cause: the poll's dispatch loop)

- `include/ScriptClock.h` adds `ScriptClock::PollInstructionBudget` (10,000,000 Lua instructions). This is the
  total one poll may spend across every hook it fires. `m_pollSpent` is reset at the start of each
  `pollOnce()`.
- `src/core/ScriptClock.cpp` `runEntry()`: before each fire, if the poll has already spent
  `PollInstructionBudget`, the fire and every remaining repeat for that schedule are dropped. They are counted
  in the new per-schedule read-back field `poll_budget_skips` (in `livecode.get_state` → `schedules[i]`), and
  the schedule stays armed. After each run that actually executed, the poll is charged
  `ScriptEngine::lastRunInstructions()`. A `Busy` refusal ran nothing, so it is not charged.
- `include/ScriptEngine.h` and `src/core/ScriptEngine.cpp`: the worker already published its memory
  measurements through `recordRunMemory`. That call now also publishes the instruction count of the run
  (`m_state.instructions`) into a new atomic. `lastRunInstructions()` reads it. The `ScriptEngine.cpp`
  change is one line edited in place, so the grandfathered file length does not move. The worker stores the
  count before the `finished` release-store that `runOnWorker` acquires, so the polling thread reads this
  run's value.

What one poll now costs: at most `PollInstructionBudget` plus the budget of the single run that crossed it.
Before the fix it was schedules × CrossCap × budget.

Contracts kept:

- **The first fire of a poll always runs.** A single schedule whose own budget is larger than the poll
  budget is not rejected. The test's second half pins this with an 11M-instruction fire under a 20M
  budget.
- **Hook order is unchanged:** transport, then bar, then beat, and vector order within a hook.
- **The per-run budget apply/restore is unchanged.** `break` exits to the existing restore after the loop.
- **The aggregate `counters` object is unchanged.** `tests/control-livecode-commands.py:206` pins its exact
  key set. The `livecode.get_state` description string is also unchanged, so the commands snapshot canary
  does not move. No control command was added.
- **Nothing runs on the audio thread.** `ScriptClock` runs only on the control thread
  (`include/ScriptClock.h` class comment). The added atomic store happens on the script worker, not the
  audio thread.
- **No saved data is involved.** Schedules are not persisted.

Not done, by design: the finding suggests making hook work asynchronous. That would change when and on which
thread scripts run, and how they interleave with `script.run` (which uses the same single worker and its
`Busy` refusal). It is a redesign, not a bug fix. The per-poll work budget bounds the synchronous cost, which
is the defect. A sustained overload drops fires from the later schedules in each poll. Those drops are
visible per schedule as `poll_budget_skips`.

## Regression test

`tests/src/core/ScriptClockTest.cpp:554` `ScriptClockTest::onePollBoundsHookWorkAcrossSchedules`. It arms 4
bar schedules (`for i = 1, 4000000 do end`, budget 8M each), anchors the grid, moves the play head exactly
`CrossCap` bars and polls once. It asserts:

- at least 1 run;
- 0 errors;
- fewer than 16 runs;
- `poll_budget_skips` > 0;
- runs + skips + busy == 16.

The guard half (the lone heavy schedule still fires once with no error) also passes before the fix. The
test reads only JSON, so it compiles against the unfixed product code. It is deterministic: Lua instruction
counts are exact, the play position is set directly, and it uses no sleeps or timing.

## Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p14-288.r1/logs/`)

| step | command | EXIT |
|---|---|---|
| RED build (test only) | `cmake --build build --target ScriptClockTest -j4 > 01-build-red.log` | 0 |
| RED run | `cd build/tests && ctest -R ScriptClockTest --output-on-failure > 02-test-red.log` | 8 — `FAIL! ScriptClockTest::onePollBoundsHookWorkAcrossSchedules() 'runs < demand' returned FALSE`; Totals 20 passed, 1 failed |
| GREEN build | `cmake --build build --target zene ScriptClockTest -j4 > 03-build-green.log` | 0 |
| family build | `cmake --build build --target ScriptEngineTest LivecodePanelTest -j4 > 03b-build-green-family.log` | 0 |
| GREEN family | `ctest -R "ScriptClock\|ScriptEngine\|Livecode" --output-on-failure > 04-test-green.log` | 8 — ScriptClockTest, LivecodePanelTest, ControlLivecodeCommands and ScriptClockQt5JsonIntegerPortCheck passed. ScriptEngineTest failed only in `testInstrumentParameterReadWrite` (`tests/src/core/ScriptEngineTest.cpp:645`, "tripleoscillator wasn't found"), because the plugin was not built in this tree. See the next two rows. |
| build plugin | `cmake --build build --target tripleoscillator -j4 > 11-build-tripleosc.log` | 0 |
| ScriptEngineTest rerun | `ctest -R ScriptEngineTest --output-on-failure > 12-test-scriptengine.log` | 0 (1/1 passed) |
| 4b save + revert | `git diff -- include/ScriptClock.h include/ScriptEngine.h src/core/ScriptClock.cpp src/core/ScriptEngine.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b reverted build | `cmake --build build --target ScriptClockTest -j4 > 05-build-reverted.log` | 0 |
| 4b reverted run | `ctest -R ScriptClockTest --output-on-failure > 06-test-reverted.log` | 8 — `FAIL! ... 'runs < demand' returned FALSE`, `Loc: tests/src/core/ScriptClockTest.cpp(629)` |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b re-applied build | `cmake --build build --target zene ScriptClockTest -j4 > 07-build-reapplied.log` | 0 |
| 4b re-applied run | `ctest -R ScriptClockTest --output-on-failure > 08-test-reapplied.log` | 0 |

## Gates

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` returned **EXIT 1 without a table**
(`14-feature-check.log`). Its base-listing step runs
`git -C ~/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9…`, and the
lane guard refuses that command: "bunny-guard: … is not allowed in a Bunny lane". I did not work around the
guard. Instead I ran each gate script the wrapper runs, directly in the worktree:

| gate | command | EXIT |
|---|---|---|
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| file-length | `bash tests/file-length-gate.sh --check` | 0 |
| complexity | `bash tests/complexity-gate.sh --check` | 2 — "lizard is not installed"; `uvx --offline lizard` also failed (read-only `~/.cache/uv`). **Not run.** |

Complexity by hand (not gate-verified): `ScriptClock::runEntry` now has 8 decision points (`for`, two
`budget > 0`, the poll-budget `if`, `!= Busy`, `== Ok`, `== Busy`, the `"budget"` kind check), so CCN 9,
which is ≤ 10. No other function gained a branch. `pollOnce` gained one assignment, and the ScriptEngine
change has no branches.

No registration change is needed: no new product file was added, and no inherited (upstream) file was
modified. `ScriptClock.*` and `ScriptEngine.*` are fork sources, and fork-sources/no-upstream-regression
passed.

## Self-check

Answers to the completion check's questions (`24-submit-check.log`):

- **The test fails with the product change reverted and passes with it.** Yes. Reverted: `git apply -R
  logs/fix.patch` EXIT 0, build EXIT 0, `ctest -R ScriptClockTest` EXIT 8
  (`06-test-reverted.log`: `'runs < demand' returned FALSE`, `ScriptClockTest.cpp(629)`). Re-applied: `git
  apply logs/fix.patch` EXIT 0, build EXIT 0, `ctest -R ScriptClockTest` EXIT 0 (`08-test-reapplied.log`).
- **The test is deterministic.** Yes. It uses no sleeps, no wall clock and no threads of its own. The values
  are injected: the play head is moved directly with `Song::setPlayPos` by exactly `CrossCap × ticksPerBar`,
  and the test calls `ScriptClock::pollOnce()` itself rather than waiting for the QTimer. The work per fire
  is a fixed Lua loop (`for i = 1, 4000000 do end`), whose instruction count is exact. The one interaction
  with another thread is the script worker, and `runOnWorker` joins it before returning.
- **The fix is at the cause and complete.** Yes; see "Callers and siblings" below. The bound lives in the
  only loop that dispatches hook runs (`runEntry`, reached only from `fireHook` ← `pollOnce`). Both
  `recordRunMemory` call sites were checked.
- **No collateral damage.** Saved data and projects are not involved, because schedules are not persisted.
  The added limit does not reject callers that legitimately exceed it: the first fire of every poll always
  runs with the schedule's full budget, as the test's guard half shows with an 11M-instruction fire against
  the 10M poll budget. `script.run` and every other `runString` caller are outside the poll and unaffected.
  Aggregate counters and the command description are unchanged.
- **ALREADY-FIXED or FALSE-POSITIVE:** does not apply. The verdict is FIXED.
- **Gates row FAIL:** `feature_check.py` cannot run in this session, because the lane guard refuses its
  baseline `git checkout` (`14-feature-check.log`). Every gate script it wraps was run directly; results are
  in the Gates section above. Seven gates passed. The complexity gate could not run because lizard is
  missing, and I counted CCN by hand instead. I did not edit the gate wrapper and did not run the refused
  command another way.

- **Verdict with evidence:** REAL. Pre-fix code is cited above, and the RED run (02, 06) shows 16 runs in
  one poll.
- **Test fails without the fix and passes with it:** 06 EXIT 8 and 08 EXIT 0, both with the same test file.
- **Callers and siblings:** `runEntry` is private and reached only from `fireHook` ← `pollOnce`.
  `script.run` and other `runString` callers do not go through `m_pollSpent`, so they are unaffected.
  `recordRunMemory` has two call sites. `ScriptEngine.cpp:110`, the state-refused path, ran nothing and takes
  the default of 0. `:167` passes the count.
- **Collateral:** `counters` keys are unchanged (`tests/control-livecode-commands.py:206` passes inside
  ControlLivecodeCommands). The new field is per schedule only. No saved data is involved.
- **Realtime:** nothing touches the audio thread.
- **Undo and commands:** no command was added or changed, and undo is not involved.
- **Unverified:** the complexity gate (lizard is unavailable here); the hand count above stands in for it.
  TSan cannot run on this box. On the race question: `m_lastRunInstructions` is written by the worker before
  the `finished` release-store and read after the acquire-load in `runOnWorker`, so it is ordered.

Delegation: Sonnet wrote the regression test and ran the RED build/test (01, 02). I changed its `runs` sum to
`fires` only, because `fires` already includes errored dispatches. Haiku ran the GREEN family, the 4b
revert/re-apply proof (03–09), the plugin build, the ScriptEngineTest rerun, and the first gate-wrapper
attempt (10–13). I wrote the product fix, ran the per-gate scripts (14–23), and wrote this report. DeepSeek
was not used.

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite` fails whenever the `tripleoscillator` plugin target
  has not been built in the build tree. Building `zene` alone does not build it. This is environmental, not
  related to this change.
- `feature_check.py`'s baseline step runs `git checkout` in a shared tree, which the lane guard refuses. As a
  result the wrapper cannot produce its table in agent sessions.
- `tests/complexity-gate.sh` needs `lizard`, which is not installed on this box.
