FIXED

# cluster new-p14-291: a failing `__tostring` stranded print()'s message buffer

## Verdict

REAL, fixed at the cause. `print()` built its line in a live `QString` and then called
`luaL_tolstring`, which runs the value's `__tostring` through an **unprotected**
`lua_call`. A raise there is a Lua longjmp that jumps out of `print()` past the
`QString`, and a longjmp runs no C++ destructor: the message's heap buffer stayed
allocated for the life of the process. Measured on this branch: 530,960 bytes over 32
failing prints before the fix, 9,808 bytes after it.

## Evidence

- Pre-fix `src/core/ScriptEngine.cpp:264-292` (the `print` binding; the finding's
  line 272 is inside it): `QString message;` at `:269` is live while
  `:277` runs `const char* text = luaL_tolstring(L, i, &length);`.
- `src/3rdparty/lua/lauxlib.c:898-901`: `luaL_tolstring` calls
  `luaL_callmeta(L, idx, "__tostring")`; `lauxlib.c:876-883` shows
  `luaL_callmeta` running that metamethod with `lua_call(L, 1, 1)` (`:881`) -
  unprotected, so the raise propagates. `src/3rdparty/lua/lua.h:15-20` pins the
  vendored Lua at 5.4.8.
- The contract this violated is stated in this tree, in the same subsystem:
  `src/core/ScriptImport.cpp:248-249` says of its pcall'd helpers
  "POD only, so a Lua error unwinding through it skips no C++ destructor".
  `print()` was the one Lua entry point that broke it.
- Reproduction, from the added test on the unmodified product code
  (`logs/test-1.log`, `logs/test-8-red.log`):
  `FAIL!: 'growth < kFailingPrintGrowthLimit' returned FALSE.
  (32 failing prints grew the heap by 530,960 bytes (limit 131,072);
  each message owns a 8192-character buffer that must not outlive the raise)`.
  That is ~16.6 KiB per run, matching one UTF-16 buffer of the 8192-character
  first argument (plus the tab reallocation) never released.
- With the fix (`logs/test-3-margin.log`):
  `heap growth across 32 failing prints: 9808 bytes (limit 131072)` - a 13x margin
  below the limit, a 54x margin below the pre-fix number.

## Cause-level fix

`src/core/ScriptEngine.cpp:264-337`:

- `ScriptWorker::tostringArgument` (`:269-273`) is the protected call's body and
  holds only trivially destructible locals.
- `ScriptWorker::appendArguments` (`:287-315`) is the old loop, unchanged in what it
  computes - same early `break` at the capture cap, same tab separator, same
  `qMin(length, room)` truncation - but each argument is converted with
  `lua_pcall(L, 1, 1, 0)` on a copy of the argument (`:296-302`). A failed conversion
  returns its status and leaves the error object on top of the stack.
- `print` (`:317-337`) keeps the `QString` inside an inner block, so it is destroyed
  before `lua_error(L)` re-raises (`:332-335`). Nothing with a destructor is alive when
  the longjmp leaves the frame.

Behaviour outside the leak is unchanged: the same error object reaches the script with
the same status, the same text, and `print` still logs nothing on the failing path.
`ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit` (cluster new-p16-210's
truncation regression) still passes, so the cap behaves as before. No header changed,
no command, no undo step, and `print` runs on the script worker thread, never on the
audio thread (`ScriptEngine::audioThreadTick` is untouched).

## Regression test

`tests/src/core/ScriptStabilisationTest.cpp:480` `aFailingTostringStrandsNoPrintBuffer`,
with the helpers at `:140-217` (`heapInUseBytes`, `failingTostringPrintScript`,
`heapGrowthAcrossFailingPrints`).

- (a) the raise still fails the run with the metamethod's own error, and no half-built
  line is logged;
- (b) a well-behaved `__tostring` still prints (`takeLogMessages() == {"well-behaved-tostring"}`);
- (c) 32 failing prints, each assembling an 8192-character first argument, must not grow
  the process's in-use heap by more than 128 KiB.

The heap counter is glibc `mallinfo2` (`uordblks + hblkhd`, the blocks malloc still holds),
which is the only way to see a stranded Qt buffer from inside the process; it is behind
`LMMS_TEST_HAVE_MALLOC_COUNTER` (`__GLIBC__` >= 2.33, `stdlib.h`-free `<malloc.h>`), and on
a platform without such a counter half (c) is compiled out while (a) and (b) still run.
This is a Linux/glibc gap, stated here rather than skipped silently. No sleeps, no timing,
no threads: the window contains only deterministic script runs and a warm-up pair.

## Test matrix

