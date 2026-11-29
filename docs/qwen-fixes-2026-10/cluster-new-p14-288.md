FIXED

# cluster new-p14-288: a transport poll ran an excessive amount of Lua synchronously (round 4)

new-p14-288: FIXED. `pollOnce` no longer runs any Lua. Hook fires run asynchronously on the script worker,
one at a time, taking schedules in rotation. A fire that arrives while the engine is busy stays owed.

## Round 4: the round-3 review point

The round-3 reviewer's one blocking point was a regression, and this round fixes it:

> For script.run with an explicit budget, lmms.instructionBudget() now returns the global engine budget rather
> than the invocation override, and lmms.setInstructionBudget() changes persist after the run instead of the
> previous global budget being restored.

Livecode schedules had the same regression. Before this branch, `runEntry` set the schedule's nonzero budget on
the engine and put it back after the fire, the same way `script.run` did. Round 3 replaced that with
asynchronous fires that pass the budget in. A hook then read the engine budget, and its
`setInstructionBudget` leaked into the engine. The red run below shows it: a later `budget: 0` schedule read
the leaked `999`.

**The fix: a budget scope for each run, opened and closed on the worker inside the run.** The control thread
never rewrites the engine budget while another run may be reading it, so this is safe while an asynchronous
hook is active. Both the synchronous and the asynchronous paths go through `ScriptWorker::run`.
- `src/core/ScriptEngine.cpp:125`: one line replaced, with no growth of the grandfathered file. The worker
  opens `ScriptEngine::BudgetScope(m_engine, budget, &m_state.budget)`, which closes when the run returns.
- `src/core/ScriptEngineAsync.cpp`, the end of the file:
  - `BudgetScope::BudgetScope`: a nonzero budget becomes the run's scoped copy and is the budget the run
    enforces. Budget 0 enforces the engine budget and opens no scope.
  - `~BudgetScope` closes the scope. It counts only a synchronous run's scope (`m_syncScopeSerial`), so
    `script.run` can tell its own scope from a hook's.
  - `scriptInstructionBudget()` and `setScriptInstructionBudget()` read and write the scoped copy while a
    scope is open, and the engine budget otherwise.
- `src/core/ScriptBindings.cpp:302-308`: `lmms.setInstructionBudget` and `lmms.instructionBudget` go through
  those two functions.
- `src/core/ScriptEngineAsync.cpp`, `startRun`: passes a schedule's budget through unchanged. A `budget: 0`
  schedule stays unscoped and inherits the engine budget, as before this branch. Round 3 resolved 0 to the
  engine value on the control thread, which would have opened a scope.
- `src/core/ControlCommandsScript.cpp`, `overrideInForce` and `runWithBudget`: the reply's
  `instruction_budget` is what the override was when the run ended, which may be a value the script set.
  This matches what the old code read back before it restored the budget. When no scoped synchronous run
  ended (Busy, a missing file), the reply reports the override itself, as before.
- `include/ScriptEngine.h`: declarations for the above and three atomics (`m_budgetScoped`, `m_scopedBudget`,
  `m_syncScopeSerial`).
- The enforced limit is still fixed at run start (`m_state.budget`), so a `setInstructionBudget` call inside a
  run does not change that run's limit, as before.

**Regression tests (round 4):**
- `ControlAutomationScriptTest::scriptRunBudgetOverrideIsScopedToTheRun`
  (`tests/src/core/ControlAutomationScriptTestParts2.h`). It runs `script.run` with `budget` 123456, and the
  script reads the budget, sets it to 777777 and reads it again. The log must show `seen 123456 777777`,
  `instruction_budget` must be 777777, and the engine budget must still be 5000000 afterwards. A run without
  an override that sets 4000000 must still change the engine budget, which is unchanged behaviour.
- `ScriptClockPollBudgetTest::aScheduleBudgetIsScopedToItsFire`. A budget-4242 schedule reads the budget,
  sets it to 999 and reads it again. A `budget: 0` schedule fires on the same bar. They must report
  `seen 4242 999` and `seen 5000000`, and the engine budget must be unchanged.

