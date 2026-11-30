FIXED

# Cluster 5343 — Excessively deep Lua arguments are silently converted to null

## Verdict: REAL, fixed at the cause

The finding is right. A Lua table nested past `MaxDepth` came back from the conversion as a
default-constructed `QJsonValue`, which is JSON **null** in Qt 6 — indistinguishable from a null the
script sent — and neither caller had a way to learn that anything had been cut off.

### Evidence at the base commit (`34b5e30a2`)

| location | code at the base | why it is the defect |
|---|---|---|
| `src/core/ScriptCommandBridge.cpp:133` | `if (depth > MaxDepth) { return QJsonValue(); }` | the cut-off subtree becomes JSON null, not an error |
| `src/core/ScriptCommandBridge.cpp:53` | `//! Nesting beyond this is refused rather than recursed into` | the promised refusal does not exist |
| `src/core/ScriptCommandBridge.cpp:285` | `QJsonObject args = lua_istable(L, 2) ? luaToJson(L, 2, 0).toObject() : QJsonObject();` | the result is used unconditionally; there is no error path |
| `include/ScriptCommandBridge.h:92` | `LMMS_EXPORT QJsonObject tableToObject(lua_State* L, int index);` | the exported conversion cannot report a failure either |
| `src/core/ControllerScript.cpp:442` | `const QJsonObject args = ScriptCommandBridge::tableToObject(L, 2);` | the second entry point (Q050-081 controller scripts) has the same hole |

Reproduced through `zene.command` before any product change (`test-1.log`): a 40-deep table and a
self-referencing table both reached the registry, and the command **ran**:

```
QINFO  : ...::anOverDeepArgumentIsRefusedNotConvertedToNull() lua: table nil false
FAIL!  : ...::anOverDeepArgumentIsRefusedNotConvertedToNull() Compared lists differ at index 0.
QINFO  : ...::aSelfReferencingArgumentIsRefusedNotConvertedToNull() lua: table nil false
FAIL!  : ...::aSelfReferencingArgumentIsRefusedNotConvertedToNull() Compared lists differ at index 0.
```

`type(reply) == 'table'` means the call succeeded. The command used is `events.get_state`
(`src/core/ControlCommandsEvents.cpp:130-147`): it declares **no** args schema, so
`ControlRegistry::validateArgs` returns OK for any object (`src/core/ControlSchema.cpp:178-186`) and
the handler ran with the null-substituted argument. Any command with a permissive or nullable field
is exposed the same way; the limit is in the Lua conversion, so all of them share the hole.

## The fix

- `src/core/ScriptCommandBridge.cpp:56-69` — a `Conversion` result travels out of the recursion.
- `src/core/ScriptCommandBridge.cpp:145-153` — at the limit the conversion records
  `arguments nest deeper than 16 levels (or a table refers to itself)` instead of returning a silent null.
- `src/core/ScriptCommandBridge.cpp:305-311` — `zene.command` refuses with
  `nil, "'<id>': arguments nest deeper than 16 levels (or a table refers to itself)", "invalid_args"`
  before the refusal/sandbox checks and before anything is enqueued.
- `include/ScriptCommandBridge.h:91-94` + `src/core/ScriptCommandBridge.cpp:358-366` — the exported
  `tableToObject` returns `bool` and reports the reason through `QString* error` (it clears the
  partial object). The signature change makes ignoring the failure a compile error.
- `src/core/ControllerScript.cpp:442-453` — the controller-script entry point refuses the same way
  (`nil`, message, `invalid_args`) and counts the command as it counts its other refusals.

Why this is complete, not a local patch:

- Both paths into the same conversion are fixed; there is no third caller (`tableToObject` was only
  called from `ControllerScript::luaCommand`).
- The limit itself did not move: a table nested exactly 16 levels still converts and the command still
  runs (`anArgumentAtTheNestingLimitStillRuns`), so data that is legitimate under the existing limit is
  not rejected. The refusal fires only for the input the base already corrupted.
