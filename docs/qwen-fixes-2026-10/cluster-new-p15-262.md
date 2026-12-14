FALSE-POSITIVE

new-p15-262: FALSE-POSITIVE

The finding says a request with `"buses": null` (or a string) reaches `audioio::parseSide`, whose `toArray()` reads it as no buses, so the side is saved with its custom buses erased and the defaults come back. On this branch the value never reaches `parseSide`: `audio.io_setup` types `buses` as an array, `ControlRegistry::dispatch` validates the args before the handler, and the only caller of `parseSide` is that handler. The call fails as `invalid_args` and nothing is written.

## Evidence

- The gap the finding names is in the function: `src/core/AudioIoSetup.cpp:305-313` tests only `contains("buses")`, clears `side->buses` and then iterates `json.value("buses").toArray()`. Qt returns an empty array for a non-array value (Qt 6.12 `QJsonValue::toArray`, https://doc.qt.io/qt-6/qjsonvalue.html#toArray-1), so the function would return true with no buses. The documented contract is at `include/AudioIoSetup.h:108-111`.
- `parseSide` has one caller in the tree: `readSides` at `src/core/ControlCommandsHardwareIo.cpp:120-121`, called only by `ioSetup` (`:129`), registered as `audio.io_setup` at `src/core/ControlCommandsHardwareIo.cpp:270-276`.
- The args schema types the field: `sideSchema()` at `src/core/ControlCommandsHardwareIo.cpp:256-260` declares `buses` as `arrayProperty()`, which is `{"type":"array"}` (`src/core/ControlVocabulary.cpp:98-101`); `defineCommandWithSchema` stores it as `cmd.argsSchema` (`src/core/ControlCommandDef.cpp:42`).
- The check runs before the handler: `src/core/ControlRegistry.cpp:255-259` returns `ControlErrorKind::InvalidArgs` when `validateArgs` reports a violation, before `runOnUiThread`/`runHandler` (`:277-306`). `validateArgs` (`src/core/ControlSchema.cpp:178-184`) reaches `validateValue` (`:168-176`), `checkProperties` (`:130-148`, the sub-path `"outputs.buses"` is built at `:143`) and `checkType` (`:66-82`), where `"array"` matches only `value.isArray()` (`:56`) and anything else returns `"<path>: expected array"` (`:81`). A `null`, string, number or object `buses` is refused there and the handler never runs.
- Every in-tree entry point goes through `invoke`: the control socket (`src/core/ControlServer.cpp:559`), undo inverses (`src/core/ControlCommandsControl.cpp:390`), the GUI menu entry, which sends `{}` (`src/gui/MixerHardwareMenu.cpp:149`). The only direct `command->handler(...)` calls are `src/core/ControlCommandsNoteAcross.cpp:130` (validated at `:85`), `src/core/ControlCommandsRecordTools.cpp:69` (`transport.punch_*` only) and `src/core/ControlCommandsSessionPerform.cpp:267` (`project.open`). Workflow steps validate their stored args at `src/gui/ControlCommandsMacros.cpp:117`.
- Siblings checked, and they carry the same guard: `channels` is `integerProperty(1, MaxChannels)` and `names` is `arrayProperty()` in the same `sideSchema()`, for both `outputs` and `inputs`; the input count has its own refusal at `src/core/ControlCommandsHardwareIo.cpp:114-119`. The new guard test exercises `buses` on both sides.

## Why no product change

The reported data loss needs a caller that hands `parseSide` an unvalidated object; there is none in the tree, so the fix would be dead code for every caller and would change an exported API (`include/AudioIoSetup.h:111`) for values nobody sends. This is the same shape as the accepted `cluster-2983` FALSE-POSITIVE: the helper's gap is real, the schema is what makes it unreachable. If a reviewer wants defence in depth, the one-line change is to make `src/core/AudioIoSetup.cpp:305` refuse a non-array `buses` (`if (!json.value("buses").isArray()) { return fail(error, ...); }`) instead of reading it as an empty list. That is a choice for the reviewer, not a bug fix, so I did not make it.

## Regression guard

`HardwareIoTest::aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses` (`tests/src/core/HardwareIoTest.cpp:195-198`, body in `tests/src/core/HardwareIoTestParts2.h:141-181`). It stores a four-output setup with the custom buses `Main` (1/2) and `Phones` (3/4), then sends `buses` as `null`, a string, a number and an object on `outputs` and on `inputs` and asserts, per call: the stored entry is unchanged (the symptom is the erased buses, so that check comes first), the reply is `invalid_args`, its message names `buses`, and the undo depth did not move. Finally it reads the buses back from `audio.io_list`, then undoes the setup and checks the stored entry is exactly what it was.

The test passes on the unchanged code (`test-1.log`, `EXIT=0`) as expected for a not-real finding. Its teeth are shown by the mutation below: with the schema's `arrayProperty()` on `buses` replaced by an untyped `QJsonObject()`, the call is accepted and the stored buses disappear - `run-mutation-red-2.log`, `EXIT=1`, `FAIL! ... 'audioio::storedEntry(key) == stored' returned FALSE. (null)`, `HardwareIoTestParts2.h(167)`. That mutation is the only way the finding's symptom can appear, and the guard catches it.

## Test matrix

| Path | What it covers |
| --- | --- |
| Normal | a valid `buses` array replaces the buses; the same call also feeds the guard test's setup (`audio.io_setup` with `channels` 4 and two buses) |
| Failure | `buses` as `null`, string, number, object, on `outputs` and on `inputs`: `invalid_args`, stored entry untouched, undo depth untouched |
| Exhaustion | none: the finding adds no limit; `channels` keeps its `1..MaxChannels` range |
| Reconfiguration | `audio.io_list` still reports `Main` and `Phones` after the refusals; one `control.undo` puts the pre-test entry back |
| Audio thread | no product change; the test runs on the test thread and only calls commands |
| Platform | QtTest only, no POSIX paths or Qt-6-only API; `QJsonValue::Null` and initializer-list `QJsonArray` are Qt 5.15 too |

## Commands and results

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-262.r1/logs`. All commands ran in the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p15-262`.

| Step | Command | Result |
| --- | --- | --- |
| Build with the guard test, product code unchanged | `cmake --build build --target HardwareIoTest -j4 > $L/build-1.log 2>&1` | EXIT=0 |
| Guard case, unchanged code (GREEN) | `cd build/tests && ./HardwareIoTest aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses > $L/test-1.log 2>&1` | EXIT=0, `Totals: 3 passed, 0 failed` |
| Family, unchanged code | `cd build/tests && ctest -R HardwareIoTest --output-on-failure > $L/test-2.log 2>&1` | EXIT=0, 1/1 passed |
| Mutation: drop the schema's array type on `buses` | `cp src/core/ControlCommandsHardwareIo.cpp $L/ControlCommandsHardwareIo.orig.cpp && sed -i 's/{QStringLiteral("buses"), arrayProperty()}});/{QStringLiteral("buses"), QJsonObject()}});/' src/core/ControlCommandsHardwareIo.cpp` | shell exit 0; `git diff` shows the one-line change |
| Rebuild with the mutation | `cmake --build build --target HardwareIoTest -j4 > $L/build-2-mutation.log 2>&1` | BUILD_EXIT=0 |
| Guard case under the mutation (RED, first check) | `cd build/tests && ./HardwareIoTest aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses > $L/run-mutation-red.log 2>&1` | EXIT=1, `FAIL! ... '!refused.ok' returned FALSE. (null)` |
| Reorder the guard so the erased-buses check runs first | edit in `tests/src/core/HardwareIoTestParts2.h` (`storedEntry(key) == stored` before `!refused.ok`) | shell exit 0 |
| Rebuild with the mutation | `cmake --build build --target HardwareIoTest -j4 > $L/build-2b-mutation.log 2>&1` | BUILD_EXIT=0 |
| Guard case under the mutation (RED, the symptom) | `cd build/tests && ./HardwareIoTest aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses > $L/run-mutation-red-2.log 2>&1` | EXIT=1, `FAIL! ... 'audioio::storedEntry(key) == stored' returned FALSE. (null)` at `HardwareIoTestParts2.h(167)` |
| Restore the product file | `cp $L/ControlCommandsHardwareIo.orig.cpp src/core/ControlCommandsHardwareIo.cpp && git status --short` | only `tests/src/core/HardwareIoTest.cpp` and `tests/src/core/HardwareIoTestParts2.h` modified; product file identical to HEAD |
| Rebuild after the restore | `cmake --build build --target HardwareIoTest -j4 > $L/build-3-restored.log 2>&1` | BUILD_EXIT=0 |
| Guard case restored (GREEN) | `cd build/tests && ./HardwareIoTest aWronglyTypedBusesFieldIsRefusedAndKeepsTheBuses > $L/run-restored.log 2>&1` | EXIT=0 |
| Family restored (GREEN) | `cd build/tests && ctest -R HardwareIoTest --output-on-failure > $L/test-3-restored-family.log 2>&1` | EXIT=0, 1/1 passed |
| Gates, before this report existed | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1` | EXIT=0, `RESULT: PASS` (2 changed files) |
| Gates, with this report | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-2.log 2>&1` | EXIT=0, `RESULT: PASS` (3 changed files; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS) |

