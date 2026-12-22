FIXED

# Cluster 5346-port — Array arguments to zene.command are silently discarded

## Verdict: REAL, fixed at the cause

A Lua array passed as the arguments table to `zene.command` became an empty JSON object and the
command ran on defaults the script never sent. Two related discards in the same conversion shared
the cause and are fixed together: a mixed/sparse table lost its numeric entries, and the
controller-script entry point discarded a top-level array (and a scalar) the same way.

### Evidence at the base commit

| location (base) | code at the base | why it is the defect |
|---|---|---|
| `src/core/ScriptCommandBridge.cpp:306` (old) | `luaToJson(L, 2, 0, conversion).toObject()` | a sequence table converts to `QJsonArray`, and `QJsonArray::toObject()` is an empty object, so the array is discarded with no error |
| `src/core/ScriptCommandBridge.cpp:361` (old) | the same `.toObject()` in `tableToObject` | the controller-script path (`ControllerScript::luaCommand`, `src/core/ControllerScript.cpp:444`) had the same hole, and also accepted a non-table as `{}` |
| `src/core/ScriptCommandBridge.cpp:170` (old) | `if (lua_type(L, -2) == LUA_TSTRING) { object.insert(...) }` | a table that is not a perfect 1..n sequence was treated as an object and its numeric (and any non-string) keys were silently dropped |
| `src/core/ScriptCommandBridge.cpp:132-143` (old) | `isSequence` compared the key count with `lua_rawlen` | a sparse table can have as many keys as a Lua border it is not, so it could be misread as a sequence (hole as null, named entries dropped) |

All control-command argument schemas are objects (`ControlRegistry::invoke` takes a
`QJsonObject`, `src/core/ControlRegistry.cpp:238`), so an array is never a legitimate arguments
value: it can only be a refusal. Reproduced before any product change (`test-1.log`,
`test-2.log`): `zene.command('events.get_state', {'discarded'})` and
`zene.command('track.add', {'instrument', 'Discarded'})` both ran (`lua: table nil false` /
`table nil`), because `track.add`'s `type` is optional with a default (`src/core/ControlCommandsArrangement.cpp:181-189,212`).

## The fix

- `src/core/ScriptCommandBridge.cpp:380-415` — `tableToObject` now refuses (returning `false`
  with a reason, object cleared) when the conversion is a `QJsonArray`
  (`expects a table of arguments (an object), got an array`, `:405-412`) and when the value is
  not a table at all (`:386-394`). Absent/`nil` still means "no arguments" (`:385`), so
  `zene.command(id)` is unchanged.
- `src/core/ScriptCommandBridge.cpp:324-333` — `luaCommand` now goes through `tableToObject`
  instead of its own `.toObject()`, so both entry points refuse identically and cannot drift.
  The pre-existing scalar check (`:319-323`) is kept.
- `src/core/ScriptCommandBridge.cpp:173-192` — in the object conversion, a non-string key
  (mixed array/object entries, a hole in an array, an out-of-range or non-integer index) fails
  the conversion with `arguments contain a table that mixes array entries with named entries,
  has holes in an array, or has a non-string key` instead of dropping that entry.
- `src/core/ScriptCommandBridge.cpp:131-150` — `isSequence` now checks every key is an integer
  in `1..length` (and their count is `length`), so sparse tables take the refusal above rather
  than being misread as a sequence.
- `include/ScriptCommandBridge.h:91-96` — the exported contract now documents the array /
  non-table / mixed refusals. The controller-script caller already handled a `tableToObject`
  failure as `nil, message, invalid_args` (`src/core/ControllerScript.cpp:442-453`, cluster
  5343), so it needed no change and inherits the fix.

Why this is complete, not a local patch:

- Both paths into the conversion are fixed through the one shared function; `tableToObject`
  has exactly one caller (`ControllerScript::luaCommand`) and `luaCommand` now calls it too.
  There is no third `.toObject()` conversion of Lua tables in the tree.
- No legitimate caller is rejected: a proper object, a proper 1..n array field, an empty table
  (including the existing `emptyTablesAsArrays` handling), and absent/nil arguments all convert
  exactly as before (`aProperArrayFieldStillRuns`, plus the pre-existing slots). The refusal
  fires only for values that JSON objects cannot represent, which previously ran on corrupted
  or discarded data.
- No schema, serialization, undo or command-table change: saved projects and old scripts load
  exactly as before, no control command was added (the `ControlCommandsSnapshot` canary is
  untouched), and a refused call never enqueues, so it takes no undo step.
- Realtime: the conversion runs on the script worker thread / controller-script thread as
  before; no process or render code was touched, and nothing new allocates, locks, waits or
  logs on the audio thread.
