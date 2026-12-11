FIXED

# cluster new-p14-291: a failing `__tostring` stranded print()'s message buffer

## Verdict

REAL, fixed at the cause. `print()` built its line in a live `QString` and then called
`luaL_tolstring`, which runs the value's `__tostring` through an **unprotected**
`lua_call`. A raise there is a Lua longjmp that jumps out of `print()` past the
`QString`, and a longjmp runs no C++ destructor: the message's heap buffer stayed
allocated for the life of the process. Measured: 530,960 bytes over 32 failing prints
before the fix, 9,808 bytes after it.

Round 2 corrects one thing: round 1 fixed the leak but grew the inherited file's code-line
count (662 -> 681), which the file-length ratchet refuses. The conversion and the
assembly now live in `src/core/ScriptConsole.cpp`, and `src/core/ScriptEngine.cpp` is
**646** counted lines - 16 fewer than its baseline - with identical behaviour.

## Evidence

### The defect

- Pre-fix `src/core/ScriptEngine.cpp:264-292` (the `print` binding): `QString message;`
  at `:269` is live while `:277` runs `const char* text = luaL_tolstring(L, i, &length);`.
- `src/3rdparty/lua/lauxlib.c:898-901`: `luaL_tolstring` calls
  `luaL_callmeta(L, idx, "__tostring")`; `lauxlib.c:876-883` shows `luaL_callmeta`
  running that metamethod with `lua_call(L, 1, 1)` (`:881`) - unprotected, so the raise
  propagates. `src/3rdparty/lua/lua.h:15-20` pins the vendored Lua at 5.4.8.
- The contract this violated is stated in this tree, in the same subsystem:
  `src/core/ScriptImport.cpp:248-249` says of its pcall'd helpers "POD only, so a Lua
  error unwinding through it skips no C++ destructor". `print()` was the one Lua entry
  point that broke it.
- Reproduction, from the regression test with the product fix reverted
  (`logs/test-5-red.log`, EXIT=8):
  `FAIL!: 'growth < kFailingPrintGrowthLimit' returned FALSE.
  (32 failing prints grew the heap by 530960 bytes (limit 131072);
  each message owns a 8192-character buffer that must not outlive the raise)`.
  That is ~16.6 KiB per run: one UTF-16 buffer of the 8192-character first argument (plus
  the tab reallocation) never released.

### The round-1 send-back (file-length ratchet), reproduced

- `bash tests/file-length-gate.sh --check` on the round-1 tree
  (`logs/gate-0-file-length-before.log`): `681  src/core/ScriptEngine.cpp`,
  `REGRESSION: src/core/ScriptEngine.cpp grew 662 -> 681 lines`,
  `FAIL: file-length ratchet regressed (check mode: baseline not written)`, **EXIT=1**.
  The gate counts CODE lines (blank and comment-only lines do not count; TOLERANCE=0,
  `tests/file-length-gate.sh:6-21`), and `tests/file-length-baseline.tsv` pins
  `src/core/ScriptEngine.cpp` at 662.
- The same gate with the round-2 split restored (`logs/gate-2-file-length-green.log`):
  `646  src/core/ScriptEngine.cpp`, no regression line, **EXIT=0**. The baseline file is
  untouched (`git status` lists only the three product files, the test, the registration
  line and this report) - the ratchet was not re-anchored.

## Cause-level fix (round 2 shape)

- `src/core/ScriptEngine.cpp:264-285` - `print` is now a thin binding: it opens a scope
  for the `QString message`, calls `ScriptConsole::appendPrintArguments`, logs on success,
  lets the scope end, and only then `return lua_error(L)`. Nothing with a destructor is
  alive when the longjmp leaves.
- `src/core/ScriptConsole.cpp:122-127` - `tostringArgument`, the protected call's body:
  `luaL_tolstring(L, 1, nullptr); return 1;`, trivially destructible locals only.
- `src/core/ScriptConsole.cpp:130-158` - `appendPrintArguments`: the old loop moved
  verbatim in what it computes (same early `break` at the cap, same tab separator, same
  `qMin(length, room)` truncation), but `:139-144` converts each argument with
  `lua_pcall(L, 1, 1, 0)` on a copy of it and returns the failed status with the error
  object on top of the stack. The `QString` is the caller's, so the return destroys
  nothing that matters and strands nothing.
