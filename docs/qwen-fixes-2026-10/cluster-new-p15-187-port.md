FIXED

# Cluster new-p15-187-port — memory-budget arithmetic can overflow and admit an oversized allocation

Finding (Luna patrol; port of new-p15-187): the Lua memory-budget check added the
requested growth to the live count before comparing it with the budget, so the
unsigned sum could wrap and let an allocation through. This worktree already has
the later `testfix-ScriptMemoryBudgetTest` guard that refuses `nsize > PTRDIFF_MAX`
as a system allocation failure (`include/ScriptMemoryBudget.h:129-137`), but the
budget arithmetic underneath it and the live-count update were still the wrapping
forms:

- `include/ScriptMemoryBudget.h:139` at base: `nsize > held && memory.budget != 0 && memory.live + (nsize - held) > memory.budget`
- `include/ScriptMemoryBudget.h:159` at base: `memory.live = memory.live - held + nsize`

## Verdict: REAL (reproduced on this tree before the fix)

| Evidence | Where |
|---|---|
| The budget comparison was an unsigned addition of `live + (nsize - held)`; with `live = UINT64_MAX - 511`, `budget = 1 MiB` and a 1024-byte request the sum wraps to 512, passes the check, and `realloc` returns a block. | base `include/ScriptMemoryBudget.h:139`; red test `logs/test-1-red.log` exit **8**, `FAIL! ... aLiveCountNearMaxDoesNotWrapPastTheBudget() 'wrapped == nullptr' returned FALSE. (the wrapping request returned a block)`, `tests/src/core/ScriptMemoryBudgetTest.cpp:286` |
| The accounting update wrapped the same way: with `budget == 0` (C++-only uncapped state), the same `live` and request set `live` to 512 instead of saturating. | base `include/ScriptMemoryBudget.h:159`; covered by the same test before the fix |
| The older near-`SIZE_MAX` input is already intercepted by the `MaxObjectSize` guard from `testfix-ScriptMemoryBudgetTest`, so the port drives the same arithmetic through the remaining operand `live` with a request below `PTRDIFF_MAX` (and through the uncapped counter). | `include/ScriptMemoryBudget.h:129-137`; `tests/src/core/ScriptMemoryBudgetTest.cpp:260-299` |

## Fix (product file: `include/ScriptMemoryBudget.h`)

- `exceedsBudget()` (`include/ScriptMemoryBudget.h:175-187`) refuses any growth when
  `live > budget`, then compares `nsize - held` against the remaining
  `budget - live` — no addition of `live` can wrap. `budget == 0` still refuses
  nothing.
- `grownLive()` (`:194-199`) computes `live - held` clamped at zero and saturates
  the result at `UINT64_MAX` instead of wrapping. With a budget enabled
  `exceedsBudget()` keeps it from saturating; it guards the uncapped state.
- `resizeBlock()` now calls those two helpers (`:139`, `:159`); the existing free,
  `MaxObjectSize`, budget-refusal and `realloc`-failure counters/ordering are
  unchanged. The split keeps every function at CCN <= 10.

### Callers, siblings and wider types checked

- `src/core/ScriptEngine.cpp:104-107` opens the worker Lua state with
  `memory.budget = m_engine->memoryBudget()`; the capped path now cannot wrap.
- `include/ControllerScript.h:76,142` and `src/core/ControllerScript.cpp:209,245`
  use the same allocator with `ControllerScript::MemoryBudget = 8 MiB`; the
  uncapped `budget == 0` C++ path is guarded by saturation.
- Free path (`nsize == 0`, `include/ScriptMemoryBudget.h:117-127`) already
  saturated (`live > held ? live - held : 0`) and is unchanged.
- `ScriptMemoryState` public fields and their meanings are unchanged; no saved
  data or interface is affected. Platform-wise the code uses only `<limits>` and
  standard integer types; on 32-bit `size_t` widens into `quint64`, and the
  comparisons remain defined (no underflow: `live <= budget` is checked first).

### Test matrix before editing