| Case | How it is covered | Result |
|---|---|---|
| Normal path: `print` of a value with a working `__tostring` | test (b): `takeLogMessages() == {"well-behaved-tostring"}` | PASS with the fix (`test-11-green.log`) |
| Failure path: `__tostring` raises | test (a): `ScriptError`, error contains `tostring-failed`, no half line logged; `FAIL!` without the fix | FAIL without the fix (`test-8-red.log`, EXIT=8), PASS with it (`test-11-green.log`, EXIT=0) |
| Exhaustion path: message above the 1 MiB capture cap | existing `ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit` (400 x 100000 chars) | PASS (`test-4-family.log`) |
| Leak itself | test (c): 32 failing prints, heap growth < 128 KiB | 530,960 B without the fix, 9,808 B with it |
| Reconfiguration / engine still usable | `init()` resets the engine between slots; `luaErrorIsSurvivedAndTheEngineStaysUsable` in the same file drives runs after failures | PASS (`test-11-green.log`) |
| Audio-thread constraints | `print` is a Lua binding on `ScriptEngine`'s worker thread; no audio-thread file touched, `ScriptEngine::audioThreadTick` unchanged | code read; nothing added on the audio thread |
| Supported platforms | no Qt-6-only API added; `lua_pcall`/`lua_error` are Lua 5.4 C API; the heap counter is glibc-only and guarded | compiled here (Qt 6, gcc/glibc) |

## Commands and exit codes

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-291.r1/logs`. Every command
below ran from the worktree unless it says `build/tests`; the EXIT value is the one the
command wrote into its own log.

| Step | Command | Exit |
|---|---|---:|
| Build the test | `(cmake --build build --target ScriptStabilisationTest -j4 > logs/build-1.log 2>&1; echo EXIT=$? >> logs/build-1.log)` | 0 |
| RED 1 (test added, product unmodified) | from `build/tests`: `(ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$? >> logs/test-1.log)` | 8 - `FAIL! aFailingTostringStrandsNoPrintBuffer`, 530,960 bytes |
| Build the fix | `(cmake --build build --target zene ScriptStabilisationTest -j4 > logs/build-2.log 2>&1; echo EXIT=$? >> logs/build-2.log)` | 0 |
| GREEN 1 | from `build/tests`: `(ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-2.log 2>&1; echo EXIT=$? >> logs/test-2.log)` | 0 - 1/1 |
| Margin probe | from `build/tests`: `(./ScriptStabilisationTest aFailingTostringStrandsNoPrintBuffer -v1 > logs/test-3-margin.log 2>&1; echo EXIT=$? >> logs/test-3-margin.log)` | 0 - 9,808 bytes of 131,072 |
| Family build | `(cmake --build build --target ScriptMemoryBudgetTest ScriptImportTest ScriptBindingsTest ScriptCommandBridgeTest -j4 > logs/build-4.log 2>&1; echo EXIT=$? >> logs/build-4.log)` | 0 |
| Family, with the fix | from `build/tests`: `(ctest -R '^(ScriptStabilisationTest\|ScriptEngineTest\|ScriptMemoryBudgetTest\|ScriptImportTest\|ScriptBindingsTest\|ScriptCommandBridgeTest)$' --output-on-failure > logs/test-4-family.log 2>&1; echo EXIT=$? >> logs/test-4-family.log)` | 8 - 4 pass, `ScriptEngineTest` and `ScriptMemoryBudgetTest` fail (see Other findings) |
| Lua surface checks | from `build/tests`: `(ctest -R '^(LuaApiSurface\|ScriptClockQt5JsonIntegerPortCheck)$' --output-on-failure > logs/test-12-lua-surface.log 2>&1; echo EXIT=$? >> logs/test-12-lua-surface.log)` | 0 - 2/2 |

### Step 4b - the test catches the bug (`logs/step-4b-rerun.log`, plus the first run in `logs/step-4b.log`)

| Step | Command | Exit |
|---|---|---:|
| Write the product patch | `git diff -- src/core/ScriptEngine.cpp > logs/fix.patch` | 0 |
| Reverse it | `git apply -R logs/fix.patch` | 0 |
| Rebuild | `cmake --build build --target zene ScriptStabilisationTest -j4 > logs/build-8-red.log 2>&1` | 0 |
| RED | from `build/tests`: `ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-8-red.log 2>&1` | 8 - `FAIL!: ... grew the heap by 531,056 bytes (limit 131,072)` (`test-8-red.log`) |
| Family RED baseline | from `build/tests`: `ctest -R '^(ScriptEngineTest\|ScriptMemoryBudgetTest)$' --output-on-failure > logs/test-9-family-red.log 2>&1` | 8 - the same two failures as with the fix, so they are pre-existing |
| Restore | `git apply logs/fix.patch` | 0 |
| Rebuild | `cmake --build build --target zene ScriptStabilisationTest -j4 > logs/build-10-green.log 2>&1` | 0 |
| GREEN | from `build/tests`: `ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-11-green.log 2>&1` | 0 - 1/1 |

The first 4b cycle (`logs/step-4b.log`) recorded `TEST_RED_EXIT=8`, `BUILD_RED_EXIT=0`,
`BUILD_GREEN_EXIT=0`, `TEST_GREEN_EXIT=0`; its two in-log `EXIT=` lines were written by a
second `echo` and carry that echo's status, not ctest's, which is why the cycle was rerun
with the exit code captured in a variable (`step-4b-rerun.log` is the authoritative one).

### Gates

| Step | Command | Exit |
|---|---|---:|
| Feature gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1; echo EXIT=$? >> logs/gate-1-feature-check.log` | 0 - `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") |

## Files changed

- `src/core/ScriptEngine.cpp` - `print`/`appendArguments`/`tostringArgument`
- `tests/src/core/ScriptStabilisationTest.cpp` - the regression
- `tests/upstream-modifications.txt` - the inherited-file registration line for the above
- `docs/qwen-fixes-2026-10/cluster-new-p14-291.md` - this report

## Other findings

- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`
  fails on this box with and without this change (`test-9-family-red.log`,
  `test-4-family.log`): an impossible-size request returned non-null. Already recorded
  by cluster new-p12-243 (`docs/qwen-fixes-2026-10/cluster-new-p12-243.md:55`).
