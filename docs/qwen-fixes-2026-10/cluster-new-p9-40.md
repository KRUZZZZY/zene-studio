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
3. The schema now has a maximum of `LatencyCompensation::MaxFrames`. The registry rejects oversized values with InvalidArgs before the handler runs, while negative values remain accepted.
4. The committed offline schema copy was updated to match: `tools/mcp-zene-control/zene_control/commands_snapshot.json` — `mixer.hardware_insert` `latency_frames` now carries `{"maximum": 16384, "type": "integer"}`. The other `latency_frames` entry belongs to a different command.

Negative semantics are preserved: the handler collapses negative values to the -1 measured sentinel before casting, including values below -1.

Load path untouched: `tests/src/core/HardwareIoTestParts1.h:279` (malformed saved latency -> -1 measured) and the saved-extreme bound test are unchanged and still pass. No audio-thread, save/load, Settings-layout, or undo changes; no new control commands added. Realtime: validation runs on the control thread only.

## Regression test

`HardwareIoTest::oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure` in `tests/src/core/HardwareIoTestParts1.h:255`, declared in `tests/src/core/HardwareIoTest.cpp:176`. It sets `latency_frames=300` via `mixer.hardware_insert`, then:

- invokes the same command with `latency_frames: 2147483648.0` (double literal, the exact precedent at `tests/src/gui/StepGridFillTest.cpp:387`) and asserts `!ok`, `errorKind == InvalidArgs`, and `latencyFrames() == 300` still;
- invokes with `latency_frames: -2` (a negative below -1) and asserts success with `settings().latencyOverride == -1` — negatives select the measured figure, including values below -1;
- invokes with `latency_frames: -2147483649.0` (below INT_MIN) and asserts success with `latencyOverride == -1` — the oversized negative takes the same sentinel path, never an overflow cast.

Deterministic: no ping, periods, sleeps or timing (the fixture stops audio processing at `tests/src/core/HardwareIoTestParts1.h:29`).

## Round 2 (QA regression correction)

Round 1's schema used `integerProperty(-1, MaxFrames)`, which newly rejected negative values below -1 although the command documents any negative as "use the measured figure" (`src/core/ControlCommandsHardwareInsert.cpp:179`). QA corrected this on the branch (commit `de9bbd2205`): the schema now carries only a `maximum` (`integerProperty()` plus a `maximum` insert at lines 174-175), and the committed snapshot was updated to `{"maximum": 16384, "type": "integer"}` (no `minimum`). This round verifies that correction in-session: the negative assertions above are new (the `-2` case was added by QA; the below-INT_MIN case was added in this round), the family run passes, and the 4b proof was re-run against the full product diff (round-1 fix plus QA correction). The oversized-value rejection is unchanged: values above `MaxFrames` are rejected by the schema maximum before the handler, and by the handler's double range-check for direct paths.

## Commands run (EXIT codes copied from logs)

Round 1 logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-40.r1/logs/`; round 2 logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-40.r2/logs/`.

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