- Normal path: a 4 KiB request under a 1 MiB budget is admitted (`live == 4096`).
- Failure: system allocation failure and `nsize > PTRDIFF_MAX` remain existing
  tests; budget refusal increments `refused`, system failure increments `failed`.
- Exhaustion/overflow: near-max `live` with a 1024-byte request under the 1 MiB
  budget must be refused without wrapping (`refused == 1`, `failed == 0`,
  `live` unchanged, null returned).
- Reconfiguration/uncapped path: `budget == 0` with near-max `live` must grow and
  saturate `live` at `UINT64_MAX`; existing `script.set_memory_budget` tests stay
  unchanged.
- Audio-thread constraints: the allocator runs on `ScriptEngine`'s script worker
  thread (`src/core/ScriptEngine.cpp:107-128`) and the UI-thread controller
  script (`src/core/ControllerScript.cpp:245`), never the audio thread; this
  change is arithmetic only (no allocation, lock, wait, log or I/O added).
- Platforms: standard C++20/Qt 5/6/MSVC-compatible; no new headers or platform APIs.

## Regression test

`tests/src/core/ScriptMemoryBudgetTest.cpp:268` —
`aLiveCountNearMaxDoesNotWrapPastTheBudget`:

1. control: 4 KiB under 1 MiB budget admitted, `live == 4096`, `refused == 0`;
2. budgeted wrap: `live = UINT64_MAX - 511`, `budget = 1 MiB`, request 1024 ->
   returns null, `refused == 1`, `failed == 0`, `live` stays `UINT64_MAX - 511`;
3. uncapped wrap: `live = UINT64_MAX - 511`, `budget = 0`, request 1024 ->
   succeeds, `live == UINT64_MAX` (saturated, not wrapped to 512).

Deterministic: fixed values only, no timing, sleeps, threads or I/O; the only
variable is the product code.

## Commands and exit codes (logs in `…/new-p15-187-port.r2/logs`)

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target ScriptMemoryBudgetTest -j4` (test added, product unchanged) | 0 | `build-1.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (RED) | **8** — `aLiveCountNearMaxDoesNotWrapPastTheBudget` failed at `:286` | `test-1-red.log` |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix applied) | 0 | `build-2-green.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (GREEN) | **0** — 1/1 passed | `test-2-green.log` |
| `git diff -- include/ScriptMemoryBudget.h > .../logs/fix.patch` | 0 | `fix.patch` (63 lines) |
| `git apply -R .../logs/fix.patch` | 0 | |
| `cmake --build build --target ScriptMemoryBudgetTest -j4` (reverted) | 0 | `build-3-revert.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (reverted) | **8** — same `:286` failure | `test-3-revert-red.log` |
| `git apply .../logs/fix.patch` | 0 | |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (restored) | 0 | `build-4-reapply.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (restored) | **0** — 1/1 passed | `test-4-reapply-green.log` |
| `cmake --build build --target ScriptEngineTest ScriptBudgetActionTest ControllerScriptTest -j4` | 0 | `build-5-family.log` |
| `ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest\|ControllerScriptTest' --output-on-failure` (first family run) | **8** — `ScriptEngineTest::testInstrumentParameterReadWrite` could not find `tripleoscillator` plugin (build-tree precondition; other 3 passed) | `test-5-family.log` |
| `cmake --build build --target tripleoscillator -j4` (build-tree dependency for the existing family test) | 0 | `build-6-plugin.log` |
| `ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest\|ControllerScriptTest' --output-on-failure` (final) | **0** — 4/4 passed | `test-6-family-final.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — every gate PASS | `gates-1.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p15-187-port` (pre-commit probe) | **1** — only "nothing committed / worktree clean / report missing / tests changed" pending | `gates-2-submit-precommit.log` |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R` exit **0**, build exit **0** (`build-3-revert.log`),
  `ctest -R ScriptMemoryBudgetTest` exit **8** (`test-3-revert-red.log`, failing
  `aLiveCountNearMaxDoesNotWrapPastTheBudget` at `tests/src/core/ScriptMemoryBudgetTest.cpp:286`).
  Restored: `git apply` exit **0**, build exit **0** (`build-4-reapply.log`),
  same ctest exit **0** (`test-4-reapply-green.log`). The patch creation
  (`git diff -- include/ScriptMemoryBudget.h > logs/fix.patch`) exited **0**.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  It calls `ScriptMemoryState::allocate()` directly through the public
  allocator seam with injected fixed values: `budget = 1 MiB`/`0`,
  `live = UINT64_MAX - 511`, normal/uncapped requests 4096/1024 bytes. There is no
  clock, sleep, thread, I/O or randomized input; the only difference between red
  and green is the product-code arithmetic.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  `resizeBlock` now delegates its budget test to `exceedsBudget()`
  (`include/ScriptMemoryBudget.h:175-187`) and its live update to `grownLive()`
  (`:194-199`), keeping the existing free/`MaxObjectSize`/refusal/system-failure
  branches and counters. Callers are `ScriptEngine::ScriptWorker::run`
  (`src/core/ScriptEngine.cpp:104-107`, capped budget from the engine) and
  `ControllerScript::load` (`src/core/ControllerScript.cpp:245`, budget 8 MiB
  from `include/ControllerScript.h:76` set at `src/core/ControllerScript.cpp:209`);
  both work with `ScriptMemoryState`'s
  unchanged public fields. The `budget == 0` C++-only sibling is covered by the
  saturation assertion in the new test. All four script-family ctest targets pass
  (`test-6-family-final.log`, exit **0**).
