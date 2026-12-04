FIXED

# cluster new-p15-183 - Large integer replies lose precision in Lua

Finding: `src/core/ScriptCommandBridge.cpp:205` (historical), "Integer-valued QJsonValues are
converted through `double` before `pushNumber`. Values above 2^53 can be rounded, and the later
integer check cannot recover the lost bits."

## Verdict: REAL

Before the fix, the reply conversion was `src/core/ScriptCommandBridge.cpp:207`
(`pushJson()`, current numbering):

```
case QJsonValue::Double: pushNumber(L, value.toDouble()); return;
```

`QJsonValue::toDouble()` is where the bits go. Qt 6 stores an integer `QJsonValue` exactly and
says so itself (`qjsonvalue.html`, `QJsonValue(qint64)`: "This is stored internally as a 64-bit
integer, so retains its full precision, as long as it is retrieved with `toInteger()`. However,
retrieving its value with `toDouble()` will lose precision unless the value lies between ±2^53.").
The `pushNumber()` whole-number test runs on the already-rounded double, so it cannot recover them.

The intended contract is visible in the same file, inbound: `luaToJson()` keeps a Lua integer's
exact bits with `QJsonValue(static_cast<qint64>(...))` (`src/core/ScriptCommandBridge.cpp:164`).
The bridge therefore already promises exact integers on the way in; the reply path broke that
promise on the way out. Both reply paths go through `pushJson()`: `luaCommand()` ->
`pushObject()` (`src/core/ScriptCommandBridge.cpp:325`) and `ControllerScript.cpp:459` ->
`pushJsonObject()` (`src/core/ScriptCommandBridge.cpp:350`).

Reproduced before the fix (log `red-test-1.log`), through the same `pushJsonObject()` the product
uses:

```
FAIL!  : ScriptCommandBridgeTest::largeIntegerRepliesKeepTheirExactValue() Compared values are not the same
   Actual   (above.first) : 9007199254740992
   Expected (AboveTwoTo53): 9007199254740993
```

## Fix

`src/core/ScriptCommandBridge.cpp:204-213`, new `pushJsonNumber()`: read the integer form first
through the tree's portable `jsonInteger()` (`include/DeprecationHelper.h:106`, which is
`QJsonValue::toInteger()` on Qt 6 and the same whole-and-in-range contract on Qt 5), push it with
`lua_pushinteger()`, and fall back to `pushNumber(value.toDouble())` only when the value is not a
whole number in `qint64` range. `pushJson()`'s `Double` case (`:220`) now calls it.

- The sentinel is `std::numeric_limits<qint64>::min()`: `-2^63` itself falls through to
  `pushNumber(-9223372036854775808.0)`, which already pushes it as an exact `lua_Integer`, so that
  value is unchanged.
- Fractional values (`0.5`), out-of-range doubles (`1e300`), NaN and infinities are not whole
  in-range integers, so they take the old `pushNumber()` path unchanged.
- No header declaration changed; `pushJsonNumber()` is file-local in the anonymous namespace.
- No Qt-6-only API is used directly: `jsonInteger()` is the guarded spelling the
  `Qt5QJsonToIntegerCheck` gate requires.

## Test matrix (step 3)

