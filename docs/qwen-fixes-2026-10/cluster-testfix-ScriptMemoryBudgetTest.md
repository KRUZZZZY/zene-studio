FIXED

# cluster testfix-ScriptMemoryBudgetTest — the allocator handed `realloc()` a size no allocator may be asked for

Finding (Luna patrol): base-green — `ScriptMemoryBudgetTest` fails on the fix base 050/m0-train-57
(`aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`: `allocate(impossible size)` does not
return `nullptr`). Reproduced here before touching anything: `test-1.log`, `ctest -R
ScriptMemoryBudgetTest` **exit 8**, failing at `tests/src/core/ScriptMemoryBudgetTest.cpp:265`.

## Verdict: REAL — the test is right, the allocator's answer was left to the optimiser

| Evidence | Where |
|---|---|
| The failing statement: `QVERIFY(ScriptMemoryState::allocate(&system, nullptr, 0, static_cast<std::size_t>(impossible)) == nullptr)` — `impossible` is `SIZE_MAX`, the budget is 0, so only the system can refuse | `tests/src/core/ScriptMemoryBudgetTest.cpp:265-266` (`:276` in this worktree after the added helper) |
| The allocator hands any size straight to `realloc()`: `void* block = std::realloc(pointer, nsize);` | `include/ScriptMemoryBudget.h:112` at base `005dcb2171` |
| The size is above `PTRDIFF_MAX`, where the request is undefined rather than refused — GCC says so itself: `error: argument 1 value '18446744073709551615' exceeds maximum object size 9223372036854775807 [-Werror=alloc-size-larger-than=]`, `note: in a call to built-in allocation function 'void* __builtin_malloc(long unsigned int)'` | `gcc-diag.log`, built against the base header (exit 1); the same error appeared in the real test build when the size was a plain constant (`build-5-revert.log`, first revert attempt, since overwritten by the refit) |
| **In the failing binary the `realloc()` call is not there at all.** In the emitted assembly of `_ZN22ScriptMemoryBudgetTest55aSystemAllocationFailure...Ev.isra.0` (compiled with the real flags, `-O2 -g -DNDEBUG -Wall -Werror`) the only calls are QTest/QString: GCC loaded `impossible`, skipped the `nsize == 0` branch, took the success path (`live = nsize`) and returned an undefined pointer value, so `failed` was never counted | `scratch/test-O2.s` (`c++ -S` of the test TU with `compile_commands.json`'s flags), searched for `realloc`/`malloc`/`call` — no allocation call in the function |
| The outcome is decided by the optimiser, not by the allocator: adding one diagnostic call to the test made GCC keep the call, and the same expression then returned `NULL` with `failed=1` (`DIAG nsize=18446744073709551615 direct_realloc=0x0 allocate=0x0 failed=1`) | `test-2-diag.log` |
| The contract the test checks is the header's own: `failed` counts "allocations the SYSTEM refused … kept apart from `refused` because the two have different causes and a client can only act on one of them" | `include/ScriptMemoryBudget.h:60-66` at base |

A separate standalone program against the same header at `-O2` *does* return `NULL`
(`scratch/probe-allocate-O2`, `failed=1`), which is why this is not reproducible outside the test
binary: the answer depends on the code the optimiser emits around the call. That is the defect.

## Fix (product code, 1 file)

The allocator refuses a request above the largest object C can represent, before `realloc()` sees it,
and counts it as a system allocation failure:

```cpp
if (nsize > MaxObjectSize)          // include/ScriptMemoryBudget.h:129
{
    ++memory->failed;
    return nullptr;
}
```

with `static constexpr std::size_t MaxObjectSize = static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());`
(`include/ScriptMemoryBudget.h:77`). The check sits after the free branch (a free of any size is
still a free) and **before** the budget check, deliberately: no budget can make a size above
`PTRDIFF_MAX` satisfiable, so it must not be reported as budget exhaustion — which is exactly what
`memoryErrorMessage()` and `ScriptEngine.cpp:152` then say. Placing it first also removes the
`live + (nsize - held)` wrap-around for such sizes. `refused`/`live`/`peak` are untouched; Lua's own
requests are far below the limit, so no working caller is affected.

### Round 2 — the complexity ratchet (the sent-back item)

Round 1 put the guard inline in `ScriptMemoryState::allocate`, which took that function from CCN 11
to 12, and the pre-review check refused it (`RATCHET REGRESSION:
lmms::ScriptMemoryState::allocate@94-151@include/ScriptMemoryBudget.h CCN rose 11 -> 12`). Reproduced
here before touching it (`gate-1-complexity-before.log`, complexity gate exit **1**), then fixed by
splitting the function instead of growing it, as the check asked:

| Part | Where | Role |
|---|---|---|
| `allocate()` | `include/ScriptMemoryBudget.h:94-105` | the entry point `lua_newstate()` is given: the NULL-userData pass-through, then one call to `resizeBlock()` |
| `resizeBlock()` (private, new) | `include/ScriptMemoryBudget.h:114-165` | the accounting half: free, impossible size, budget, machine — the branches that used to be in `allocate()` |

No behaviour changed in the split: the free path, the budget test, the `realloc` call and the two
counters are the same statements with `memory->` written as `memory.`, and `allocate()` passes
exactly the `held` value the old line computed (`pointer != nullptr ? osize : 0`). The gate now
reports `improved: lmms::ScriptMemoryState::allocate … is no longer over CCN 10` and exits **0**
(`gate-2-complexity-after.log`); no new function is over CCN 10, so `resizeBlock()` is inside the
same limit. The checker that sent round 1 back now passes:
`kads_submit_extra.py --base 005dcb2171` → exit **0**, "weakening, registration and ratchet checks
pass against base 005dcb2171" (`gates-2-submit-extra.log`).

The baseline entry for `allocate` is now dead weight; it was left in
`tests/complexity-baseline.tsv` because re-anchoring a baseline is not a fix's business.

## Regression tests

`tests/src/core/ScriptMemoryBudgetTest.cpp`, run as ctest `ScriptMemoryBudgetTest` (test #434):

- `aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` (pre-existing, `:265`) — the case the
  patrol reported; fails on the base, passes with the guard.
- `anImpossibleSizeIsRefusedAsASystemFailure` (new, `:305`) — an impossible size **with a 1 MiB
  budget in force** is refused, counted as `failed` (1), not as `refused` (0), charges nothing
  (`live == 0`), and is not reported as budget exhaustion; then the same function's other door (a
  held block asked to grow to that size) is refused and stays counted (`live == 64`). The size is
  read through `impossibleSize()` (`:72`, a function-local `volatile`), so the request reaches the
  allocator instead of being folded at compile time.

  The budget is set on purpose. With the budget disabled, the unfixed code reaches `realloc()`,
  which happens to return `nullptr` when the optimiser keeps the call — a test that then passes
  without the fix would prove nothing (an earlier draft did exactly that: it is why the grow door is
  asserted inside this method and not in a method of its own). With a budget in force the unfixed
  code returns at the budget branch, so the two implementations differ in a way no optimiser can
  erase: `budgeted.failed` 0 vs 1, `budgeted.refused` 1 vs 0 (`test-6-revert.log`).

No skip, no weakened assertion, no existing test changed.

## Commands and exit codes — round 1 (logs in `…/testfix-ScriptMemoryBudgetTest.r1/logs`)

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target ScriptMemoryBudgetTest -j4` (base header) | 0 | `build-1.log` |
| `cd build/tests && ctest -R ScriptMemoryBudgetTest --output-on-failure` (base header) | **8** — `FAIL! … 'ScriptMemoryState::allocate(&system, nullptr, 0, static_cast<std::size_t>(impossible)) == nullptr' returned FALSE`, `Loc: tests/src/core/ScriptMemoryBudgetTest.cpp(265)` | `test-1.log` |
| `c++ -S` of the test TU with `compile_commands.json`'s flags (assembly evidence) | 0 | `scratch/test-O2.s` |
| `c++ … -Wall -Werror` of a 3-line probe against the **base** header, same impossible size | **1** — `-Werror=alloc-size-larger-than=` for `include/ScriptMemoryBudget.h:112` | `gcc-diag.log` |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix applied) | 0 | `build-4-green.log`, `build-6-reapply.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (fix applied) | **0** — 100% passed | `test-4-green.log`, `test-7-reapply.log` |
| `./ScriptMemoryBudgetTest` (per-slot) | 0 — `Totals: 8 passed, 0 failed` | `test-8-reapply-slots.log` |
| `git diff -- include/ScriptMemoryBudget.h > logs/fix.patch` | 0 — 57 lines | `fix.patch` |
| `git apply -R logs/fix.patch` | 0 | |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix reverted) | 0 | `build-5-revert.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (fix reverted) | **8** — `Actual (budgeted.failed): 0, Expected (quint64(1)): 1` at `:311` **and** the patrol's `:276` | `test-6-revert.log` |
| `git apply logs/fix.patch` | 0 | |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix restored) | 0 | `build-6-reapply.log` |
| `ctest -R ScriptMemoryBudgetTest --output-on-failure` (fix restored) | **0** | `test-7-reapply.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — every row PASS | `gates-2.log` |
| `cmake --build build --target tripleoscillator -j4` (see Self-check: the family test needs it) | 0 | `build-8-plugin.log` |
| `ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest'` | **0** — 3/3 passed (ScriptEngineTest, ScriptMemoryBudgetTest, ScriptBudgetActionTest) | `test-12-family-final.log` |

