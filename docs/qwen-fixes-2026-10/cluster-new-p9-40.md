FIXED

Cluster new-p9-40: Oversized hardware insert latency can be silently ignored.

## Verdict evidence

REAL, confirmed in current code before the fix:

- `src/core/ControlCommandsHardwareInsert.cpp:81` — `args.value(QStringLiteral("latency_frames")).toInt(s->latencyOverride)` converts with the CURRENT setting as the fallback. For a JSON number outside `int` range (e.g. 2147483648) `QJsonValue::toInt()` returns that fallback, so the requested value never reaches the range check.
- `src/core/ControlCommandsHardwareInsert.cpp:82` — the only guard ran on the already-converted int (`latency > LatencyCompensation::MaxFrames`), so the oversized value was validated as the old setting.
- `src/core/ControlCommandsHardwareInsert.cpp:118` — `if (after == before) { return success }` made the fallback case a silent no-op success; any other field changes in the same call still applied while the latency was dropped.
- `src/core/ControlCommandsHardwareInsert.cpp:172` (pre-fix) registered an unbounded `integerProperty()` for `latency_frames`; `src/core/ControlVocabulary.cpp:85` is only `{"type":"integer"}`, and `src/core/ControlSchema.cpp:50,84` lets 2147483648 pass registry validation (integer check is `isDouble && floor==value`; `checkRange` only fires when the spec carries minimum/maximum).
- `include/LatencyCompensation.h:57` — `MaxFrames = 1 << 14` (16384), the bound the handler check intended to enforce.

## Fix

`src/core/ControlCommandsHardwareInsert.cpp`:

1. `readInsertFields` (lines 81-92 after the fix): when `latency_frames` is present, the value is read as a double (`toDouble`) and range-checked against `MaxFrames` as a double BEFORE any int cast, mirroring `fillSeed` at `src/core/ControlCommandsNoteStepFill.cpp:128`. The cast is guarded: negatives collapse to the -1 measured sentinel (`include/HardwareInsert.h:84`) before casting, non-negatives cast only after the > MaxFrames check passes. An oversized value now returns InvalidArgs before `applyInsert`/`addUndoStep`, so a mixed call cannot partially apply.
2. Omitting `latency_frames` keeps the current value (branch on `args.contains`, like the send/return reads), preserving the documented "What is not given is kept" contract.
3. The schema is now bounded: `integerProperty(-1, LatencyCompensation::MaxFrames)` at line 182, mirroring the sibling `latency_override` at `src/core/ControlCommandsDeviceParams.cpp:449` (`integerProperty(-1, 1 << 20)`). This makes the registry reject oversized values with InvalidArgs before the handler runs, and bounds the generated Hardware Insert form's spinbox (`src/gui/MixerHardwareMenu.cpp:148` builds from this schema; -1 stays reachable as the measured sentinel).
4. The committed offline schema copy was updated to match: `tools/mcp-zene-control/zene_control/commands_snapshot.json` — `mixer.hardware_insert` `latency_frames` now carries `{"maximum": 16384, "minimum": -1, "type": "integer"}` (same key order/format as the existing `latency_override` entry at line 21289). The second `latency_frames` entry (line ~26230, a different command's integer property) was left untouched.

Negative semantics deliberately preserved: the handler still collapses any negative to the -1 measured sentinel (the schema's -1 minimum newly rejects values below -1 that reach it through the registry, the same posture as the sibling `latency_override` bound; the handler-side double check keeps the any-negative-to-measured rule for direct handler paths). Oversized negatives hit the same trap and are covered by the chosen rule: below -1 is rejected by the schema, and the handler collapses any negative to -1 before casting so no overflow cast can occur.

Load path untouched: `tests/src/core/HardwareIoTestParts1.h:279` (malformed saved latency -> -1 measured) and the saved-extreme bound test are unchanged and still pass. No audio-thread, save/load, Settings-layout, or undo changes; no new control commands added. Realtime: validation runs on the control thread only.

## Regression test

`HardwareIoTest::oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure` in `tests/src/core/HardwareIoTestParts1.h:255`, declared in `tests/src/core/HardwareIoTest.cpp:176`. It sets `latency_frames=300` via `mixer.hardware_insert`, then invokes the same command with `latency_frames: 2147483648.0` (double literal, the exact precedent at `tests/src/gui/StepGridFillTest.cpp:387`) and asserts `!ok`, `errorKind == InvalidArgs`, and `latencyFrames() == 300` still. Deterministic: no ping, periods, sleeps or timing (the fixture stops audio processing at `tests/src/core/HardwareIoTestParts1.h:29`).

## Commands run (EXIT codes copied from logs)

All logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-40.r1/logs/`.

RED (test written before the fix; product untouched):
- `cmake --build build --target HardwareIoTest -j4 > .../logs/build-red.log 2>&1` — EXIT=0
- `ctest -R '^HardwareIoTest$' --output-on-failure > .../logs/test-red.log 2>&1` — EXIT=8. Output: `FAIL! : HardwareIoTest::oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure() '!refused.ok' returned FALSE. ()` / `Totals: 44 passed, 1 failed`. The handler returned success with the old value, exactly the reported bug.

GREEN (with the fix):
- `cmake --build build --target zene HardwareIoTest -j4 > .../logs/build-green.log 2>&1` — EXIT=0
- `ctest -R '^HardwareIoTest$' --output-on-failure > .../logs/test-green.log 2>&1` — EXIT=0. `100% tests passed out of 1`.

Step 4b proof (test catches the bug):
- `git diff -- src/core/ControlCommandsHardwareInsert.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` — REVERT_EXIT=0
- `cmake --build build --target HardwareIoTest -j4 > .../logs/build-4b-red.log 2>&1` — BUILD_EXIT=0
- `ctest -R '^HardwareIoTest$' --output-on-failure > .../logs/test-4b-red.log 2>&1` — EXIT=8 (same `!refused.ok` FAIL, 44 passed / 1 failed)
- `git apply .../logs/fix.patch` — APPLY_EXIT=0
- `cmake --build build --target zene HardwareIoTest MixerInsertLatencyTest -j4 > .../logs/build-4b-green.log 2>&1` — BUILD_EXIT=0
- `ctest -R '^HardwareIoTest$' --output-on-failure > .../logs/test-4b-green.log 2>&1` — EXIT=0

Family (after the snapshot edit):
- `ctest -R '^(ControlCommandsSnapshot|HardwareIoTest|MixerInsertLatencyTest|ControlHardwareIo|PdcMixerTest)$' --output-on-failure > .../logs/test-family2.log 2>&1` — EXIT=0 (5/5 passed). An earlier run (`test-family.log`, EXIT=8) had `PdcMixerTest` as Not Run because that binary was not built yet; it was built (`build-pdc.log` EXIT=0, `test-pdc.log` EXIT=0) and the re-run passes.

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check2.log 2>&1` — EXIT=0, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS). An earlier run before the snapshot edit (`feature-check.log`) also exited 0.

## Self-check

- "Decision with evidence": REAL — cited above with file:line from this session's reads; the RED failure (`!refused.ok` false = handler returned success) demonstrates the silent-ignore behaviour directly.
- "Deterministic regression test, fails without / passes with": `HardwareIoTest::oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure`; RED EXIT=8 (test-red.log, test-4b-red.log), GREEN EXIT=0 (test-green.log, test-4b-green.log). No wall-clock timing, sleeps or races: same-thread registry invocation against a stopped-audio fixture.
- "Fix at the cause, every caller/sibling checked": the cause is the lossy `toInt()` fallback plus the unbounded schema. Both fixed. Siblings checked: `fillSeed` pattern mirrored (`ControlCommandsNoteStepFill.cpp:128`); sibling `latency_override` bound mirrored (`ControlCommandsDeviceParams.cpp:449`); GUI form source (`MixerHardwareMenu.cpp:148`) checked — the schema bound also bounds its spinbox and -1 stays reachable; saved-project load path (`HardwareIoTestParts1.h:279`) untouched and its tests pass in HardwareIoTest; the other `latency_frames` snapshot entry belongs to a different command and was not altered.
- "No collateral damage": schema minimum -1 newly rejects < -1 (previously collapsed to measured) — deliberate, consistent with the sibling bound; omission keeps current value; the load path is unchanged; the full HardwareIoTest (44 cases) and the family run pass.
- "Realtime, undo, commands": no audio-thread change (control-thread validation only); rejection precedes `applyInsert`/`addUndoStep` so no partial apply and no spurious undo step; no commands added (the snapshot canary `ControlCommandsSnapshot` passes).
- "Registration and gates": no new product file, no new header; `feature_check.py` RESULT: PASS; `submit_check.py` FAILs fixed (see its output recorded with the commit).

## Other findings

None noticed in scope. (The sibling `latency_override` handler at `ControlCommandsDeviceParams.cpp:186` uses the same `toInt()` fallback but is protected by its bounded schema `integerProperty(-1, 1 << 20)`, so oversized input is rejected by the registry before the handler runs; left as-is per scope.)
