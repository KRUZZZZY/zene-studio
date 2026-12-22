FIXED

Cluster new-p8-18: "A fractional groove slot may be truncated and accepted" (`src/core/ControlCommandsGroovePool.cpp`, historical line 89).

## Verdict

REAL, now FIXED. The nested `steps[]` entries of `groove.set` declared no integer item properties, so the registry's pre-handler integer validation (`src/core/ControlSchema.cpp:52`, `std::floor(value.toDouble()) == value.toDouble()`) never saw `slot`/`timing`/`velocity`, and the handler silently truncated a fractional value toward zero via `static_cast<int>` instead of refusing it. Submitting `slot: 1.8` wrote the step to slot 1; `timing: 2.5` and `velocity: 100.5` were likewise truncated. The refusal now happens before the undo capture/write, with `InvalidArgs`, and nothing is written.

## Evidence (before the fix)

- `src/core/ControlCommandsGroovePool.cpp:64` (pre-fix): `return static_cast<int>(std::clamp(entry.value(key).toDouble(fallback), -1.0e6, 1.0e6));` truncates any fractional double toward zero.
- `src/core/ControlCommandsGroovePool.cpp:89-90` (pre-fix): `const double slot = entry.value(QStringLiteral("slot")).toDouble(-1.0);` read the raw double for the message while `clampedStepField(entry, QStringLiteral("slot"), -1.0)` (1.8 -> 1) was passed to `setStep`; timing (line 87) and velocity (line 88) went through the same truncation.
- `src/core/ControlGrooveSupport.cpp:200-204` (pre-fix): `grooveStepsProperty()` returned only `{"type":"array","items":{"type":"object"}}` with no item `properties`.
- `src/core/ControlSchema.cpp:162` (pre-fix): `if (!spec.contains(QStringLiteral("properties"))) { return QString(); }` - item objects were never property-checked, so the integer check at `src/core/ControlSchema.cpp:52` never saw 1.8.
- `src/core/ControlRegistry.cpp` validates args before the handler and returns `InvalidArgs`, but it passed here because the steps schema was the loose one above (contrast the top-level `length_ticks`/`step_ticks` `integerProperty` at `src/core/ControlCommandsGroovePool.cpp:327-331`).
- `src/core/GrooveTemplate.cpp:157` (pre-fix line): `if (slot < 0 || slot >= m_slotCount) { return false; }` in `setStep` accepted the truncated slot 1 for a 4-slot groove, so the call succeeded and wrote slot 1.
- `tests/src/core/ControlGrooveCommandsTest.cpp:937` `fractionalTickArgumentsAreRefused()` covered `length_ticks`/`grid`/`humanise_ticks` (`12.5`) but never a fractional step slot/timing/velocity.

## Fix (both layers, as scoped)

1. `src/core/ControlGrooveSupport.cpp` `grooveStepsProperty()`: item properties `slot`/`timing`/`velocity` are now unbounded `integerProperty()`. Unbounded on purpose: the slot range, the half-slot timing bound and the `-1` "no velocity opinion" sentinel (`src/core/GrooveTemplate.cpp:170`, emitted verbatim by `grooveWriteArgs()` at `src/core/ControlGrooveSupport.cpp:152`) are groove-specific and stay with `GrooveTemplate::setStep`; only wholeness belongs in the schema. No `required`/`additionalProperties` was added to items, so clients that omit `timing`/`velocity` (handler defaults 0) are unaffected. The same schema is `grooveDetailSchema()`'s RESULT schema (`src/core/ControlGrooveSupport.cpp:216`); `grooveJson` emits int slot/timing/velocity (`src/core/ControlGrooveSupport.cpp:129-131`), so emitted results remain valid.
2. `src/core/ControlCommandsGroovePool.cpp` `clampedStepField`/`readStepList` (lines 62-99): defense-in-depth - a present but non-whole field is refused with `InvalidArgs` instead of truncated, so a direct/inverse call that bypasses registry validation cannot write slot 1 from 1.8. The refusal is in `readStepList`, reached from `readGrooveBody` (line 179) before the pool XML capture at line 185, so no spurious undo step is recorded.
3. `src/core/ControlGrooveSupport.cpp` `readTicks()` (line 244): hardened for consistency - a non-whole `number` is now refused (`std::floor(number) != number`), so the shared reader never casts a fraction to `tick_t` even if a future caller omits an `integerProperty` declaration. All current callers declare integer schemas, so behaviour is unchanged for them.