| Case | Where covered | Result |
| --- | --- | --- |
| Normal path: whole numbers <= 2^53 | `largeIntegerRepliesKeepTheirExactValue`, field `whole` = 42 | integer, value 42 |
| Regression: exact integer > 2^53, both signs | same test, `above`/`below` = ±(2^53+1) | exact (Qt 6) |
| Fractional value stays a float | same test, `fraction` = 0.5 | Lua float |
| Out-of-range double, no UB | same test, `huge` = 1e300 | Lua float |
| Failure path | none: the conversion has no failure mode; `null`/`undefined` still push `nil` (default case, untouched) | n/a |
| Exhaustion | none: no queue, no allocation added; the function only pushes a Lua value | n/a |
| Reconfiguration | none: no state, no setting | n/a |
| Audio thread | not on it: `pushJson()` runs on the script worker/apply side, never in process/render code | unchanged |
| Supported platforms | Qt 6 exactness asserted; the Qt 5.15 branch compiles through `jsonInteger()` (Qt 5's `QJsonValue(qint64)` documents the loss at construction time, before the bridge sees the value), so the exactness assertions are compiled for Qt 6 only and the whole-number/fraction assertions run on both | `ctest -R Qt5`: 17/17 pass |

Other tests in the area: `ScriptCommandBridgeTest` (whole file), plus `ScriptDawBindingTest`,
`ControllerScriptTest`, `ScriptBindingsTest`, `ScriptEngineTest`, `ScriptDawQueueFullTest`,
`ScriptDawModelUndoStepTest`, `ScriptDawRemovalUndoTest` - 8/8 pass. The 17 `Qt5*` portability
gates pass, including the `toInteger` scan.

Note: `ScriptEngineTest::testInstrumentParameterReadWrite()` failed on its first run because
`tripleoscillator` was not built in this build tree (`build/plugins/tripleoscillator` empty, the
test got `dummy` instead of `TripleOscillator`). Building the plugin target made it pass
(`plugin-build-1.log` EXIT=0, `family-test-3.log` EXIT=0); it is unrelated to this change.

## Commands and exit codes (all run in this worktree this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-183.r1/logs`.

RED:
- `cmake --build build --target ScriptCommandBridgeTest -j4` -> EXIT=0 (`red-build-1.log`)
- `cd build/tests && ./ScriptCommandBridgeTest largeIntegerRepliesKeepTheirExactValue` -> EXIT=1,
  `red-test-1.log`: Actual 9007199254740992, Expected 9007199254740993

GREEN:
- `cmake --build build --target ScriptCommandBridgeTest zene -j4` -> EXIT=0 (`green-build-1.log`)
- `cd build/tests && ctest -R ScriptCommandBridgeTest --output-on-failure` -> EXIT=0, 1/1 passed
  (`green-test-1.log`)

Step 4b (reverse the product change, rebuild, run; restore, rebuild, run):
- `git diff -- src/core/ScriptCommandBridge.cpp > .../logs/fix.patch` -> EXIT=0 (45 lines)
- `git apply -R .../logs/fix.patch` -> EXIT=0
- `cmake --build build --target ScriptCommandBridgeTest -j4` -> EXIT=0 (`reverted-build-1.log`)
- `cd build/tests && ctest -R ScriptCommandBridgeTest --output-on-failure` -> EXIT=8, 0/1 passed,
  `reverted-test-1.log`: `Actual (above.first): 9007199254740992`, `Expected (AboveTwoTo53):
  9007199254740993`
- `git apply .../logs/fix.patch` -> EXIT=0
- `cmake --build build --target ScriptCommandBridgeTest zene -j4` -> EXIT=0 (`restored-build-1.log`)
- `cd build/tests && ctest -R ScriptCommandBridgeTest --output-on-failure` -> EXIT=0, 1/1 passed
  (`restored-test-1.log`)

Family and portability:
- `cmake --build build --target ScriptDawBindingTest ControllerScriptTest ScriptBindingsTest ScriptEngineTest ScriptDawQueueFullTest ScriptDawModelUndoStepTest ScriptDawRemovalUndoTest -j4`
  -> EXIT=0 (`family-build-1.log`)
- `cd build/tests && ctest -R "ScriptCommandBridgeTest|ScriptDawBindingTest|ControllerScriptTest|ScriptBindingsTest|ScriptEngineTest|ScriptDawQueueFullTest|ScriptDawModelUndoStepTest|ScriptDawRemovalUndoTest" --output-on-failure`
  -> EXIT=0, 8/8 passed (`family-test-3.log`)
- `cd build/tests && ctest -R Qt5 --output-on-failure` -> EXIT=0, 17/17 passed (`qt5-gates-1.log`)

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0
  (`gates-1.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
  check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in these
  files), file-length PASS (no new item).

## Registration

`src/core/ScriptCommandBridge.cpp`, `include/ScriptCommandBridge.h` and
`tests/src/core/ScriptCommandBridgeTest.cpp` are already listed in `tests/fork-sources.txt`
(lines 2285, 1431, 3089), so no registration entry changed and no upstream file was modified.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
   `ctest -R ScriptCommandBridgeTest` EXIT=8, assertion `Actual (above.first): 9007199254740992`,
   `Expected (AboveTwoTo53): 9007199254740993` (`reverted-test-1.log`). Restored: EXIT=0, 1/1
   passed (`restored-test-1.log`). The patch reversed for that run is
   `logs/fix.patch` = `git diff -- src/core/ScriptCommandBridge.cpp`.
2. **The test is deterministic.** No sleeps, timers or threads: it creates the Lua state with
   `luaL_newstate()`, pushes one `QJsonObject` through `pushJsonObject()` (the same conversion
   `zene.command()` uses), and reads the fields back. The values are injected constants
   (`9007199254740993`, `-9007199254740993`, `42`, `0.5`, `1e300`); no wall clock, no registry
   reply, no ordering.
3. **The fix is at the cause and complete.** The loss happened in `pushJson()`'s
   `value.toDouble()` (`src/core/ScriptCommandBridge.cpp:207` before the change); the fix reads
   the integer form there. Every caller was checked: `luaCommand()` -> `pushObject()`
   (`:325`) and `ControllerScript.cpp:459` -> `pushJsonObject()` (`:350`) both funnel through
   `pushJson()`; `pushArray()`/`pushObject()` only recurse into it. The sibling conversion,
   `luaToJson()` (`:164`), already preserved integers, and now the reply direction matches it.
   `lua_Integer` is Lua 5.4's `long long` (`src/3rdparty/lua/luaconf.h:118`,
   `LUA_INT_LONGLONG`), so the `qint64` -> `lua_Integer` cast is exact; the only Qt-6-only API
   (`toInteger`) is reached through `jsonInteger()`.
4. **No collateral damage.** Values that are not whole in-range integers keep the previous
   `pushNumber()` behaviour (fractional, `1e300`, NaN/infinity) and `-2^63`, which is the sentinel,
   is pushed as the same exact `lua_Integer` as before. No serialization, project file, undo or
   transport code is touched, so saved data loads exactly as before. No new limit or check rejects
   another caller: `jsonInteger()` returns the argument's exact integer on Qt 6 and the same
   whole-number test on Qt 5.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence** - not applicable; the verdict is FIXED and the
   failing run above reproduces the finding's own example.

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite()` depends on the `tripleoscillator`
  plugin module being built; on a tree where only `zene` was built it fails with "dummy" vs
  "TripleOscillator". Not caused by this change and not fixed here.