- No schema, serialization, undo or command-table change: nothing saved or loaded changes, no control
  command is added (the `ControlCommandsSnapshot` canary is untouched), and undo stays one step
  because a refused call never enqueues a request.
- Realtime: the conversion runs on the script worker thread / the controller-script thread as before;
  no process or render code was touched, and nothing new allocates, locks, waits or logs on the audio
  thread.
- Supported platforms: only `QString`, `QJsonValue` and the existing Lua calls are used — the same API
  the file already used (Qt 5 and Qt 6 both have them). The only build requirement is the header
  change, so every target that includes it was rebuilt (`zene`, `ScriptCommandBridgeTest`,
  `ScriptBindingsTest`, `ControllerScriptTest`).

### Test matrix (procedure step 3)

| path | case | covered by |
|---|---|---|
| normal | a command runs and answers a table, as before | `aCommandRunsThroughTheRegistryAndAnswersATable` (existing) |
| normal at the limit | a table nested exactly 16 levels still converts and the command runs | `anArgumentAtTheNestingLimitStillRuns` (new) |
| failure | a table nested 40 levels: `nil`, `invalid_args`, message names the limit, command does not run | `anOverDeepArgumentIsRefusedNotConvertedToNull` (new) |
| exhaustion / cycle | a table referring to itself: refused, recursion stops at the limit | `aSelfReferencingArgumentIsRefusedNotConvertedToNull` (new) |
| reconfiguration | none: `MaxDepth` is a compile-time constant and no limit is runtime-configurable | — |
| audio thread | not reachable from this path; only script-thread conversion changed | — |
| build | header signature changed; all includers rebuilt (see the build rows below) | `build-2.log`, `build-9.log` |

Regression test file: `tests/src/core/ScriptCommandBridgeTest.cpp:160-205` (three slots in the
existing file for the area). It uses only the Lua surface, so it compiles and runs against both the
fixed and the unfixed product code — the steps below show it failing without the fix and passing
with it.

## Commands and results

Every command was run in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5343` (builds) or
`.../build/tests` (ctest); logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5343.r1/logs/`.