- `ScriptEngineTest::testInstrumentParameterReadWrite` fails with
  `"The plugin \"tripleoscillator\" wasn't found or could not be loaded! Reason:
  \"Plugin not found.\""` (`Actual "dummy" vs Expected "TripleOscillator"`), also with and
  without this change; the same environment failure is recorded in
  `docs/qwen-fixes-2026-10/cluster-1659.md:65`.
- Pre-existing, untouched: `print` truncates a single argument with
  `qMin(length, room)` where `length` is a UTF-8 **byte** count (`lua_tolstring`) and
  `room` is a **QChar** count (`message.size()`), so a multi-byte argument can be cut
  short of the cap. Not part of this cluster; changing it would change output.
- Audit scope: the sibling Lua entry points I read - `instructionHook`,
  `restrictedSetHook`, `traceback` (`src/core/ScriptEngine.cpp`), the pcall'd helpers in
  `src/core/ScriptImport.cpp:236-278`, and `ScriptCommandBridge.cpp:59` - hold no C++
  object with a destructor across a Lua call. I did not audit the whole binding surface.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it
  (exit codes).** Yes, both directions, in this session: `git apply -R logs/fix.patch`
  (exit 0), rebuild (`logs/build-8-red.log`, exit 0), `ctest -R '^ScriptStabilisationTest$'`
  -> **exit 8**, `FAIL!: ... grew the heap by 531,056 bytes (limit 131,072)` in
  `logs/test-8-red.log`; `git apply logs/fix.patch` (exit 0), rebuild
  (`logs/build-10-green.log`, exit 0), same ctest -> **exit 0** (`logs/test-11-green.log`).
  The codes are in `logs/step-4b-rerun.log` (`TEST_RED_EXIT=8`, `TEST_GREEN_EXIT=0`).
  The earlier cycle in `logs/step-4b.log` shows the same pair (`TEST_RED_EXIT=8`,
  `TEST_GREEN_EXIT=0`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It drives a fixed
  number of runs (32) of one fixed script and compares two readings of glibc's in-use heap
  (`mallinfo2().uordblks + hblkhd`) taken on the test thread; there is no clock, no sleep,
  no extra thread and no polling. The measurement is warmed up with two runs first so the
  worker thread's allocator arena and the engine's retained strings are behind the
  baseline. The margin is 13x on the passing side (9,808 bytes against a 131,072-byte
  limit, `logs/test-3-margin.log`) and 4x on the failing side (530,960-531,056 bytes), and
  the value is printed by the test (`qInfo`) whenever it runs verbosely, so drift is
  visible rather than hidden.
- **The fix is at the cause and complete: every caller and sibling checked.** `print` was
  the only caller of the old loop; its replacement `appendArguments` keeps the same cap,
  the same tab separator and the same `qMin(length, room)` truncation, and the only new
  requirement - convert protected, build the `QString` after - is enforced by its one
  caller. Siblings read and confirmed consistent: `tostringArgument`,
  `instructionHook`, `restrictedSetHook`, `traceback` in `src/core/ScriptEngine.cpp` hold
  no C++ object with a destructor across a Lua call; the pcall'd helpers in
  `src/core/ScriptImport.cpp:236-278` are documented POD-only and stay that way;
  `src/core/ScriptCommandBridge.cpp:59` uses `lua_tolstring`, which runs no metamethod and
  cannot raise. The truncation sibling (`ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit`,
  cluster new-p16-210) passes with the change (`logs/test-4-family.log`).
- **No collateral damage.** The success path is asserted unchanged (test (b): a working
  `__tostring` still prints, `takeLogMessages() == {"well-behaved-tostring"}`), the failure
  path keeps the same error object, status and text (test (a)), and nothing is logged for
  a print that raised, as before. The 1 MiB cap is untouched (no new limit was added, so
  no other caller can be newly rejected). No saved data is involved: `print` reads no
  project state and the fix adds none, so old projects load and render exactly as before.
  No control command, no undo step, no header change, and no code on the audio thread
  (`ScriptEngine::audioThreadTick` untouched).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.** Not
  applicable - the verdict is FIXED, and the defect was present and measured on this
  branch before the change (`logs/test-1.log`, 530,960 bytes of growth).
