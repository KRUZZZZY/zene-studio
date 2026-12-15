FIXED

new-p20-36: FIXED — a present `input` that is not an array is now refused as `invalid_args` instead of being read as silence.

## The defect

`readInputArgument` tested only `contains("input")` and then converted the value with `QJsonValue::toArray()`:

- Before the fix, `src/core/ControlSampleArray.cpp:93` was `return readSampleArray(args.value(QStringLiteral("input")).toArray(), frames, out);`.
- Qt's own reference says `QJsonArray QJsonValue::toArray() const` returns "a QJsonArray()" — a default-constructed, EMPTY array — "If type() is not Array" (https://doc.qt.io/qt-6/qjsonvalue.html#toArray-1).
- `readSampleArray` then sees zero samples, `0 <= frames` holds, and it copies an empty vector into `*out` and returns success (`src/core/ControlSampleArray.cpp:43-83`). The caller's ramp is replaced by silence and the malformed value is never named.

That contradicts the contract the header states for the same function: "When it is present, it is read and checked by readSampleArray, and \p out is either the caller's samples or untouched - a refused array never replaces what the caller had" (`include/ControlSampleArray.h:74-81`). A present non-array produced neither the caller's samples nor an untouched `out`; it produced silence and a success.

The test proves the old behaviour directly: with the product fix reverted, `ControlSampleArrayTest::refusesANonArrayArgument` fails five times, once for each of `null`, a string, a number, a bool and an object — `test-1-red.log`, `EXIT=8`, `FAIL! ... '!read.ok' returned FALSE. (a non-array 'input' was accepted as silence)`.

## Reachability, stated exactly

Through the two registered commands the gap is today masked by the args schema, not by the reader:

- `wasm.process` types `input` as `arrayProperty()` (`src/core/ControlCommandsWasm.cpp:390`), and `wasm.render_offline` does the same (`src/core/ControlCommandsWasmRender.cpp:340`).
- `arrayProperty()` is `{"type":"array"}` (`src/core/ControlVocabulary.cpp:98-101`), and `ControlRegistry::dispatch` runs `validateArgs` on the command's schema before the handler (`src/core/ControlRegistry.cpp:255`).
- So a non-array sent to either command over the wire is already refused as `invalid_args` today.

The gap is still the reader's: it is the exported (`LMMS_EXPORT`, `include/ControlSampleArray.h:83`) single gate its own header advertises ("The rules live here, once", `:28-39`), both of its callers call it directly (`src/core/ControlCommandsWasm.cpp:314`, `src/core/ControlCommandsWasmRender.cpp:233`), and the reader test calls it without the registry. It goes live for any command whose schema leaves `input` untyped — the finding's own condition. The guard is one branch that returns before anything is reserved or copied, so no reachable behaviour changes and the schema keeps its own refusal.

## Fix

- `src/core/ControlSampleArray.cpp:85-104`: after the absent-argument early return, read the value once, `if (!input.isArray())` return `ControlResult::failure(ControlErrorKind::InvalidArgs, "'input' must be an array of samples")`, otherwise `readSampleArray(input.toArray(), frames, out)`. The guard runs before the `std::vector` reserve, so `*out` is untouched on refusal, as the other refusals already are.
- `include/ControlSampleArray.h:29-31` and `:76-81`: the rules list and the `readInputArgument` doc now state the array rule, so the declaration's contract and the definition agree.
- Both callers pass `read.errorKind` through (`ControlCommandsWasm.cpp:315-319`, `ControlCommandsWasmRender.cpp:234-238`), so the new refusal surfaces as `invalid_args` from either command, wrapped in the command's own "nothing to run" text, exactly like the existing sample refusals.
- Siblings checked: `readSampleArray` takes a typed `QJsonArray`, so array-ness can only be decided by its caller; `readSampleRateArgument` already checks `isDouble()` explicitly (`src/core/ControlSampleArray.cpp:106-124`). No other function in the header takes an untyped value.

## Test matrix

| Path | Case | Test slot |
| --- | --- | --- |
| Normal | `input` absent: the caller's ramp/vector is left alone | `anAbsentArgumentLeavesTheRampAlone` |
| Normal | `input` a numeric array: read, in order, negatives allowed | `aWellFormedArrayInputIsRead`, `acceptsANegativeSample`, `acceptsAnArrayOfExactlyTheFrameCount` |
| Normal | `input: []` is silence, not a refusal | `anEmptyArrayInputIsSilence` (new) |
| Failure | `input` as `null`, string, number, bool, object: `InvalidArgs`, message non-empty, `out` unchanged | `refusesANonArrayArgument` (new) |
| Failure | array with a string/bool element, a non-finite value, 1e300, longer than `frames` | existing `refusesA*` slots |
| Exhaustion | none: the reader has no resource limit; the only limit (`frames`) is unchanged | existing `refusesAnArrayLongerThanTheFrameCount` |
| Reconfiguration | none: the reader keeps no state | — |
| Audio thread | the reader is not on the audio thread; it already allocates its `std::vector`, and the new branch returns before any allocation, logging or lock | — |
| Platform | Qt only, no wasmtime and no Qt-6-only API (`QJsonValue::isArray`, `QJsonValue::Null` and initializer-list `QJsonArray` exist in Qt 5 too), so the TU compiles in every configuration | — |

## Commands and results

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-36.r1/logs`; worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-36`.