- **No collateral damage: old projects and saved data load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  The change is confined to in-memory script allocator arithmetic; no project
  format, serialization, command schema, undo transaction or saved data is
  touched. Requests that fit the budget are still admitted (new control assertion
  and existing budget/engine tests pass); `budget == 0` still refuses nothing
  (`exceedsBudget` returns false) and only saturates accounting where the old
  code would have wrapped. Existing tests `aScriptThatExceedsTheMemoryBudgetIsRefused`,
  `theEngineStillRunsAfterARefusedRun`, `theBudgetIsDrivableThroughTheControlSurface`,
  `settingTheBudgetItAlreadyHasRecordsNoUndoStep`,
  `aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` and
  `anImpossibleSizeIsRefusedAsASystemFailure` all pass (`test-4-reapply-green.log`).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  Not applicable: verdict is FIXED and the defect was reproduced on this tree
  (`test-1-red.log`, exit **8**). The older `nsize > PTRDIFF_MAX` route is indeed
  intercepted at `include/ScriptMemoryBudget.h:129-137`, but the live-budget and
  accounting arithmetic remained overflow-prone; the port fixes both helpers and
  tests the residual wrap.
- **Realtime, undo and commands.** No audio-thread code path is touched (script
  worker/UI thread only; arithmetic only, no allocation/free/lock/wait/log added),
  no undo step or control command was added or changed, and the
  ControlCommandsSnapshot canary is untouched (`gates-1.log` all PASS).
- **Registration.** No new product file was added; both changed files are already
  registered (`include/ScriptMemoryBudget.h` in `tests/fork-sources.txt`,
  `tests/src/core/ScriptMemoryBudgetTest.cpp` in `tests/all-sources.txt`), so no
  list edit is required. `feature_check.py` reports all gates PASS (`gates-1.log`,
  exit **0**), including complexity/file-length with no new items in these files.
- **Platforms.** Only standard C++ `<limits>`, `std::size_t` and `quint64`
  arithmetic are used; no Qt-6-only API, POSIX header or platform-specific code.
  The new helpers are under the existing CCN 10 ratchet.

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite` fails in this build tree
  when the `tripleoscillator` plugin has not been built (`test-5-family.log`,
  exit **8**: plugin scan found 0 plugins, `displayName()` = `"dummy"`); after
  `cmake --build build --target tripleoscillator -j4` the same test passes with no
  code change (`test-6-family-final.log`, exit **0**). This is a build-tree
  precondition of the existing test, not caused by this fix.
- `test-1-red.log` also shows the pre-existing `MaxObjectSize` behavior from
  `testfix-ScriptMemoryBudgetTest`; no existing test was weakened or edited.