## Commands and exit codes — round 2, the ratchet fix (logs in `…/testfix-ScriptMemoryBudgetTest.r2/logs`)

| Command | Exit | Log |
|---|---:|---|
| `bash tests/complexity-gate.sh --check` (round 1's inline guard, reproduced) | **1** — `REGRESSION: lmms::ScriptMemoryState::allocate@94-151@include/ScriptMemoryBudget.h CCN rose 11 -> 12` | `gate-1-complexity-before.log` |
| `bash tests/complexity-gate.sh --check` (after the split) | **0** — `improved: lmms::ScriptMemoryState::allocate … is no longer over CCN 10`, `PASS (check mode: no regressions)` | `gate-2-complexity-after.log` |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (split applied) | 0 | `build-1-green.log` |
| `cd build/tests && ctest -R ScriptMemoryBudgetTest --output-on-failure` (split applied) | **0** — 100% passed | `test-1-green.log` |
| `git diff 005dcb2171 -- include/ScriptMemoryBudget.h > logs/fix.patch` | 0 — 118 lines (the whole product change, base to this branch; round 1's `git diff` could be plain because the change was uncommitted, this round's is committed) | `fix.patch` |
| `git apply -R logs/fix.patch` (product file back to the base) | 0 | |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (base header) | 0 | `build-2-revert.log` |
| `cd build/tests && ctest -R ScriptMemoryBudgetTest --output-on-failure` (base header) | **8** — `Totals: 6 passed, 2 failed`; `:276` and `:311` | `test-2-revert.log` |
| `git apply logs/fix.patch` | 0 | |
| `cmake --build build --target zene ScriptMemoryBudgetTest -j4` (fix restored) | 0 | `build-3-reapply.log` |
| `cd build/tests && ctest -R ScriptMemoryBudgetTest --output-on-failure` (fix restored) | **0** — 100% passed | `test-3-reapply.log` |
| `./ScriptMemoryBudgetTest` (per-slot, fix restored) | 0 — `Totals: 8 passed, 0 failed` | `test-4-reapply-slots.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** — every row PASS | `gates-1-feature-check.log` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 005dcb2171 --worktree <worktree>` | **0** — "weakening, registration and ratchet checks pass against base 005dcb2171" | `gates-2-submit-extra.log` |
| `cmake --build build --target tripleoscillator -j4` (the family test needs the plugin in this tree) | 0 | `build-5-plugin.log` |
| `cmake --build build --target ScriptEngineTest ScriptBudgetActionTest -j4` (split applied) | 0 | `build-6-family.log` |
| `cd build/tests && ctest -R 'ScriptMemoryBudgetTest\|ScriptEngineTest\|ScriptBudgetActionTest' --output-on-failure` (split applied) | **0** — 3/3 passed | `test-6-family-final.log` |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `test-6-revert.log`, ctest exit **8** (`aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`
  `:276` and `anImpossibleSizeIsRefusedAsASystemFailure` `:311`). Restored: `test-7-reapply.log`,
  ctest exit **0**; per-slot `test-8-reapply-slots.log`, `Totals: 8 passed, 0 failed`. The patch was
  made and reversed with the commands and exit codes in the table above.
- **Deterministic, no wall-clock timing, sleeps or races.** The test drives
  `ScriptMemoryState::allocate()` directly with fixed values: a 1 MiB budget, a 64-byte block, and
  `SIZE_MAX` read through `impossibleSize()` (a function-local `volatile`, the same device the
  existing test uses so the request is not folded away). There is no timing, no thread, no sleep and
  no I/O; the two runs differ only in the product code.
- **The fix is at the cause and complete: every caller and sibling checked.** The function's four
  doors are now: free (`nsize == 0`, unchanged), impossible size (new, counted `failed`), budget
  refusal (unchanged, counted `refused`), `realloc` failure (unchanged, counted `failed`) — every
  one returns `nullptr` with exactly one counter moved. The `nullptr` userData path
  (`include/ScriptMemoryBudget.h:99`, plain `realloc` with no accounting) is a different contract
  and stays as it is. The only caller is `ScriptWorker::run` (`src/core/ScriptEngine.cpp:106`,
  `lua_newstate`, Lua's own requests are far below `PTRDIFF_MAX`) and it reads the two counters apart
  through `memoryErrorMessage` (`src/core/ScriptEngine.cpp:152`); `recordRunMemory` reports
  `refused`, unchanged. `lmmsobjs` (which contains `ScriptEngine.cpp`) and `zene` were rebuilt.
  The allocator itself is split so the fix does not move any complexity ratchet: `allocate()`
  (`include/ScriptMemoryBudget.h:94-105`) is the entry point `lua_newstate()` is given and
  `resizeBlock()` (`:114-165`, private) holds the accounting, both inside CCN 10
  (`gate-2-complexity-after.log`). Round 1's inline guard measured 12 and was sent back.
- **The round-1 send-back item (complexity ratchet).** It is gone, not argued with: the gate that
  failed (`gate-1-complexity-before.log`, exit **1**, `CCN rose 11 -> 12`) passes
  (`gate-2-complexity-after.log`, exit **0**), and the checker that produced the verdict passes
  (`gates-2-submit-extra.log`, exit **0**). No baseline was re-anchored:
  `git diff --name-only 005dcb2171..HEAD` lists `include/ScriptMemoryBudget.h`,
  `tests/src/core/ScriptMemoryBudgetTest.cpp` and this report, and never
  `tests/complexity-baseline.tsv` or any other gate file.
- **No collateral damage.** No saved data, project format, command, undo record or limit is touched;
  the only new condition is a size above `PTRDIFF_MAX`, which no working caller passes (Lua's
  allocator requests are object-sized, and the already-refused 1 MiB + 1 case in the same test file
  still takes the budget branch: `test-8-reapply-slots.log`). The family run
  `ctest -R 'ScriptMemoryBudgetTest|ScriptEngineTest|ScriptBudgetActionTest'` is **0**, 3/3
  (`test-6-family-final.log` this round; round 1's is `test-12-family-final.log`). The first round-2
  attempt failed the same way round 1's did (`test-5-family.log`, exit 8: `ScriptEngineTest:
  testInstrumentParameterReadWrite`, `displayName()` "dummy"): `build/plugins` had been reconfigured
  after round 1 and the TripleOscillator binary was gone, so the case could not load its instrument.
  Building `tripleoscillator` (`build-5-plugin.log`, exit 0) and rerunning gave 3/3 with the split in
  place, no code change — the failure is the build tree, not this fix.
  `ScriptEngineTest` first failed
  (`testInstrumentParameterReadWrite`: `displayName()` "dummy" instead of "TripleOscillator");
  `build/plugins/TripleOscillator/` held only `moc_TripleOscillator.cpp_parameters`, no plugin
  binary, so the case could not load its instrument. Building `tripleoscillator`
  (`build-8-plugin.log`, exit 0) made the same test pass with the fix in place — the failure was the
  build tree, not this change.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the
  evidence that it was REAL is the table above (`include/ScriptMemoryBudget.h:112` at base,
  `test-1.log`, `scratch/test-O2.s`, `gcc-diag.log`).
- **Undo / control commands.** None added or changed; no undo step is written by this path (the
  allocator runs on the script worker thread, `src/core/ScriptEngine.cpp:100-113`), so the
  ControlCommandsSnapshot canary is unmoved and the complexity/file-length rows report "no new item
  in your files".
- **Registration.** No product file was added. The two changed files were already registered:
  `include/ScriptMemoryBudget.h` at `tests/fork-sources.txt:1429` and
  `tests/src/core/ScriptMemoryBudgetTest.cpp` at `tests/all-sources.txt:3324`; neither is an
  inherited file, so `tests/upstream-modifications.txt` is untouched. The `fork-sources`,
  `all-sources-reproduce` and `no-upstream-regression` gate rows pass (`gates-2.log`).
- **Platforms.** `<limits>` and `std::numeric_limits<std::ptrdiff_t>::max()` are C++11 and available
  on MSVC/Clang; no Qt-6-only API, no POSIX header, no `windows.h` name. `std::ptrdiff_t` is
  `long long` on 64-bit MSVC, so `MaxObjectSize` is the same value there.
- **Realtime.** Nothing added runs on the audio thread: the change is inside the Lua allocator, which
  runs on the script worker thread (`ScriptEngineTest::testWorkerThreadNotAudioThread` passes).
- **What is not verified here.** The assembly claim is one TU at one optimisation level, reproduced
  with `-S` and the real flags (`scratch/test-O2.s`); a different GCC or `-O` level may choose to keep
  the call, which is exactly why the fix does not depend on it. TSan does not run on this box, so the
  thread reasoning is static.

## Other findings

- `ScriptMemoryState::stateRefusedMessage()` (`include/ScriptMemoryBudget.h:186`) still blames
  the budget when `lua_newstate()` fails because the *system* refused the memory
  (`src/core/ScriptEngine.cpp:107-113`): the same mistake `memoryErrorMessage()` was fixed for, one
  door over. Not touched here — it is a different behaviour from the finding.
- The pre-existing test's comment at `tests/src/core/ScriptMemoryBudgetTest.cpp:266-269` says the
  size is "diagnosed at compile time rather than handed to realloc"; that is true of the warning but
  not of the outcome (GCC deleted the call, which is the bug). Left as written because the case it
  documents is the one the patrol reported.
- `build/plugins/TripleOscillator` is not kept built in this worktree — it was missing again after the
  reconfigure between rounds 1 and 2 — and `ScriptEngineTest::testInstrumentParameterReadWrite` fails
  until `cmake --build build --target tripleoscillator` is run (`test-5-family.log` red,
  `test-6-family-final.log` green, same code). Worth a `check-coverage`-style note so the `Script*`
  family is not read as regressed by every lane that runs it before the plugins.