Procedure step 4b (`git diff -- <product files> > fix.patch`, `git apply -R`) does not apply: there is no product change. The mutation above is the equivalent proof that the guard catches the reported symptom.

## Self-check

- *The regression test FAILS with your product change reverted and PASSES with it (exit codes).* There is no product change. The guard passes on the unchanged tree (`test-1.log` and `run-restored.log`, EXIT=0; family `test-3-restored-family.log`, EXIT=0). With the schema's `buses` type removed - the only way the reported symptom can appear - it fails at the stored-buses check (`run-mutation-red-2.log`, EXIT=1) and the earlier variant fails at the accepted call (`run-mutation-red.log`, EXIT=1). With the file restored and rebuilt it passes again (EXIT=0).
- *The test is deterministic.* No timing, sleeps, threads or files: it calls `ControlRegistry::invoke` and reads the config value the handler stores, comparing QJsonObject values. The buses it uses are explicit (`Main` 1/2, `Phones` 3/4) on a four-channel setup, so no device-granted count enters the assertions.
- *The fix is at the cause and complete: every caller and sibling checked.* `parseSide` has exactly one caller (`ControlCommandsHardwareIo.cpp:120-121`); every entry point to that handler validates args first (`ControlRegistry.cpp:255-259`). Siblings `channels` and `names`, on both `outputs` and `inputs`, are typed in the same schema (`ControlCommandsHardwareIo.cpp:256-260`), and the guard test covers `buses` on both sides. No product code changed.
- *No collateral damage.* Only two test files changed; the existing `HardwareIoTest` cases still pass (`ctest -R HardwareIoTest`, EXIT=0). Saved data is untouched: the test restores the stored entry through the command's own undo and asserts equality with the pre-test entry (`HardwareIoTestParts2.h:179-180`). Old projects are unaffected because the setup lives in the machine config, not the project.
- *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.* `src/core/ControlCommandsHardwareIo.cpp:256-260` (buses typed as `arrayProperty()`), `src/core/ControlRegistry.cpp:255-259` (validated before the handler), `src/core/ControlSchema.cpp:56` and `:81` (`"array"` is `isArray()`, else `expected array`), `src/core/AudioIoSetup.cpp:305-313` (the helper gap that the schema keeps unreachable).
- *Nothing runs on the audio thread.* No product code changed; the test drives commands from the test thread only.

## Other findings

- `parseSide`'s `channels` branch (`src/core/AudioIoSetup.cpp:290-295`) sets `side->channels` from `toInt()`, so a non-integer would read as 0 and drop every bus through `erase_if`. Like `buses`, the value cannot reach it: `integerProperty(1, MaxChannels)` refuses it at `src/core/ControlCommandsHardwareIo.cpp:258`. Same latent class, same guard; not fixed here.
- `sideFromStorage` (`src/core/AudioIoSetup.cpp:120-130`) reads stored config leniently (`toArray()`/`toInt()` defaults) and `fill()` re-adds default buses. That is the load path for a hand-edited or older config entry and is deliberately tolerant; it is not the request path the finding describes.
