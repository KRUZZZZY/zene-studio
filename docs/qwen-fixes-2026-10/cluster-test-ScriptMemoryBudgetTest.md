FIXED

# cluster test-ScriptMemoryBudgetTest — state-creation failures blamed the budget for a system refusal

The finding arrived with an empty title (`{"cluster": "test-ScriptMemoryBudgetTest", "title": ""}`),
so the first step was to re-run the named test on this branch and inspect the code it points at.

## What was already fixed here, and what was not

The original patrol defect for this test (an allocation request above `PTRDIFF_MAX`
handed to `realloc()`, counted inconsistently) is **already fixed on this branch**:
the guard is at `include/ScriptMemoryBudget.h:129-137` (`nsize > MaxObjectSize`
is counted as `failed` and refused before `realloc()`), and the unmodified test
passed on first run here (`test-1.log`, exit **0**).

Inspecting the siblings of that fix found one remaining door with the identical
misattribution the earlier fixes removed from the run path:

| Evidence | Where |
|---|---|
| Contract: `failed` (system refusals) is "kept apart from `refused` because the two have different causes and a client can only act on one of them: raising the budget does nothing for a request the machine cannot satisfy" | `include/ScriptMemoryBudget.h:63-69` |
| The run door already honours that contract: `memoryErrorMessage()` branches on `refused == 0 && failed > 0` and reports a system allocation failure instead of budget exhaustion | `include/ScriptMemoryBudget.h:186-197` |
| The state-creation door did not: `stateRefusedMessage()` unconditionally returned "could not create a Lua state within the %1-byte memory budget (the budget is set with script.set_memory_budget)" | `include/ScriptMemoryBudget.h:199-206` before this fix (report `docs/qwen-fixes-2026-10/cluster-testfix-ScriptMemoryBudgetTest.md:210-213` already listed this as an untouched other finding) |
| Sole caller: `lua_newstate()` returning `nullptr` in the script worker, which stores this message as the run error | `src/core/ScriptEngine.cpp:106-112` |
| `lua_newstate()` fails on its **single** first allocation (`sizeof(LG)`), so that failure is either a budget refusal (`refused`) or a system refusal (`failed`), never both | `src/3rdparty/lua/lstate.c:367-368` |
| RED output (before the fix): a state whose only failure is `failed=1` reported `could not create a Lua state within the 1048576-byte memory budget (the budget is set with script.set_memory_budget)` | `test-3-red.log`, `test-6-revert.log` |

## Verdict: REAL (remaining sibling), FIXED here

`stateRefusedMessage()` now mirrors `memoryErrorMessage()` exactly
(`include/ScriptMemoryBudget.h:204-216`): when `refused == 0 && failed > 0` it
reports a system allocation failure with the measured live/peak/budget/failure
counts and says raising the budget will not help; otherwise the previous
budget wording is returned byte-for-byte. No limit, counter, allocation or
command behaviour changes — only which of the two already-recorded causes the
message names.

## Regression test

`aSystemFailureCreatingAStateIsNotReportedAsBudgetExhaustion`
(`tests/src/core/ScriptMemoryBudgetTest.cpp:339-366`), in the existing
`ScriptMemoryBudgetTest` file (no new file, no registration change):

- System door: a `ScriptMemoryState` with a 1 MiB budget is driven through
  `ScriptMemoryState::allocate()` with `impossibleSize()` (the existing
  function-local `volatile SIZE_MAX` seam at `:67-76`, so the request reaches
  the allocator instead of being folded away), giving `failed=1, refused=0`;
  `stateRefusedMessage()` must not contain the budget-creation wording and
  must contain "system allocation failure".
- Budget guard: a 1024-byte-budget state driven through `allocate()` with a
  1 MiB+1 request gives `refused=1, failed=0`; the message must still be the
  exact previous budget wording and must not claim a system failure.