| # | Command | EXIT |
| --- | --- | --- |
| 1 | `cmake --build build --target ControlSampleArrayTest -j4 > logs/build-1-red.log 2>&1; echo EXIT=$?` | 0 (`build-1-red.log`) |
| 2 | `cd build/tests && ctest -R '^ControlSampleArrayTest$' --output-on-failure > logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 (`test-1-red.log`: `17 passed, 1 failed`; `refusesANonArrayArgument` fails 5x) |
| 3 | `cmake --build build --target ControlSampleArrayTest -j4 > logs/build-2-green.log 2>&1` (after the fix; log shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlSampleArray.cpp.o`) | 0 |
| 4 | `cd build/tests && ctest -R '^ControlSampleArrayTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 (`100% tests passed out of 1`) |
| 5 | `cmake --build build --target zene -j4 > logs/build-3-zene.log 2>&1` | 0 (`Built target zene`, `Linking CXX executable ../zene`) |
| 6 | `cmake --build build --target ControlSampleOperatorTest ControlSampleStereoTest ControlSampleBakeGuardTest -j4 > logs/build-6-family.log 2>&1` | 0 |
| 7 | `cd build/tests && ctest -R 'ControlSample(Operator\|Stereo\|BakeGuard)Test' --output-on-failure > logs/test-5-family.log 2>&1` | 0 (`100% tests passed out of 3`) |
| 8 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check.log 2>&1` | 0, `RESULT: PASS` |

`ctest -N -R Wasm` reports `Total Tests: 0` in this build (no wasmtime), so the `wasm.*` command-level tests do not exist here; the reader is the only place these rules can be exercised in this configuration, which is what `include/ControlSampleArray.h:22-40` says.

## Step 4b — the test catches the bug

| # | Command | EXIT |
| --- | --- | --- |
| 9 | `git diff -- src/core/ControlSampleArray.cpp include/ControlSampleArray.h > logs/fix.patch` (50 lines) | 0 |
| 10 | `git apply -R logs/fix.patch` | 0 |
| 11 | `cmake --build build --target ControlSampleArrayTest -j4 > logs/build-4-reversed.log 2>&1` | 0 |
| 12 | `cd build/tests && ctest -R '^ControlSampleArrayTest$' --output-on-failure > logs/test-3-reversed.log 2>&1` | 8 (`17 passed, 1 failed`, `refusesANonArrayArgument`) |
| 13 | `git apply logs/fix.patch` | 0 |
| 14 | `cmake --build build --target ControlSampleArrayTest -j4 > logs/build-5-reapplied.log 2>&1` | 0 |
| 15 | `cd build/tests && ctest -R '^ControlSampleArrayTest$' --output-on-failure > logs/test-4-reapplied.log 2>&1` | 0 (`100% tests passed out of 1`) |

## Registration

`include/ControlSampleArray.h`, `src/core/ControlSampleArray.cpp` and `tests/src/core/ControlSampleArrayTest.cpp` are already product files of this fork (`tests/fork-sources.txt:1165`, `:2090`, `:2872`) and the test is already registered (`tests/CMakeLists.txt:327`), so no list file changes. The `fork-sources` gate passes.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Rows 2 and 12 are the reverted runs (`EXIT=8`, `refusesANonArrayArgument`, five `FAIL!` lines for the five value shapes); rows 4 and 15 are the fixed runs (`EXIT=0`, `100% tests passed out of 1`). Row 2 is the test run before any product fix existed, row 12 after `git apply -R` of the same 50-line patch.
- **The test is deterministic.** No wall clock, no sleeps, no threads: the slots build `QJsonObject`/`QJsonArray` values and call `lmms::control::readInputArgument` synchronously. The fixed inputs are `QJsonValue::Null`, `"0.25"`, `0.25`, `true` and `{"samples":[0.25]}`; the sentinel `-12345.0f` from the `read()` helper is not used by the new input slots, which instead assert that a refusal leaves their own `{0.25f, 0.5f}` untouched.
- **The fix is at the cause and complete.** The guard is in `readInputArgument`, the only place a non-array can be observed before `readSampleArray`. Both callers were read (`ControlCommandsWasm.cpp:308-319`, `ControlCommandsWasmRender.cpp:227-238`) and both forward `read.errorKind`, so the refusal is `invalid_args` at command level in the same way as the existing sample refusals; both schemas already refuse a non-array first, so the new branch cannot change their answers. Sibling readers checked: `readSampleRateArgument` checks `isDouble()`, `readSampleArray` receives a typed array.
- **No collateral damage.** The only added condition rejects a present non-array; every accepted case is unchanged, including `input: []` (still silence — `anEmptyArrayInputIsSilence`) and arrays up to `frames` (existing slots). Nothing here touches song documents, save files or undo: the reader takes `QJsonObject` args and a `std::vector<float>*`, writes no project state and is not a command. The three neighbouring sample tests (`ControlSampleOperatorTest`, `ControlSampleStereoTest`, `ControlSampleBakeGuardTest`) still pass (row 7). `zene` links with the change (row 5).
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE** (the ask "if your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it" therefore does not apply, and the code shows the opposite). The old line `src/core/ControlSampleArray.cpp:93` demonstrably returned success with empty samples for five non-array shapes (row 2), and no earlier commit on this branch added the check — the `isArray()` branch appears only in this diff. Reachability through the two registered commands is limited by their schemas (as shown above), which is why the guard is a contract fix rather than a fix for a reachable loss of audio.

## Other findings

- `ctest -N -R 'ControlSample'` in this build tree also lists `ControlSampleOperatorTest`, `ControlSampleStereoTest` and `ControlSampleBakeGuardTest`; they were not built in the configured tree and had to be built by name (row 6). That is a pre-existing build-tree state, not caused by this change.
- The two wasm commands declare `input` as `arrayProperty()`, so the finding's "a command schema leaves `input` untyped" is not true of any command in this tree. If a future command takes samples, it should keep that declaration; the reader now refuses the value even if it does not.