Round 2 (on top of QA commit `de9bbd2205`; product code unchanged in this round except the test extension):
- `ctest -R '^HardwareIoTest$' --output-on-failure > .../r2/logs/test-1.log 2>&1` at QA HEAD before extending the test — EXIT=0 (`100% tests passed out of 1`).
- `cmake --build build --target HardwareIoTest -j4 > .../r2/logs/build-1.log 2>&1` — EXIT=0; `ctest -R '^HardwareIoTest$' --output-on-failure > .../r2/logs/test-2.log 2>&1` — EXIT=0 (the extended test, including both negative cases, passes against the QA-corrected schema).
- Step 4b proof, product diff taken against the round-1 base: `git diff be86a89e2f HEAD -- src/core/ControlCommandsHardwareInsert.cpp tools/mcp-zene-control/zene_control/commands_snapshot.json > .../r2/logs/fix.patch` (65 lines, contains the handler double-check, the maximum-only schema, and the snapshot maximum) — DIFF_EXIT=0; `git apply -R .../r2/logs/fix.patch` — REVERT_EXIT=0; `cmake --build build --target HardwareIoTest -j4 > .../r2/logs/build-4b-red.log 2>&1` — BUILD_EXIT=0; `ctest -R '^HardwareIoTest$' --output-on-failure > .../r2/logs/test-4b-red.log 2>&1` — EXIT=8 (`FAIL! ... '!refused.ok' returned FALSE`, 44 passed / 1 failed); `git apply .../r2/logs/fix.patch` — APPLY_EXIT=0; `cmake --build build --target zene HardwareIoTest -j4 > .../r2/logs/build-4b-green.log 2>&1` — BUILD_EXIT=0; `ctest -R '^HardwareIoTest$' --output-on-failure > .../r2/logs/test-4b-green.log 2>&1` — EXIT=0.
- Family: `ctest -R '^(HardwareIoTest|MixerInsertLatencyTest|ControlCommandsSnapshot|ControlHardwareIo|PdcMixerTest)$' --output-on-failure > .../r2/logs/test-family.log 2>&1` — EXIT=0 (5/5 passed, including the snapshot canary with the maximum-only schema).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../r2/logs/feature-check.log 2>&1` — EXIT=0, `RESULT: PASS` (all 8 gates).
- Note: `cmake --build build --target MixerInsertLatencyTest ControlCommandsSnapshot` (`build-family.log`) exited 2 with `No rule to make target 'ControlCommandsSnapshot'` — that name is a ctest-only target, not a build target; the corrected command (`--target MixerInsertLatencyTest`, `build-family2.log`) exited 0 and the family ctest above covers the snapshot check.

## Self-check

- "Decision with evidence": REAL — cited above with file:line from this session's reads; the RED failure (`!refused.ok` false = handler returned success) demonstrates the silent-ignore behaviour directly.
- "Deterministic regression test, fails without / passes with": `HardwareIoTest::oversizedInsertLatencyIsRefusedAndKeepsTheCurrentFigure`; RED EXIT=8 (test-red.log, test-4b-red.log), GREEN EXIT=0 (test-green.log, test-4b-green.log). No wall-clock timing, sleeps or races: same-thread registry invocation against a stopped-audio fixture.
- "Fix at the cause, every caller/sibling checked": the cause is the lossy `toInt()` fallback plus the unbounded schema. Both fixed. Siblings checked: `fillSeed` pattern mirrored (`ControlCommandsNoteStepFill.cpp:128`); the sibling `latency_override` bound was deliberately NOT mirrored for the minimum, because that command documents only -1 as its sentinel while this command documents any negative (`src/core/ControlCommandsHardwareInsert.cpp:179`); GUI form source (`MixerHardwareMenu.cpp:148`) checked — the schema maximum bounds its spinbox and all negatives (including -1) stay reachable; saved-project load path (`HardwareIoTestParts1.h:279`) untouched and its tests pass in HardwareIoTest; the other `latency_frames` snapshot entry belongs to a different command and was not altered.
- "No collateral damage": negative values remain accepted and select the measured figure — verified this round by the `-2` and `-2147483649.0` assertions (round 2, `test-2.log` EXIT=0, `test-4b-green.log` EXIT=0); omission keeps the current value; the load path is unchanged. No caller that legitimately sent a negative is newly rejected: the schema carries no minimum.
- "Realtime, undo, commands": no audio-thread change (control-thread validation only); rejection precedes `applyInsert`/`addUndoStep` so no partial apply and no spurious undo step; no commands added (the snapshot canary `ControlCommandsSnapshot` passes).
- "Registration and gates": no new product file, no new header; `feature_check.py` RESULT: PASS; `submit_check.py` FAILs fixed (see its output recorded with the commit).

## Other findings

None noticed in scope. (The sibling `latency_override` handler at `ControlCommandsDeviceParams.cpp:186` uses the same `toInt()` fallback but is protected by its bounded schema `integerProperty(-1, 1 << 20)`, so oversized input is rejected by the registry before the handler runs; left as-is per scope.)