- Supported platforms: only `lua_type`/`lua_typename`/`lua_isinteger` (already used in this
  file) and `QJsonValue::isObject` (Qt 5 and Qt 6). The header change is comment-only; the
  declaration is unchanged, and every product target including the header was rebuilt as part
  of `zene` (`ScriptCommandBridge.cpp`, `ControllerScript.cpp`, `ScriptDawBindings.cpp`,
  `ScriptDawEdit.cpp`, `CommandMetadata.cpp`) plus the two test binaries.

### Test matrix (procedure step 3)

| path | case | covered by |
|---|---|---|
| normal | an ordinary object argument runs and answers; a proper 1..n array field runs | `aCommandRunsThroughTheRegistryAndAnswersATable` (existing), `aProperArrayFieldStillRuns` (new) |
| failure (top-level array) | `events.get_state` and `track.add` with array arguments: `nil`, `invalid_args`, message names the array, and no track is added | `aTopLevelArrayArgumentIsRefusedNotDiscarded` (new) |
| failure (mixed/sparse) | a nested mixed table, a sparse array field, and a top-level mixed table are all refused | `aMixedOrSparseTableArgumentIsRefusedNotDiscarded` (new) |
| failure (second entry point) | a controller script's `zene.command` with an array (and, for consistency, a scalar) argument is refused with `invalid_args`; a no-argument call still works via the existing example test | `arrayArgumentsAreRefusedNotDiscarded` (new, `ControllerScriptTest`), `theExampleRunsACommandAndSendsFeedbackToItsPort` (existing) |
| exhaustion / reconfiguration | none new: the depth limit is unchanged (the pre-existing over-deep and at-the-limit slots pass); no runtime-configurable limit is involved | `anOverDeepArgumentIsRefusedNotConvertedToNull`, `anArgumentAtTheNestingLimitStillRuns` (existing) |
| audio thread | not reachable from this path; only script-thread conversion changed | — |
| build | comment-only header change; `zene` and every test binary including the header rebuilt | `build-3.log`, `build-6.log` |

Regression tests: `tests/src/core/ScriptCommandBridgeTest.cpp:207-250` (three new slots) and
`tests/src/core/ControllerScriptTest.cpp:344-368` (one new slot). They use only the Lua surface,
so they compile and run against both the fixed and unfixed product code.

## Commands and results

Every command was run in
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5346-port` (builds) or
`.../build/tests` (ctest); logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/5346-port.r2/logs/`.