Saved-project XML loading (`GrooveTemplate::loadXml` `toInt` path) is untouched. No new control commands were added; nothing on the audio thread changed (schema validation and the handler are control-thread only).

## Regression test

`tests/src/core/ControlGrooveCommandsTest.cpp` `fractionalStepFieldsAreRefused()` (line 977): calls `groove.set` with valid geometry (`length_ticks` 48, `step_ticks` 12) and steps `[{slot:1.8,timing:3,velocity:100}]`, plus `timing:2.5`, `velocity:100.5` and `slot:-0.5` variants. Each must be `!ok` with `InvalidArgs`, `projectPool().find("fracstep") == nullptr`, and the pool size unchanged. Deterministic, no timing involved.

## Commands and EXIT codes

All build/test output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-18.r1/logs/`.

- RED (test added, no product fix yet): `cmake --build build --target ControlGrooveCommandsTest -j4` -> `build-1.log`, EXIT=0; `ctest -R ControlGrooveCommandsTest --output-on-failure` (from `build/tests`) -> `test-red-1.log`, EXIT=8. Failure: `FAIL! ControlGrooveCommandsTest::fractionalStepFieldsAreRefused() '!refused.ok' returned FALSE. (a fractional step field was accepted)` at `tests/src/core/ControlGrooveCommandsTest.cpp(999)`; 21 passed, 1 failed.
- GREEN (with fix): `cmake --build build --target ControlGrooveCommandsTest GrooveTemplateTest zene -j4` -> `build-2.log`, EXIT=0; `ctest -R "ControlGrooveCommandsTest|GrooveTemplateTest" --output-on-failure` -> `test-green-1.log`, EXIT=0 (2/2 passed).
- Prove-it-catches-the-bug (procedure 4b): `git diff -- src/core/ControlCommandsGroovePool.cpp src/core/ControlGrooveSupport.cpp > .../logs/fix.patch` DIFF_EXIT=0; `git apply -R .../logs/fix.patch` REVERT_EXIT=0; rebuild -> `build-red2.log` BUILD_EXIT=0; `ctest -R ControlGrooveCommandsTest` -> `test-red2.log`, EXIT=8 (same FAIL at line 999). Then `git apply .../logs/fix.patch` REAPPLY_EXIT=0; rebuild -> `build-green2.log` BUILD_EXIT=0; `ctest -R "ControlGrooveCommandsTest|GrooveTemplateTest"` -> `test-green2.log`, EXIT=0 (2/2 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> `feature-check.log`, EXIT=0, RESULT: PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS).

## Self-check

- Completion check (`submit_check.py ... new-p8-18`): see the run recorded below; every FAIL fixed and every "?" answered here with evidence.
- Verdict evidence: file:line citations above were read on this branch this session (pre-fix lines from `src/core/ControlCommandsGroovePool.cpp`, `src/core/ControlGrooveSupport.cpp`, `src/core/ControlSchema.cpp`, `src/core/GrooveTemplate.cpp`).
- Regression test fails without the fix and passes with it: EXIT=8 (test-red-1.log, test-red2.log) vs EXIT=0 (test-green-1.log, test-green2.log); `git apply -R`/`git apply` round-trip recorded above.
- Siblings checked: timing and velocity (same `clampedStepField`), the result-schema reuse in `grooveDetailSchema()`, the `-1` velocity sentinel in `grooveWriteArgs()`/`GrooveTemplate::setStep`, and `readTicks()` callers (all schema-protected today; hardened anyway). No other caller of `grooveStepsProperty()` exists (`src/core/ControlCommandsGroovePool.cpp:332` args, `src/core/ControlGrooveSupport.cpp:216` result).
- No collateral damage: saved-project XML loading untouched; omitted timing/velocity still default to 0 (no `required` added); unbounded integer properties do not reject the `-1` sentinel or out-of-groove slot values (those stay `setStep`'s typed refusal).
- Realtime/undo/commands: validation and handler are control-thread only; refusal precedes the undo capture; no control commands added.
- Registration: no new product files; the two changed product files are already registered (feature_check fork-sources PASS EXIT=0).

## Other findings

- None.