| # | command | EXIT | log / result |
|---|---|---|---|
| 1 | `cmake --build build --target ScriptCommandBridgeTest -j4` (new tests, product unchanged) | 0 | `build-1.log` |
| 2 | `ctest -R '^ScriptCommandBridgeTest$' --output-on-failure` | 8 | `test-1.log`: `11 passed, 2 failed`; both new deep cases `lua: table nil false` (RED) |
| 3 | `cmake --build build --target zene ScriptCommandBridgeTest ScriptBindingsTest ControllerScriptTest -j4` (with the fix) | 0 | `build-2.log` |
| 4 | `ctest -R '^(ScriptCommandBridgeTest\|ScriptBindingsTest\|ControllerScriptTest)$' --output-on-failure` | 0 | `test-2.log`: `100% tests passed out of 3` |
| 5 | `./ScriptCommandBridgeTest anOverDeepArgumentIsRefusedNotConvertedToNull aSelfReferencingArgumentIsRefusedNotConvertedToNull anArgumentAtTheNestingLimitStillRuns` | 0 | `test-3.log`: `nil invalid_args true` twice, `table true`, `5 passed` |
| 6 | `git diff -- src/core/ScriptCommandBridge.cpp include/ScriptCommandBridge.h src/core/ControllerScript.cpp > logs/fix.patch` | 0 | `fix.patch` (160 lines) |
| 7 | `git apply -R .../fix.patch` | 0 | product code back to the base, tests kept |
| 8 | `cmake --build build --target zene ScriptCommandBridgeTest -j4` (without the fix) | 0 | `build-3.log`, `BUILD_EXIT=0` |
| 9 | `./ScriptCommandBridgeTest <three new tests>` (without the fix) | **2** | `build-3.log`: `TEST_EXIT=2`, `3 passed, 2 failed`, both `lua: table nil false` — **the test catches the bug** |
| 10 | `git apply .../fix.patch` | 0 | the fix is back |
| 11 | `cmake --build build --target zene ScriptCommandBridgeTest -j4` | 0 | `build-4.log`, `BUILD_EXIT=0` |
| 12 | `./ScriptCommandBridgeTest <three new tests>` | **0** | `build-4.log`: `TEST_EXIT=0`, `5 passed, 0 failed` |
| 13 | `cmake --build build --target zene ScriptCommandBridgeTest ScriptBindingsTest ControllerScriptTest -j4` | 0 | `build-5.log` |
| 14 | `ctest -R '^(Script\|ControllerScript\|ControlRegistry)' --output-on-failure` | 8 | `test-4.log`: `16 tests failed` — all `(Not Run)`: their binaries were not built in this tree |
| 15 | `cmake --build build --target ScriptDawEffectsTest ControlRegistryTest ControlRegistryDisplayTest ControlRegistryNestingTest ControlRegistryObserverTest ScriptDawBindingTest ScriptDawRemovalUndoTest ScriptDawModelRegistrationTest ScriptDawQueueFullTest ScriptDawPairReservationTest ScriptEngineTest ScriptImportTest ScriptClockTest ScriptMemoryBudgetTest ScriptStabilisationTest ScriptBudgetActionTest -j4` | 0 | `build-6.log` |
| 16 | same `ctest -R` as 14 | 8 | `test-5.log`: `18/20 passed`; `ScriptEngineTest` (`dummy` vs `TripleOscillator`) and `ScriptMemoryBudgetTest` failed |
| 17 | `cmake --build build --target tripleoscillator -j4` (the missing build-tree plugin) | 0 | `build-7.log` |
| 18 | `ctest -R '^(ScriptEngineTest\|ScriptMemoryBudgetTest)$' --output-on-failure` | 8 | `test-6.log`: `ScriptEngineTest` now **Passed**; only `aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` fails |
| 19 | `git apply -R .../fix.patch` then `cmake --build build --target zene ScriptMemoryBudgetTest -j4` then `./ScriptMemoryBudgetTest aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` | 0 / 0 / **1** | `build-8.log`: `TEST_EXIT=1`, same assertion — the failure is on the base code, not introduced here |
| 20 | `git apply .../fix.patch` | 0 | fix restored |
| 21 | `cmake --build build --target zene ScriptCommandBridgeTest ScriptBindingsTest ControllerScriptTest -j4` | 0 | `build-9.log` |
| 22 | same `ctest -R` as 14 | 8 | `test-7.log`: `19/20 passed`, only the pre-existing overcommit test |
| 23 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: `RESULT: PASS` (all eight gates) |

The one remaining family failure is pre-existing and environmental. It is the same on the unfixed
code here: step 19 ran it with the product patch reverted and it failed identically
(`build-8.log`: `allocate(...) == nullptr returned FALSE`, `TEST_EXIT=1`). The repository records the
same failure in this environment (`docs/qwen-fixes-2026-10/cluster-new-p16-209.md:76`:
"`ScriptMemoryBudgetTest::aSystemAllocationFailureIsNotReportedAsBudgetExhaustion` (a system
allocation of an impossible size returned non-null in this environment) ... They are pre-existing in
this environment"). This change touches neither `ScriptMemoryState` nor the allocator.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R .../fix.patch` EXIT=0, `cmake --build ...` EXIT=0, then
  `./ScriptCommandBridgeTest anOverDeepArgumentIsRefusedNotConvertedToNull
  aSelfReferencingArgumentIsRefusedNotConvertedToNull anArgumentAtTheNestingLimitStillRuns` →
  **TEST_EXIT=2**, `3 passed, 2 failed`, both over-deep cases `lua: table nil false` (`build-3.log`).
  Reapplied: `git apply .../fix.patch` EXIT=0, rebuild EXIT=0, same three tests → **TEST_EXIT=0**,
  `5 passed, 0 failed` (`build-4.log`). The plain ctest run tells the same story: `test-1.log`
  EXIT=8 (`11 passed, 2 failed`) before the fix, `test-2.log` EXIT=0 after it.