| # | command | EXIT | log / result |
|---|---|---|---|
| 1 | `cmake --build build --target ScriptCommandBridgeTest ControllerScriptTest -j4` (new tests, product unchanged) | 0 | `build-1.log` |
| 2 | `ctest -R '^(ScriptCommandBridgeTest\|ControllerScriptTest)$' --output-on-failure` | 8 | `test-1.log`: both new bridge cases `lua: table nil false` (RED); proper-array case passed |
| 3 | `cmake --build build --target ControllerScriptTest -j4` (controller test extended with the scalar case) | 0 | `build-2.log` |
| 4 | `ctest -R '^ControllerScriptTest$' --output-on-failure` | 8 | `test-2.log`: `arrayArgumentsAreRefusedNotDiscarded` failed, 0 of 2 expected feedbacks sent (RED) |
| 5 | `cmake --build build --target zene ScriptCommandBridgeTest ControllerScriptTest -j4` (with the fix) | 0 | `build-3.log` |
| 6 | `ctest -R '^(ScriptCommandBridgeTest\|ControllerScriptTest)$' --output-on-failure` | 0 | `test-3.log`: `100% tests passed out of 2` |
| 7 | `git diff -- src/core/ScriptCommandBridge.cpp include/ScriptCommandBridge.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 | `fix.patch`; product code back to the base, tests kept |
| 8 | `cmake --build build --target zene ScriptCommandBridgeTest ControllerScriptTest -j4` (without the fix) | 0 | `build-4.log` |
| 9 | `ctest -R '^(ScriptCommandBridgeTest\|ControllerScriptTest)$' --output-on-failure` (without the fix) | **8** | `test-4.log`: the three new slots fail (`table nil false`; controller sent 0 of 2) — **the tests catch the bug** |
| 10 | `git apply logs/fix.patch` | 0 | the fix is back |
| 11 | `cmake --build build --target zene ScriptCommandBridgeTest ControllerScriptTest -j4` | 0 | `build-5.log` |
| 12 | `ctest -R '^(ScriptCommandBridgeTest\|ControllerScriptTest)$' --output-on-failure` | 0 | `test-5.log`: `100% tests passed out of 2` |
| 13 | `cmake --build build --target ScriptBindingsTest -j4` (the other test binary including the header) | 0 | `build-6.log` |
| 14 | `ctest -R '^(ScriptCommandBridgeTest\|ControllerScriptTest\|ScriptBindingsTest)$' --output-on-failure` | 0 | `test-6.log`: all three passed |
| 15 | `cmake --build build --target ScriptEngineTest tripleoscillator -j4` | 0 | `build-7.log` |
| 16 | `ctest -R '^ScriptEngineTest$' --output-on-failure` | 0 | `test-7.log` |
| 17 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: `RESULT: PASS` (all eight gates) |

## Self-check

- **The regression tests FAIL with the product change reverted and PASS with it (exit codes).**
  Reverted: `git apply -R .../fix.patch` EXIT=0, rebuild EXIT=0 (`build-4.log`), then
  `ctest -R '^(ScriptCommandBridgeTest|ControllerScriptTest)$'` → **EXIT=8** (`test-4.log`):
  `aTopLevelArrayArgumentIsRefusedNotDiscarded`, `aMixedOrSparseTableArgumentIsRefusedNotDiscarded`
  and `arrayArgumentsAreRefusedNotDiscarded` fail with `lua: table nil false` / 0 feedbacks sent,
  while every pre-existing slot and `aProperArrayFieldStillRuns` pass. Reapplied:
  `git apply .../fix.patch` EXIT=0, rebuild EXIT=0 (`build-5.log`), same ctest → **EXIT=0**
  (`test-5.log`, and again `test-6.log` with `ScriptBindingsTest` added). The first RED run
  before any product change is `test-1.log`/`test-2.log` (EXIT=8).
- **The tests are deterministic (no wall-clock timing, sleeps or races).** They drive
  `ScriptEngine::runString` synchronously through the existing `flushCommandsForRead` seam and
  a controller script through its recorded MIDI client; every expectation is an exact string or
  count (`nil invalid_args true`, track count unchanged, feedback CC 42/43). Nothing depends on
  time, thread scheduling or ordering beyond the synchronous call; there is no seam to inject
  because nothing time- or thread-dependent is involved.
- **The fix is at the cause and complete.** The cause was the `.toObject()` discard in the Lua
  conversion, so the conversion is what refuses now (`ScriptCommandBridge.cpp:380-415` for a
  top-level array/non-table, `:173-192` for mixed/sparse tables at any depth, `:131-150` for
  sequence detection). Both callers were checked: `luaCommand` (`:324-333`, now routed through
  `tableToObject`) and `ControllerScript::luaCommand` (`src/core/ControllerScript.cpp:442-453`,
  unchanged, already handling the refusal). The wider flow was checked too: `Request.args` is a
  `QJsonObject` and every schema is an object, so no command can legitimately take a top-level
  array; nested proper arrays still convert. One behavioural widening is deliberate and tested:
  a scalar passed to a *controller* script's `zene.command` is now refused instead of becoming
  `{}`, matching the bridge path's pre-existing rule (`:319-323`) — covered by the second half
  of `arrayArgumentsAreRefusedNotDiscarded`.
- **No collateral damage.** No schema, result or serialization change, so saved projects and old
  scripts load exactly as before; a proper array field, an empty table, at-the-limit nesting and
  no-argument calls all still run (new and pre-existing slots above). A refused call never
  enqueues, so it takes no undo step, no control command was added (the
  `ControlCommandsSnapshot` canary is untouched), and no process/render code was touched, so
  nothing new runs on the audio thread. The wider family passes: `ScriptBindingsTest` and
  `ScriptEngineTest` (with its `tripleoscillator` plugin built) EXIT=0 (`test-6.log`,
  `test-7.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** The verdict is FIXED. The defect
  is quoted at the base commit in the table above and reproduced before any product change in
  `test-1.log` (`lua: table nil false` — the commands ran, and `track.add` added a track).
- **No skip was added.** The four new slots contain only exact assertions; no `QSKIP`,
  `QEXPECT_FAIL` or disabled case anywhere in the changed test files.
- **Registration and gates.** No new product file and no newly-modified inherited file:
  `ScriptCommandBridge.*` is already registered (`tests/fork-sources.txt:1465`), the test files
  are existing, and `feature_check.py` reports `RESULT: PASS` with exit 0 (`gates-1.log`),
  including fork-sources, complexity (no new item) and file-length.

## Other findings

- Sibling of the same silent-substitution family, not changed here (outside this finding, first
  noted in cluster 5343): `luaToJson`'s `default:` case (`src/core/ScriptCommandBridge.cpp`
  in `luaToJson`) still turns an unsupported Lua value (a function, thread or userdata) into
  JSON null. For every typed field, schema validation refuses that null; for a permissive
  command it would still run. It deserves its own finding rather than being folded into an
  array-arguments fix.