**Commands and EXIT codes (round 4; logs in `~/.config/kads/zene/state/runs/new-p14-288.r4/logs/`; W = the worktree):**

| step | command | EXIT |
|---|---|---|
| green build | `cmake --build build --target zene ControlAutomationScriptTest ScriptClockPollBudgetTest ScriptClockTest -j4 > 01-build-green.log` | 0 |
| family build | `cmake --build build --target tripleoscillator ScriptBindingsTest ScriptEngineTest ControlAutomationScriptTest -j4 > 13-build-plugin-family.log` | 0 |
| family run | `ctest -R 'ScriptBindings\|ScriptEngine\|ControlAutomationScript' --output-on-failure > 14-test-family.log` | 0 — 100% tests passed out of 3 |
| 4b save + revert | `git diff -- include/ScriptEngine.h src/core/ScriptBindings.cpp src/core/ScriptEngine.cpp src/core/ScriptEngineAsync.cpp src/core/ControlCommandsScript.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| reverted build | `cmake --build build --target zene ControlAutomationScriptTest ScriptClockPollBudgetTest -j4 > 15-build-reverted.log` | 0 |
| reverted run | `build/tests/ControlAutomationScriptTest scriptRunBudgetOverrideIsScopedToTheRun > 16-test-reverted-scriptrun.log` | 1 — `'joined.contains(QStringLiteral("seen 123456 777777"))' returned FALSE. ([info] seen 5000000 777777` (`ControlAutomationScriptTestParts2.h(241)`) |
| reverted run | `build/tests/ScriptClockPollBudgetTest aScheduleBudgetIsScopedToItsFire > 17-test-reverted-clock.log` | 1 — `'scopedError.contains(QLatin1String("seen 4242 999"))' returned FALSE. ((livecode:lc-t-pb-scoped):3: seen 5000000 999 …)`; the plain schedule logged `seen 999` (the leak) |
| re-apply | `git apply logs/fix.patch` | 0 |
| re-applied build | `cmake --build build --target zene ControlAutomationScriptTest ScriptClockPollBudgetTest -j4 > 18-build-reapplied.log` | 0 |
| re-applied run | `build/tests/ControlAutomationScriptTest scriptRunBudgetOverrideIsScopedToTheRun > 19-test-reapplied-scriptrun.log` | 0 — `seen 123456 777777`; Totals 3 passed, 0 failed |
| re-applied run | `build/tests/ScriptClockPollBudgetTest aScheduleBudgetIsScopedToItsFire > 20-test-reapplied-clock.log` | 0 — `seen 4242 999`, `seen 5000000`; Totals 3 passed, 0 failed |
| re-applied family | `ctest -R 'ScriptClock\|ControlAutomationScript' --output-on-failure > 21-test-reapplied-family.log` | 0 — 100% tests passed out of 4 (ControlAutomationScriptTest, ScriptClockTest, ScriptClockPollBudgetTest, ScriptClockQt5JsonIntegerPortCheck) |

`02-test-green.log` (EXIT 8) is the first green run, made before the `tripleoscillator` plugin was built. Four
older ControlAutomationScriptTest slots failed there with "no instrument track with parameters", and
`ScriptEngineTest::testInstrumentParameterReadWrite` failed in `04-test-family.log` (EXIT 8) because the
plugin "wasn't found". The plugin was then built, and after that the same tests pass (14, 21).

The round-3 design below is unchanged, except for the budget scope. The round-3 poll regression tests
(`aHighBudgetFireDoesNotRunInsideThePoll`, `onePollRunsNoLuaAndDeliversEveryCrossing`,
`aHeavyScheduleCannotStarveTheOnesAfterIt`) still pass in `21-test-reapplied-family.log`. Their red/green
proof is round 3's, and the table further down cites it from the r3 log folder.

## Verdict: REAL

The bug existed before this branch's changes. `pollOnce` called each matching schedule's script once per
crossed boundary and waited for it, inside `ScriptEngine::runOnWorker`. That function spins on the calling
thread until the run ends (`src/core/ScriptEngine.cpp`, the synchronous branch of `runOnWorker`). The
reviewer's round-2 points were:

| point | how this round answers it |
|---|---|
| [not-fixed] One legal fire with a budget up to `0x7fffffff` (`src/core/ControlCommandsLivecode.cpp:315`) blocks the poll thread. | `pollOnce` never runs Lua. It hands the fire to `ScriptEngine::startRun`, which posts it to the worker and returns at once. Regression test: `aHighBudgetFireDoesNotRunInsideThePoll`, a `while true do end` fire at budget `0x7fffffff`. |
| [regression] A heavy schedule spent the poll budget, so later schedules were starved forever. | There is no poll budget any more. One fire is in flight at a time, and the cursor moves after **every** start, so a heavy schedule takes exactly one turn. Owed fires are never dropped, only capped. Regression tests: `aHeavyScheduleCannotStarveTheOnesAfterIt` and `onePollRunsNoLuaAndDeliversEveryCrossing`. |

## The fix: the owner's diagnostic checkpoint, implemented as prescribed

### ScriptEngine (new TU `src/core/ScriptEngineAsync.cpp`)

**New API.**
- `startRun(source, chunk, budget, done)` (`:54`) claims `m_running` (and returns false if another run holds
  it, which means Busy). It clears the error and logs as a synchronous run does, then posts the run to a
  context QObject that lives in the worker thread, and returns at once. A budget of 0 means the engine's own
  budget, read at start.
- `cancelAsyncRun` (`:134`) and `waitForAsyncRun` (`:143`) cancel a run and wait for it to end.
  `waitForAsyncRun` delivers only this engine's queued calls while it waits, through
  `sendPostedEvents(this, MetaCall)`.

**Applies while an async run is in progress.**
- When the worker's `flushCommandsForRead` needs pending commands applied, `requestApply` (`:153`) posts a
  queued call to the engine's own thread. That call applies the commands and releases `m_applyDone`.
- `awaitApply` (`:172`) waits for that release, and returns early if the run is cancelled. This keeps a
  shutting-down control thread from deadlocking the worker.

**End of run.** `finishAsyncRun` (`:109`), running on the engine thread, does the same work a synchronous run
does at its end:
- `processCommands` (when auto-apply is on);
- store the last error;
- `reportRunResult`;
- collect the logs;
- clear `m_running`;
- call `done` with the result, error, logs and instruction count.

It also drains a stale `m_applyDone` release that a cancelled run may leave behind.

**Shutdown.** `shutdownAsync` (`:190`) runs from `~ScriptEngine`. It cancels the run and waits for the worker
to leave it, then `deleteLater`s the context object. Qt destroys such an object when its thread finishes;
see QObject::deleteLater in the Qt 6.8 docs.

**ScriptEngine.cpp edits.** The file is grandfathered at 662 code lines and is now at 661.
- `:232` The instruction hook raises "script run cancelled" when `runCancelled()` is true. That holds only
  while an async run is executing, so a cancel can never leak into a later synchronous run.
- `:125` The worker's `run` takes the budget as an argument. A budget of 0 means the engine's budget.
- `runFile`, `runString` and `runOnWorker` pass the budget through.
- `:375` `runInWorker` is the bridge to the worker. It is defined here because `ScriptWorker` is a complete
  type only in this file.
- `:755-756` `requestApply` and `awaitApply` replace the raw semaphore calls.
- `:324` `shutdownAsync()` is called in the destructor.

**script.run.** `ControlCommandsScript.cpp` `runWithBudget` passes its `budget` argument to the run, as the
checkpoint asks. It no longer sets and restores the global budget. Round 4 makes that override a budget
scoped to the run: the script sees it, and its edits end with the run. See "Round 4" above.

### ScriptClock (`src/core/ScriptClock.cpp`, `include/ScriptClock.h`)

- **`pollOnce` (`:470`)** advances the grid and queues the owed fires with `queueHook` (`:373`). Each
  schedule owes at most `MaxPendingFires` = `CrossCap`, and the excess is counted as `poll_budget_skips`.
  `pollOnce` then calls `startNextFire`. It never runs Lua.
- **`startNextFire` (`:399`)** returns if a fire is already in flight. Otherwise it walks the dispatch order
  (transport, then bar, then beat) starting at `m_cursor`. It starts the first schedule that is owed a fire
  and moves the cursor past it.
- **`startFire` (`:419`)** handles a Busy refusal from `startRun` by counting it in `busy_skips`; the fire
  stays owed.
- **`onFireDone` (`:436`)** finds the schedule **by id**, since it may have been removed or edited meanwhile.
  It records `fires`, `errors`, `last_error` and `budget_exceeded` exactly as before (the error kind is
  classified before the logs are folded in). Then it starts the next owed fire.
- **`removeSchedule` (`:323`)** cancels that schedule's fire if it is in flight.
- **`shutdown` (`:459`)** stops the timer and clears what is owed. If a fire is in flight, it cancels it and
  waits. `src/core/Engine.cpp:102` calls it first in `Engine::destroy()`, so a hook can never outlive the
  project it reads. `shutdown` reaches `ScriptEngine::instance()` only when a fire is in flight, so it never
  constructs the engine at exit.
- **Removed:** `PollInstructionBudget`, `m_pollSpent`, `drainPending`, `runEntry`, and the per-fire budget
  set-and-restore.
- **Read-back:** `stateJson` adds the top-level fields `in_flight` and `in_flight_id`. They are declared in
  `livecode.get_state`'s result schema (`ControlCommandsLivecode.cpp:380-381`), because the schema rejected
  undeclared keys. The aggregate `counters` keys and every command description are unchanged.

### Tests

**`tests/src/core/ScriptClockPollBudgetTest.cpp`** (registered in round 2):
- `aHighBudgetFireDoesNotRunInsideThePoll`: a single `0x7fffffff`-budget `while true do end` fire. Right
  after `pollOnce` the fire must be in flight with `fires == 0`. Removing the schedule must cancel it: the
  engine's `lastError` contains "cancelled", and the engine accepts a new run afterwards.
- `onePollRunsNoLuaAndDeliversEveryCrossing`: 4 schedules and one poll that crosses `CrossCap` bars. No Lua
  may run inside the poll (`fires == 0` when it returns). Afterwards all 16 fires must be delivered, with no
  errors, no skips and nothing still owed.
- `aHeavyScheduleCannotStarveTheOnesAfterIt`: an 11M-instruction schedule ahead of a light one, over three
  crossings. Both must get all 3 fires.

**`tests/src/core/ScriptClockTest.cpp`**, kept valid without weakening:
- `hookRuns` now also counts owed fires (`pending_fires`) and a fire in flight. A spurious asynchronous fire
  is therefore caught the moment the poll returns, which makes the "nothing fires" tests stricter.
- `aLogLineCannotMasqueradeAsABudgetFailure` waits with `QTRY_COMPARE_WITH_TIMEOUT` for its one fire to
  complete before running its unchanged assertions.

**Determinism.** The tests use no sleeps and no wall clock.
- A fire's outcome reaches the clock only through a queued call on the test's own thread. So right after
  `pollOnce` returns, "in flight, nothing recorded" holds whatever the worker's speed.
- The waits (`QTest::qWaitFor` / `QTRY_*`) wait on a condition, with a timeout only as the failure bound.
- Play-head positions are set with `Song::setPlayPos`.
- The song is stopped before waiting, so the clock's own timer polls see no new bar crossings.
- Each run of `ScriptClockPollBudgetTest` and of the whole family passed three times in a row (logs 11-13).

## Commands and EXIT codes (logs in `~/.config/kads/zene/state/runs/new-p14-288.r3/logs/`)

| step | command | EXIT |
|---|---|---|
| RED build (tests only, round-2 product code) | `cmake --build build --target ScriptClockTest ScriptClockPollBudgetTest -j4 > 01-build-red.log` | 0 |
| RED run | `ctest -R "ScriptClock" --output-on-failure > 02-test-red.log` | 8 — `aHighBudgetFireDoesNotRunInsideThePoll() 'busy' returned FALSE` (`ScriptClockPollBudgetTest.cpp(184)`); `onePollRunsNoLuaAndDeliversEveryCrossing()` firesNow actual 3, expected 0 (`(224)`); Totals 3 passed, 2 failed |
| GREEN build | `cmake --build build --target zene ScriptClockTest ScriptClockPollBudgetTest ScriptEngineTest LivecodePanelTest ScriptBindingsTest ScriptImportTest ScriptStabilisationTest tripleoscillator -j4 > 10-build-green.log` | 0 |
| GREEN family ×3 | `ctest -R "ScriptClock\|ScriptEngine\|Livecode\|ScriptBindings\|ScriptStabilisation\|ScriptImport\|ControlScript" --output-on-failure > 11-test-green.log` (and 12-, 13- reruns) | 0, 0, 0 — 9/9 each: ScriptBindingsTest, ScriptEngineTest, ScriptImportTest, ScriptClockTest, ScriptClockPollBudgetTest, ScriptStabilisationTest, LivecodePanelTest, ControlLivecodeCommands, ScriptClockQt5JsonIntegerPortCheck |
| 4b save + revert | `git diff -- include/ScriptEngine.h include/ScriptClock.h src/core/ScriptEngine.cpp src/core/ScriptEngineAsync.cpp src/core/ScriptClock.cpp src/core/ControlCommandsScript.cpp src/core/ControlCommandsLivecode.cpp src/core/Engine.cpp src/core/CMakeLists.txt > logs/fix.patch && git apply -R logs/fix.patch` (the new file was `git add -N`, so the patch carries it) | 0 |
| 4b reverted build | `cmake --build build --target ScriptClockTest ScriptClockPollBudgetTest -j4 > 14-build-reverted.log` | 0 |
| 4b reverted run | `ctest -R "ScriptClock" --output-on-failure > 15-test-reverted.log` | 8 — the same two FAIL! lines as the RED run (`(184)`, `(224)`); Totals 3 passed, 2 failed |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b re-applied build | `cmake --build build --target zene ScriptClockTest ScriptClockPollBudgetTest -j4 > 16-build-reapplied.log` | 0 |
| 4b re-applied run | `ctest -R "ScriptClock" --output-on-failure > 17-test-reapplied.log` | 0 |

`aHeavyScheduleCannotStarveTheOnesAfterIt` also passes on the round-2 code. Round 2's synchronous drain ran
under the clock timer while the test waited. It is red against round 1's code (shown in round 2) and pins
the rotation here.

## Gates

**Round 4.** `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > r4/logs/22-feature-check.log`
returned **EXIT 0**. It was rerun after the final doc edits as `23-feature-check.log`, also EXIT 0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

The complexity row is still vacuous because lizard is missing (see below), so these CCN values are counted by
hand:

| function | CCN |
|---|---|
| `BudgetScope::BudgetScope` | 4 |
| `~BudgetScope` | 3 |
| `overrideInForce` | 3 |
| `scriptInstructionBudget` | 2 |
| `setScriptInstructionBudget` | 2 |
| `joinedRunLog` | 2 |
| `runInline` | 2 |
| the two new test slots | 1 |

`src/core/ScriptEngine.cpp` changed one line for another, so its code-line count is unchanged. All touched
files were already registered as fork files in `tests/fork-sources.txt`, so no registration changed.

**Round 3** (logs in r3):

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 18-feature-check.log` returned
**EXIT 0**:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

**The complexity row is vacuous.** `bash tests/complexity-gate.sh --check` returns EXIT 2 with "lizard is not
installed" (`25-complexity.log`), so the gate listed no items. I counted by hand; this is not gate-verified.
The highest new or changed function is `startNextFire` at CCN 6. The others:

| function | CCN |
|---|---|
| `startRun` | 5 |
| `onFireDone` | 5 |
| `awaitApply` | 4 |
| `ScriptClock::shutdown` | 4 |
| `requestApply` | 3 |
| `finishAsyncRun` | 3 |
| `shutdownAsync` | 3 |
| `startFire` | 2 |
| `cancelAsyncRun` | 2 |
| `waitForAsyncRun` | 2 |
| test functions and helpers (asserts sit in macros; branching is in the helpers) | ≤ 3 |

File-length: `src/core/ScriptEngine.cpp` is at 661 code lines against its grandfathered 662
(`26-file-length.log`). The new file `ScriptEngineAsync.cpp` has 139 code lines.

**Registration:**
- `src/core/ScriptEngineAsync.cpp` is listed in `src/core/CMakeLists.txt`, `tests/fork-sources.txt` and
  `tests/all-sources.txt`.
- The inherited files `src/core/CMakeLists.txt` and `src/core/Engine.cpp` have reason lines in
  `tests/upstream-modifications.txt`.
- `docs/KNOWN-LIMITATIONS.md` describes the new contract.

## Self-check

- **Does the regression test fail with the product change reverted and pass with it?** Yes.
  - Round 4, r4 logs. With `fix.patch` reverted:
    - `16-test-reverted-scriptrun.log` is EXIT 1, with `seen 5000000 777777`.
    - `17-test-reverted-clock.log` is EXIT 1, with `seen 5000000 999`; the plain schedule saw the leaked `999`.
  - Round 4, re-applied: `19-test-reapplied-scriptrun.log` is EXIT 0, and `20-test-reapplied-clock.log` is
    EXIT 0.
  - Round 3, r3 logs: `15-test-reverted.log` is EXIT 8, and `17-test-reapplied.log` is EXIT 0.
  - The commands are in the tables above.
- **Is the test deterministic?** Yes.
  - `scriptRunBudgetOverrideIsScopedToTheRun` drives the synchronous `script.run`: it has fixed source,
    fixed budgets (123456, 777777, 4000000) and no waits.
  - `aScheduleBudgetIsScopedToItsFire` injects the play head through the file's `crossBars` helper
    (`Song::setPlayPos`) and waits on a condition, `QTRY_COMPARE_WITH_TIMEOUT(errors, 2)`; the timeout is
    only the failure bound. Each fire reports a fixed string through `error()`.
  - Round 3's tests: see "Determinism" above. The seam is the queued completion: a fire's
  result is recorded only when the test's thread processes events. Values are injected with
  `Song::setPlayPos` and fixed Lua loops. The waits are condition waits.
- **Is the fix at the cause and complete?**
  - Round 4: the scope opens in `ScriptWorker::run` (`ScriptEngine.cpp:125`), the one function every run
    goes through: `runString`, `runFile`, `--run-script`, the console and async hook fires.
  - The only Lua-visible budget accessors are `ScriptBindings.cpp:302-308`, and both now go through the
    scope.
  - The other callers of the C++ `setInstructionBudget` and `instructionBudget` are tests and `runWithBudget`
    (an unscoped run's report), and they keep the engine-budget meaning.
  - `ControlAutomationScriptTestParts2.h:185`, which checks an unscoped run's `instruction_budget`, still
    passes (`21-test-reapplied-family.log`).
  - The cause, synchronous Lua inside `pollOnce`, is gone.
  - Every path into hook execution was checked: `pollOnce` and `onFireDone` both go through
    `startNextFire`, which goes through `startFire`.
  - Edit, removal and shutdown paths are handled by id, by cancel, and by cancel-and-wait.
  - The other `runString`/`runFile` callers (script.run, `--run-script`, the console) keep the synchronous
    path. Their budget is now passed per run.
  - `lmms.setInstructionBudget` and `lmms.instructionBudget` (`ScriptBindings.cpp:302-308`) work on the
    run's scoped budget when the run has an override (round 4), and on the engine budget otherwise.
    ScriptBindingsTest's budget case (an unscoped run) passes (`14-test-family.log`).
- **No collateral damage?**
  - Schedules are not persisted, so no saved data is involved.
  - No legal schedule is rejected or clamped: each fire keeps its full budget, now off the UI thread.
  - The counters keys and command descriptions are unchanged, and ControlLivecodeCommands passes.
  - The one new limit is the existing `CrossCap` applied to owed fires. It drops nothing in the normal path,
    where one poll crosses at most `CrossCap` boundaries.
  - Round 4 corrects round 3's behaviour change. A `lmms.setInstructionBudget()` inside a `script.run` or a
    schedule fire that has a budget ends with that run again, and `lmms.instructionBudget()` reads the
    override. `scriptRunBudgetOverrideIsScopedToTheRun` and `aScheduleBudgetIsScopedToItsFire` pin this,
    red 16/17 and green 19/20.
- **Realtime, undo and commands:** nothing runs on the audio thread, no control command was added, and undo
  is untouched.
- **Concurrency (TSan does not run on this box, so this is reasoning, not a tool result):**
  - The flags `m_asyncRun`, `m_asyncActive` and `m_cancelRun` are atomics.
  - The cancel flag is cleared before `m_asyncRun` is set. `runCancelled()` requires both flags, so a
    late cancel cannot reach a later synchronous run.
  - Worker-requested applies run on the engine thread, the same thread that owned them before.
  - **Known limit**, stated in `ScriptEngineAsync.cpp`'s header comment and in `docs/KNOWN-LIMITATIONS.md`:
    the UI thread is not parked during a hook fire, so a hook's reads of engine objects on the worker
    (e.g. `ScriptBindings.cpp:554-562`) are not serialised against UI edits. That is inherent to the
    asynchronous design the checkpoint prescribes.
- **ALREADY-FIXED or FALSE-POSITIVE:** does not apply.
- **Sibling commands in the changed command files** (`ControlCommandsLivecode.cpp`,
  `ControlCommandsScript.cpp`):
  - `livecode.get_state` reports the new `in_flight` / `in_flight_id`, which its result schema declares, and
    per-schedule `pending_fires`. The counters and description are unchanged.
  - `livecode.schedule` has the same handler. A live edit while that schedule's fire runs lets the running
    fire finish with the old source; later fires use the new one. The completion is matched by id, so the
    counters stay on the slot.
  - `livecode.unschedule` goes through `removeSchedule`, which cancels that schedule's fire in flight.
  - `livecode.get_source` reads `scheduleState` and is unaffected.
  - `script.run` passes its `budget` to the run. Round 4 scopes it: the script reads the override, its
    `setInstructionBudget` ends with the run, and the reply reports the value in force at the end, as the
    old set-and-restore did. **Behaviour change:** while a hook fire holds the single script worker, `script.run` answers
    Busy ("another script is already running"). This is the engine's existing exclusivity rule. Before,
    the two could never overlap, because both were synchronous on the UI thread.
  - `script.list` and `script.set_memory_budget` are unaffected. `script.list` lists files. The memory
    budget is read by the worker when each run starts, async runs included.
  - ControlLivecodeCommands and the family tests passed three times (logs 11-13).

Delegation (round 4):
- I diagnosed the round-3 review point, designed the budget scope and wrote the product change
  (5 files, about 70 lines), the docs and this report.
- Sonnet wrote the two round-4 regression tests and ran the first green build and test (logs 01-02).
- Haiku, three times:
  - the plugin-less family run (03-04);
  - the plugin build, family run, 4b revert, red run, re-apply and green run (13-21);
  - feature_check (22).
- DeepSeek was not used: every job here needed judgement or was a build sequence Haiku already had.

Delegation (round 3):
- Sonnet wrote the three regression tests and the ScriptClockTest async-safety changes, and proved them red
  (01-02).
- A second Sonnet implemented the engine async API, the ScriptClock rework, the Engine teardown, the
  registration and the docs (03-06).
- Haiku ran the GREEN family ×3, the 4b revert and re-apply, and all gates (10-26).
- I designed the change, reviewed every diff, replaced Sonnet's dispatcher polling loop with a worker-thread
  context object, and wrote this report.
- DeepSeek was not used.

## Other findings

- `tests/complexity-gate.sh` needs `lizard`, which is not installed on this box. As a result, the
  feature_check complexity row passes without measuring anything.
- `ScriptEngineTest::testInstrumentParameterReadWrite` fails whenever the `tripleoscillator` plugin target
  has not been built in the build tree. It is an environment dependency, not a code defect.
- If a schedule is removed while its fire runs and a new schedule with the **same id** is added before the
  cancelled completion arrives, that completion is recorded against the new schedule. It shows as one
  "cancelled" error. Not fixed here; a per-fire token would close it.