- **The test is deterministic (no wall-clock timing, sleeps or races).** It drives the engine
  synchronously through `ScriptEngine::runString` and the existing `flushCommandsForRead` seam the
  file already uses; the arguments are built inside the Lua script itself, the depth limit is the
  compile-time `MaxDepth = 16`, and every expectation is an exact string (`nil invalid_args true`,
  `table true`) rather than a timing or ordering observation. `events.get_state` reads process state
  only (`ControlCommandsEvents.cpp:130-147`) and runs on the test's one thread; there is no seam to
  inject because nothing time- or thread-dependent is involved.
- **The fix is at the cause and complete.** The cause was inside the conversion, so the conversion
  is what reports it (`ScriptCommandBridge.cpp:145-153`); both callers of it were changed:
  `luaCommand` (`:305-311`) and the exported `tableToObject` (`:358-366`) used by
  `ControllerScript::luaCommand` (`ControllerScript.cpp:442-453`). `tableToObject` had exactly one
  caller (`src/core/ControllerScript.cpp:442`; grep of the tree). The `bool` signature makes a
  caller that ignores the failure fail to compile, and the controller-script path refuses with the
  same `invalid_args` kind and message shape. The other branch of `luaToJson` (unsupported value
  types) is a different substitution and is listed under Other findings rather than folded into this
  fix. Stack discipline, the sequence/object split and the 16-level limit are unchanged.
- **No collateral damage.** No schema, result or serialization change, so saved projects and old
  scripts load exactly as before; a refused call never enqueues, so it takes no undo step, and no
  control command was added (the `ControlCommandsSnapshot` canary is untouched). The limit does not
  hit callers that legitimately exceed it: a table nested exactly 16 levels still converts and the
  command still runs (`anArgumentAtTheNestingLimitStillRuns`, `table true` in `test-3.log` and
  `test-1.log`). No process/render code was touched, so nothing new runs on the audio thread. The
  family run is 19/20 (`test-7.log`); the one failure is the pre-existing overcommit test, proven to
  fail identically on the reverted code (`build-8.log`, TEST_EXIT=1).
- **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** The verdict is FIXED. The defect is
  quoted at the base commit (`src/core/ScriptCommandBridge.cpp:133`, `:285`,
  `include/ScriptCommandBridge.h:92`, `src/core/ControllerScript.cpp:442`) and reproduced before any
  product change in `test-1.log` (`lua: table nil false` — the command ran).
- **No skip was added.** The three new slots contain only `QCOMPARE`/`QVERIFY`-style assertions; no
  `QSKIP`, `QEXPECT_FAIL` or disabled case, in the new tests or anywhere in the file.

## Other findings

- `ScriptEngineTest::testInstrumentParameterReadWrite` needed `build/libtripleoscillator.so`; it was
  not built in this tree, so the test reported the "dummy" instrument. Building the target fixed it
  (`build-7.log`, `test-6.log`). No product change was involved.
- Sixteen `Script*`/`ControlRegistry*` test binaries were not built in this tree (`Not Run` in
  `test-4.log`); building them was enough, no source problem.
- Sibling of the same silent-substitution family, not changed here: `luaToJson`'s `default:` case
  (`src/core/ScriptCommandBridge.cpp:185`) still turns an unsupported Lua value (a function, thread or
  userdata) into JSON null. It is outside this finding (it is a type substitution, not the depth
  limit), and schema validation refuses it for every typed field, but it deserves its own finding.