## Commands and exit codes (logs in `…/test-ScriptMemoryBudgetTest.r1/logs`)

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target ScriptMemoryBudgetTest -j4` (unmodified branch) | 0 | `build-1.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (unmodified branch) | 0 — original defect already fixed | `test-1.log` |
| `python3 …/qwen/feature_check.py <worktree>` (preliminary) | 0 | `gates-1.log` |
| `python3 …/qwen/submit_check.py <worktree> test-ScriptMemoryBudgetTest` (preliminary, before any change) | 1 — missing report/commit/test at that point | `submit-1.log` |
| `ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest'` (sibling executables not yet built in this tree) | 8 — `Not Run` for the two unbuilt tests | `test-2-family-1.log` |
| `cmake --build build --target ScriptMemoryBudgetTest -j4` (new test, no product fix) | 0 | `build-2-red.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (RED) | **8** — FAIL at `tests/src/core/ScriptMemoryBudgetTest.cpp:347`, message quoted above | `test-3-red.log` |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix applied) | 0 | `build-3-green.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (GREEN) | 0 | `test-4-green.log` |
| `cmake --build build --target tripleoscillator ScriptEngineTest ScriptBudgetActionTest -j4` | 0 | `build-4-family.log` |
| `ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest' --output-on-failure` | 0 — 3/3 passed | `test-5-family-green.log` |
| `git diff -- include/ScriptMemoryBudget.h > logs/fix.patch` | 0 | `fix.patch` |
| `git apply -R logs/fix.patch` | 0 | — |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix reverted) | 0 | `build-5-revert.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (reverted) | **8** — same FAIL at `:347` | `test-6-revert.log` |
| `git apply logs/fix.patch` | 0 | — |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix restored) | 0 | `build-6-reapply.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (restored) | 0 | `test-7-reapply.log` |
| `./ScriptMemoryBudgetTest` (per-slot, restored) | 0 — `Totals: 9 passed, 0 failed` | `test-8-reapply-slots.log` |
| `python3 …/qwen/feature_check.py <worktree>` (fix applied) | 0 — every row PASS | `gates-2.log` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with
  it (exit codes).** Reverted (only `include/ScriptMemoryBudget.h` reversed via
  `fix.patch`): `test-6-revert.log`, ctest exit **8**, FAIL at
  `tests/src/core/ScriptMemoryBudgetTest.cpp:347` with the old budget wording
  quoted in the log. Restored: `test-7-reapply.log`, ctest exit **0**;
  per-slot `test-8-reapply-slots.log`, `Totals: 9 passed, 0 failed`. The first
  RED before the fix (`test-3-red.log`, exit **8**) is the same failure.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It
  drives `ScriptMemoryState::allocate()` directly on the test thread with
  fixed injected values (1 MiB and 1024 budgets, `OneMiB + 1`, and
  `impossibleSize()` — a function-local `volatile` at `:67-76` so the size
  reaches the allocator instead of being constant-folded). No threads, no
  I/O, no timing. The revert run differs from the pass run only in the product
  header.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The only caller of `stateRefusedMessage()` is `src/core/ScriptEngine.cpp:109`
  (confirmed by search), which is exactly the `lua_newstate()`-failed path.
  Siblings: `memoryErrorMessage()` (`include/ScriptMemoryBudget.h:186-197`)
  already branches the same way and keeps the budget wording for refusals —
  `stateRefusedMessage()` now matches it; `ControllerScript::load()`
  (`src/core/ControllerScript.cpp:245-246`) is the other `lua_newstate()`
  caller and already reports the neutral "cannot create a Lua state" with no
  budget misattribution, so it is unchanged (its `m_memory` budget is the
  disabled default at `include/ControllerScript.h:142`; adding a budget there
  would be a feature, not this fix). The allocator's four doors (free,
  impossible size, budget, machine) are untouched.
- **No collateral damage.** Message-only change, taken only when
  `refused == 0 && failed > 0`; the budget branch returns the identical string
  as before (asserted exactly in the new test). No saved data, project
  format, command, undo record or limit is touched, and no caller that
  legitimately exceeds a limit is newly refused — allocation behaviour is
  byte-identical. Family run `test-5-family-green.log`: `ScriptEngineTest`,
  `ScriptMemoryBudgetTest`, `ScriptBudgetActionTest` 3/3, exit **0**.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** The verdict is FIXED for the
  remaining sibling defect. For completeness on the empty finding: the
  original `PTRDIFF_MAX` defect this test cluster was created for is
  ALREADY-FIXED on this branch — guard at `include/ScriptMemoryBudget.h:129-137`
  and the unmodified test passed here before any change (`test-1.log`, exit 0).
  The `stateRefusedMessage()` misattribution above was not fixed by that
  change (it does not touch that function) and is what this fix addresses.
- **Undo / commands / realtime.** No command added or changed (the
  ControlCommandsSnapshot canary is unmoved); no undo step is written by this
  path. Nothing new runs on the audio thread: the changed function is called
  only from the script worker on state creation (`src/core/ScriptEngine.cpp:106-112`)
  and uses the same `QStringLiteral`/`arg` already used there. TSan does not
  run on this box; the reasoning is static — the state is worker-local, as the
  header documents (`include/ScriptMemoryBudget.h:49-55`).
- **Registration.** No file added. Both changed files were already registered:
  `include/ScriptMemoryBudget.h` in `tests/fork-sources.txt:1438` and
  `tests/src/core/ScriptMemoryBudgetTest.cpp` in `tests/all-sources.txt:3355`;
  neither is inherited, so `tests/upstream-modifications.txt` is untouched.
  `gates-2.log` rows (fork-sources, all-sources-reproduce, complexity,
  file-length) all PASS; the new test function and the added branch are within
  CCN 10 (complexity row: "no new item in your files").
- **Platforms.** Only `QStringLiteral`/`.arg()` on `quint64`, already used in
  this header; `<limits>` was already included for `MaxObjectSize`. No
  Qt-6-only API, no POSIX header, no new allocation path.

## Other findings

- The sibling test executables were not built in this worktree initially:
  `test-2-family-1.log` shows `ScriptEngineTest`/`ScriptBudgetActionTest` as
  "Not Run" (exit 8) until `tripleoscillator`, `ScriptEngineTest` and
  `ScriptBudgetActionTest` were built (`build-4-family.log`, exit 0), after
  which the family passes 3/3 (`test-5-family-green.log`). Build-tree state,
  not product behaviour — same note as the previous round's report.
- `ControllerScript`'s Lua memory budget stays at the disabled default
  (`include/ControllerScript.h:142`, never assigned in `ControllerScript.cpp`);
  only the instruction hook bounds it. Left unchanged: giving it the script
  engine's budget would be a feature with its own caller-visible limits, and
  its state-creation error message does not misattribute the cause.