- `include/ScriptConsole.h:31` forward-declares `struct lua_State;` (the pattern
  `include/ScriptImport.h:30` already uses) and `:98` declares the function, so the
  header stays Lua-include-free for its other includers (`src/core/main.cpp`).

Behaviour outside the leak is unchanged: the same error object reaches the script with the
same status and text, `print` still logs nothing on the failing path, the 1 MiB cap and
its truncation are untouched, and `ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit`
(cluster new-p16-210's truncation regression) still passes. No control command, no undo
step, no code on the audio thread (`ScriptEngine::audioThreadTick` untouched).

## Regression test

`tests/src/core/ScriptStabilisationTest.cpp:480` `aFailingTostringStrandsNoPrintBuffer`
(unchanged from round 1; the product code was re-shaped, not the test), with helpers at
`:140-217` (`heapInUseBytes`, `failingTostringPrintScript`, `heapGrowthAcrossFailingPrints`).

- (a) the raise still fails the run with the metamethod's own error, and no half-built
  line is logged;
- (b) a well-behaved `__tostring` still prints (`takeLogMessages() == {"well-behaved-tostring"}`);
- (c) 32 failing prints, each assembling an 8192-character first argument, must not grow
  the process's in-use heap by more than 128 KiB.

The counter is glibc `mallinfo2` (`uordblks + hblkhd`), behind
`LMMS_TEST_HAVE_MALLOC_COUNTER` (`__GLIBC__` >= 2.33). On a platform whose allocator
exposes no such counter, half (c) is compiled out and (a)/(b) still run - stated here
rather than skipped silently. No sleeps, no timing, no extra threads: a fixed run count,
two heap readings, and a warm-up pair.

## Test matrix

| Case | How it is covered | Result |
|---|---|---|
| Normal path: `print` of a value with a working `__tostring` | test (b): `takeLogMessages() == {"well-behaved-tostring"}` | PASS (`test-7-green.log`) |
| Failure path: `__tostring` raises | test (a): `ScriptError`, error contains `tostring-failed`, no half line logged | FAIL without the fix (`test-5-red.log`, EXIT=8), PASS with it (`test-7-green.log`, EXIT=0) |
| Exhaustion path: message above the 1 MiB capture cap | `ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit` | PASS (`test-8-family.log`) |
| Leak itself | test (c): 32 failing prints, heap growth < 128 KiB | 530,960 B without the fix, 9,808 B with it (`test-3-margin.log`) |
| Reconfiguration / engine still usable | `init()` resets the engine between slots; `luaErrorIsSurvivedAndTheEngineStaysUsable` in the same file drives runs after failures | PASS (`test-7-green.log`) |
| Audio-thread constraints | `print` is a Lua binding on `ScriptEngine`'s worker thread; no audio-thread file touched | code read; nothing added on the audio thread |
| Supported platforms | no Qt-6-only API added; `lua_pcall`/`lua_error` are Lua C API; the heap counter is glibc-only and guarded; the header only forward-declares `lua_State` | built here (Qt 6, gcc/glibc) |
| File-length ratchet (round-1 send-back) | `bash tests/file-length-gate.sh --check` | 681/EXIT=1 before the split, 646/EXIT=0 after (`gate-0-file-length-before.log`, `gate-2-file-length-green.log`) |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-291.r2/logs`. Every EXIT value
below is the code the command wrote into its own log (or into `step-*.log` from the
variable captured on the line after the command).

| Step | Command | Exit |
|---|---|---:|
| Ratchet, round-1 tree | `bash tests/file-length-gate.sh --check > logs/gate-0-file-length-before.log 2>&1; echo EXIT=$? >> logs/gate-0-file-length-before.log` | 1 - `REGRESSION: grew 662 -> 681` |
| Build (split) | `cmake --build build --target zene ScriptStabilisationTest ScriptEngineTest -j4 > logs/build-1.log 2>&1` | 0 |
| Tests (split) | from `build/tests`: `ctest -R '^(ScriptStabilisationTest\|ScriptEngineTest)$' --output-on-failure > logs/test-1-green.log 2>&1` | 8 - stabilisation passes, `ScriptEngineTest` fails on the pre-existing plugin (`testInstrumentParameterReadWrite`, "tripleoscillator ... Plugin not found") |
| Family build | `cmake --build build --target ScriptImportTest ScriptBindingsTest ScriptMemoryBudgetTest ScriptCommandBridgeTest -j4 > logs/build-6-family.log 2>&1` | 0 |
| Family | from `build/tests`: `ctest -R '^(ScriptStabilisationTest\|ScriptEngineTest\|ScriptMemoryBudgetTest\|ScriptImportTest\|ScriptBindingsTest\|ScriptCommandBridgeTest\|LuaApiSurface)$' --output-on-failure > logs/test-8-family.log 2>&1` | 8 - 5/7 pass; the two failures are the pre-existing `ScriptEngineTest` plugin one and `ScriptMemoryBudgetTest` (below) |
| Ratchet, split tree | `bash tests/file-length-gate.sh --check > logs/gate-2-file-length-green.log 2>&1` | 0 - `646  src/core/ScriptEngine.cpp` |

### Step 4b - the test catches the bug (`logs/step-4b-full.log`)

Round 1's fix is already committed, so reverting only the working-tree diff lands on
*already-fixed* code; the first attempt (`logs/step-4b.log`) shows exactly that
(`TEST_RED_EXIT=0`) and is recorded as the invalid run it was. The proof below reverts the
whole product change against the branch base `34b5e30a24`, which is the state the finding
describes:

| Step | Command | Exit |
|---|---|---:|
| Write the product patch | `git diff 34b5e30a24 -- src/core/ScriptEngine.cpp include/ScriptConsole.h src/core/ScriptConsole.cpp > logs/fix-full.patch` | 0 |
| Reverse it | `git apply -R logs/fix-full.patch` | 0 |
| Rebuild | `cmake --build build --target zene ScriptStabilisationTest -j4 > logs/build-4-red.log 2>&1` | 0 |
| RED | from `build/tests`: `ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-5-red.log 2>&1` | **8** - `FAIL!: ... grew the heap by 530960 bytes (limit 131072)` |
| Family RED baseline | from `build/tests`: `ctest -R '^ScriptEngineTest$' --output-on-failure > logs/test-6-family-red.log 2>&1` | 8 - the same `testInstrumentParameterReadWrite` failure as with the fix |
| Restore | `git apply logs/fix-full.patch` | 0 |
| Rebuild | `cmake --build build --target zene ScriptStabilisationTest -j4 > logs/build-5-green.log 2>&1` | 0 |
| GREEN | from `build/tests`: `ctest -R '^ScriptStabilisationTest$' --output-on-failure > logs/test-7-green.log 2>&1` | **0** - 1/1 |

`ScriptMemoryBudgetTest` was checked the same way in this session
(`logs/step-membudget.log`): reverted `TEST_RED_EXIT=8`, restored `TEST_GREEN_EXIT=8`, the
same assertion both times
(`aSystemAllocationFailureIsNotReportedAsBudgetExhaustion`, `ScriptMemoryState::allocate`
of an impossible size returned non-null) - pre-existing, not caused by this change.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Both directions ran in this session: full revert of the product patch
  (`git apply -R`, exit 0), rebuild (exit 0), `ctest -R '^ScriptStabilisationTest$'` ->
  **exit 8**, `FAIL!: ... grew the heap by 530960 bytes (limit 131072)`
  (`logs/test-5-red.log`); restore (`git apply`, exit 0), rebuild (exit 0), same ctest ->
  **exit 0**, 1/1 (`logs/test-7-green.log`). Codes in `logs/step-4b-full.log`
  (`TEST_RED_EXIT=8`, `TEST_GREEN_EXIT=0`). The invalid round-1-style reversal is also in
  the logs (`logs/step-4b.log`, `TEST_RED_EXIT=0`) with the reason it is invalid.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Fixed run count
  (32) of one fixed script; two readings of glibc's in-use heap
  (`mallinfo2().uordblks + hblkhd`) taken on the test thread; a two-run warm-up so the
  worker thread's arena and the engine's retained strings sit behind the baseline. No
  clock, no sleep, no extra thread, no polling. Margin: 9,808 bytes against a 131,072-byte
  limit on the passing side (`logs/test-3-margin.log`, round 1 - same test, same
  threshold) and 530,960 bytes on the failing side; the value is printed by the test
  (`qInfo`) on verbose runs, so drift is visible.
- **The fix is at the cause and complete: every caller and sibling checked.** `print` is
  the only caller of `appendPrintArguments`; the assembly it inherited from `print` is
  byte-for-byte the same computation (cap, tab, `qMin(length, room)` truncation), so the
  other user of that cap path - `ScriptEngineTest::printDoesNotAssemblePastTheCaptureLimit`
  - still passes (`logs/test-8-family.log`). Siblings read and confirmed consistent:
  `instructionHook`, `restrictedSetHook`, `traceback` in `src/core/ScriptEngine.cpp` hold
  no C++ object with a destructor across a Lua call; the pcall'd helpers in
  `src/core/ScriptImport.cpp:236-278` are documented POD-only; `src/core/ScriptCommandBridge.cpp:59`
  uses `lua_tolstring`, which runs no metamethod and cannot raise. The header's new
  `struct lua_State;` forward declaration follows `include/ScriptImport.h:30`, so no
  includer gained a Lua dependency (`src/core/main.cpp` still builds).
- **No collateral damage.** Old projects and saved data are not involved: `print` reads no
  project state and the change adds none, so loading and rendering are untouched. No limit
  or check was added - the 1 MiB cap is the pre-existing one, moved, not tightened - so no
  caller can be newly rejected. The success path is asserted unchanged (test (b)), the
  failure path keeps the same error object, status and text (test (a)), and the file-length
  ratchet now *shrinks* (646 vs the 662 baseline) instead of regressing, without
  re-anchoring `tests/file-length-baseline.tsv`.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.** Not
  applicable - the verdict is FIXED. The defect was present in the base tree and measured
  this session in the fully reverted state (`logs/test-5-red.log`, 530,960 bytes).

## Files changed

- `src/core/ScriptEngine.cpp` - `print` keeps the buffer scoped and re-raises after it
- `src/core/ScriptConsole.cpp`, `include/ScriptConsole.h` - `appendPrintArguments` and its
  protected conversion body (fork-new files, already in `tests/fork-sources.txt`)
- `tests/upstream-modifications.txt` - the inherited-file registration line, rewritten for
  this shape
- `tests/src/core/ScriptStabilisationTest.cpp` - the regression (round 1, unchanged)
- `docs/qwen-fixes-2026-10/cluster-new-p14-291.md` - this report

## Other findings

- `ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails
  with and without this change (`logs/test-9-membudget-red.log`, `logs/test-10-membudget-green.log`,
  same assertion, EXIT=8 both). Already recorded by cluster new-p12-243
  (`docs/qwen-fixes-2026-10/cluster-new-p12-243.md:55`).
- `ScriptEngineTest::testInstrumentParameterReadWrite` fails with
  `"The plugin \"tripleoscillator\" wasn't found or could not be loaded! Reason:
  \"Plugin not found.\""` (`Actual "dummy" vs Expected "TripleOscillator"`), also with and
  without this change (`logs/test-6-family-red.log`, `logs/test-8-family.log`); recorded in
  `docs/qwen-fixes-2026-10/cluster-1659.md:65`.
- Pre-existing, untouched: an argument is truncated with `qMin(length, room)` where
  `length` is a UTF-8 **byte** count (`lua_tolstring`) and `room` is a **QChar** count
  (`message.size()`), so a multi-byte argument can be cut short of the cap.
- `src/core/ScriptConsole.cpp` defines `ScriptEngine::logMessage`; the print assembly now
  sits beside it, so the console file owns "turning arguments into a line" and the engine
  file owns the Lua binding. No other caller changed.
- The whole-tree ratchet (`bash tests/file-length-gate.sh --check --scope all`,
  `logs/gate-5-file-length-all-scope.log`, EXIT=1) is red on the train for files this
  change does not touch: `include/AudioEngine.h`, `include/BasicFilters.h`,
  `include/RemotePluginBase.h`, `include/Song.h`, `plugins/Compressor/CompressorControlDialog.cpp`,
  `tests/src/core/ScriptBindingsTest.cpp`, `tests/src/core/ScriptEngineTest.cpp`. None of
  the files in this cluster's diff appears in that list; the fork-scope gate this job is
  held to passes (646 / EXIT=0).
