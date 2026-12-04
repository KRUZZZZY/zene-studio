FALSE-POSITIVE

## Finding

`rack.split` "silently treats a non-array `crossovers` as an empty list" at
`src/core/ControlCommandsDeviceTools.cpp:111` (the finding's historic line 110), so that `"crossovers": 440`
would "succeed instead of returning InvalidArgs".

## Why the command cannot do that

`rack.split` declares `crossovers` as a JSON array in its args schema, and the registry validates every call's
arguments against that schema **before** the handler runs. A non-array therefore never reaches the `toArray()` the
finding quotes; the caller is answered with `InvalidArgs`:

| step | code |
| --- | --- |
| the property is declared an array | `src/core/ControlCommandsDeviceTools.cpp:421` — `{QStringLiteral("crossovers"), arrayProperty()}`, i.e. `{"type": "array"}` (`src/core/ControlVocabulary.cpp:98-101`) |
| arguments are validated before the handler | `src/core/ControlRegistry.cpp:255-259` (`ControlRegistry::invoke` -> `dispatch`, `src/core/ControlRegistry.cpp:238,240`) |
| a number, string, boolean, null or object fails there | `src/core/ControlSchema.cpp:170` -> `checkType`, whose array test is `value.isArray()` (`src/core/ControlSchema.cpp:56`) |
| the reply the caller sees | `crossovers: expected array` (`src/core/ControlSchema.cpp:81`), `ControlErrorKind::InvalidArgs` |

`readCrossovers` (`src/core/ControlCommandsDeviceTools.cpp:109`) has one caller, `rackSplit`
(`src/core/ControlCommandsDeviceTools.cpp:157`), which is registered once and never called directly
(`src/core/ControlCommandsDeviceTools.cpp:414-422`): the only way in is `ControlRegistry::dispatch`, whose
`validateArgs` call is not conditional on the in-process flag (`src/core/ControlRegistry.cpp:240-259`). The registry's
`handler` pointer is called outside `dispatch` in only four places, none of which can carry a caller's JSON to
`rack.split`: the validated `runHandler` (`src/core/ControlRegistry.cpp:463`), a batch that validates each call first
(`src/core/ControlCommandsNoteAcross.cpp:99,258`), `handlerOf` used only for `transport.punch_set`/`punch_clear`
(`src/core/ControlCommandsRecordTools.cpp:71,115-131`) and `project.open` given a path the command builds itself
(`src/core/ControlCommandsSessionPerform.cpp:268`). So line 111 only ever sees a validated array, or the key absent —
and absent is the intended "no crossovers": `RackSplit::crossover()` spreads the bands in octaves
(`src/core/RackSplit.cpp:61-68`).

The other two ways a crossover list can enter the program are safe too: the GUI dialog parses each typed part and
builds a `QJsonArray` (`src/gui/RackMenu.cpp:123-137`), and a saved project's `crossovers` attribute is read value
by value with `toFloat(&ok)` and clamped, so old and hand-edited data loads as before (`src/core/RackSplit.cpp:81-94`).

## Evidence run this session

1. **On the untouched tree, the command refuses the finding's input.** New test
   `DeviceToolsTest::aNonArrayCrossoverIsRefusedBeforeTheHandler`
   (`tests/src/core/DeviceToolsTestParts1.h:148-172`, declared at `tests/src/core/DeviceToolsTest.cpp:301-303`)
   drives `rack.split` on a rack with two chains with `crossovers` as a number, a string, a boolean, `null` and an
   object. Each reply is `InvalidArgs` with a message starting `crossovers: expected array`, and the rack's split is
   still `None` afterwards; an empty array and `[1000.0]` still apply. `test-1.log`, `test-2.log`: EXIT=0,
   `Totals: 3 passed, 0 failed, 0 skipped`. No product file was changed for this run.
2. **The finding's mechanism is what would happen if the schema did not declare the array.** As a scratch experiment
   (reverted afterwards; `git diff -- src/` empty again and the file's sha256 back to
   `9f46ff32ba62181bca7839eca833bea213792c3c97347c4719123f46615e6a78`, the HEAD blob), line 421 was changed to
   `{QStringLiteral("crossovers"), QJsonObject()}` (accepts any JSON) and `DeviceToolsTest` was rebuilt. The same
   test then FAILED: `Actual (refused.errorKind) : 0`, `Expected (ControlErrorKind::InvalidArgs): 3`, at
   `DeviceToolsTestParts1.h(158)` — `test-3-experiment.log`, EXIT=1. Restored and rebuilt: `test-4-restored.log`,
   EXIT=0. So the handler does read a non-array as an empty list exactly as the finding says, and the shipped schema
   declaration is what stops that from being reachable: the command never "succeeds".

## Test matrix

| path | case | result |
| --- | --- | --- |
| normal | `crossovers: []` and `[1000]`, `mode: bands`, two-chain rack | applies; `crossoverCount` 1 — `aNonArrayCrossoverIsRefusedBeforeTheHandler` |
| failure (schema) | `crossovers` number / string / boolean / null / object | `InvalidArgs`, `crossovers: expected array`, split untouched |
| failure (handler) | element outside `MinCrossoverHz..MaxCrossoverHz` | `InvalidArgs` from `readCrossovers` (`src/core/ControlCommandsDeviceTools.cpp:112-129`); already covered by `aRackSplitIsSetSavedAndUndone` (`tests/src/core/DeviceToolsTestParts1.h:116-117`) |
| exhaustion | more than `RackSplit::MaxBands - 1` crossovers | `InvalidArgs` (`src/core/ControlCommandsDeviceTools.cpp:112-116`) |
| reconfiguration | re-applying the same split | no second undo step — `reapplyingAnUnchangedRackSplitDoesNotAddUndoStep` |
| audio thread | this change touches no product code; `rack.split` is a UI-thread command editing `Rack::setSplit` | n/a |
| platform | test-only change: QtTest, no POSIX path, no Qt-6-only API, no wall-clock or thread | `feature_check.py` PASS |

## What changed

Only the test: a method in `tests/src/core/DeviceToolsTestParts1.h` and its declaration in
`tests/src/core/DeviceToolsTest.cpp`. No product file. A handler-side "is it an array" check would be dead code that
no command-level test could reach (the `InvalidArgs` comes first) — the test that proves nothing the brief warns
about. The test is still worth keeping: it fails the moment the schema declaration stops saying `array`, which is
the latent defect the finding describes.

## Commands and EXIT codes

| # | command | log | EXIT |
| --- | --- | --- | ---: |
| 1 | `cmake --build build --target DeviceToolsTest -j4` (first build of the new test) | `build-1.log` | 0 |
| 2 | `cd build/tests && ./DeviceToolsTest aNonArrayCrossoverIsRefusedBeforeTheHandler` | `test-1.log` | 0 |
| 3 | `cmake --build build --target DeviceToolsTest -j4` (after pinning the exact refusal message) | `build-2.log` | 0 |
| 4 | `cd build/tests && ./DeviceToolsTest aNonArrayCrossoverIsRefusedBeforeTheHandler` | `test-2.log` | 0 |
| 5 | `cmake --build build --target DeviceToolsTest -j4` (scratch experiment: schema property loosened to `{}`) | `build-3-experiment.log` | 0 |
| 6 | `cd build/tests && ./DeviceToolsTest aNonArrayCrossoverIsRefusedBeforeTheHandler` | `test-3-experiment.log` | 1 (FAIL: errorKind 0 vs 3) |
| 7 | `cp <logs>/experiment-product-orig.cpp src/core/ControlCommandsDeviceTools.cpp && cmake --build build --target DeviceToolsTest -j4` | `build-4-restored.log` | 0 |
| 8 | `cd build/tests && ./DeviceToolsTest aNonArrayCrossoverIsRefusedBeforeTheHandler` | `test-4-restored.log` | 0 |
| 9 | `cd build/tests && ctest -R DeviceToolsTest --output-on-failure` | `test-5-family.log` | 0 |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 |

No `fix.patch` reversal was run because there is no product hunk to reverse: `git diff -- src/ include/ plugins/` is
empty. The guard the test pins was removed and restored by hand (rows 5-7) and the file's sha256 matches HEAD again.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-13` (`submit-1.log`):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p22-13.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  PASS  gates (feature_check.py)
RESULT: PASS - submit
SUBMIT_EXIT=0
```

`feature_check.py` after the commit (`gates-2.log`, 3 changed files): all eight rows PASS, `FEATURE_CHECK_EXIT=0`,
including complexity and file-length ("no new item in your files").

## Self-check

- **The test fails when the guard is removed and passes when it is back.** There is no product change to revert, so
  the equivalent was done on the guard itself: with the schema's `arrayProperty()` replaced by an accept-anything
  `QJsonObject()` the test failed (`test-3-experiment.log`, EXIT=1, `Actual 0` / `Expected 3`); restored, it passed
  (`test-4-restored.log`, EXIT=0). On the shipped code as committed it passes (EXIT=0) — which is exactly why the
  verdict is FALSE-POSITIVE and not FIXED.
- **Deterministic.** No sleeps, threads or clock: the test creates a mixer channel and a rack chain, then calls
  `ControlRegistry::invoke` with fixed JSON values. `test-1.log` and `test-2.log` show `0 skipped`.
- **At the cause and complete.** The cause of the finding's premise is the schema declaration
  (`src/core/ControlCommandsDeviceTools.cpp:421`) plus `checkType`'s `isArray()` (`src/core/ControlSchema.cpp:56`);
  both are exercised. `readCrossovers`'s only caller and the single registration of `rack.split` were checked, as
  were the four places the registry's `handler` pointer is called outside `dispatch` (none reaches `rack.split` with
  caller JSON — see above), the GUI (`src/gui/RackMenu.cpp:123-137`) and save-file (`src/core/RackSplit.cpp:81-94`)
  paths.
  Sibling commands: a search of `src/` for `crossovers` finds only this one args declaration — the other hits are the
  split report (`src/core/ControlRackSupport.cpp:222-232`, `rack.get_state` reads it, it does not take it as an
  argument), the reversibility row's description, `Rack`/`RackSplit` storage and the GUI dialog. `rack.split` is the
  only command that reads a crossover list from its arguments, so there is no sibling to keep consistent.
- **No collateral damage.** `crossovers: []` (the legitimate empty list) and `[1000.0]` still apply, the existing
  out-of-range and over-count refusals are untouched, and `RackSplit::load` still clamps saved values, so old
  projects load exactly as before. The only edit is a test method; no limit or check was added to product code.
- **FALSE-POSITIVE evidence.** `src/core/ControlCommandsDeviceTools.cpp:421` (array declared) +
  `src/core/ControlSchema.cpp:56,81,170` (type test and message) + `src/core/ControlRegistry.cpp:255-259`
  (validation before the handler), plus the runtime runs in rows 2, 4, 6 and 8.

## Other findings

- `readCrossovers` (`src/core/ControlCommandsDeviceTools.cpp:111`) is not defensive about the container type: it
  trusts the schema for "is a list" and checks only the elements. That is the intended split of work (the schema
  cannot type the elements — the property declares no `items`), and the new test now guards the trust.
- `RackSplit::load` silently drops an unparsable `crossovers` part (`src/core/RackSplit.cpp:86-92`). Intended for
  hand-edited and old files; not changed here.
