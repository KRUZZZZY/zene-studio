FIXED

new-p9-36: FIXED

## What the finding was, and what the code did

`export.set_dither`, `export.set_src_quality` and `export.set_loudness_report` recorded an undo step and emitted a reversible `__transaction` payload on every call, whether or not the request changed anything. The finding's line (`ControlCommandsExport.cpp:173` when it was filed) is the dither handler's `control::addUndoStep(...)`; both setter siblings below it had the same shape.

The premise held, and the damage is larger than "the stack advances": `ProjectJournal::addJournalAction()` clears the redo stack on every step it pushes ([ProjectJournal.cpp:319](../../src/core/ProjectJournal.cpp:319)), so a no-op set also threw away a redo the user had not used yet.

Before the fix, in this session's RED run (`logs/test-red-4b-base.log`):

```
- export.set_src_quality moved the journal for a value it already held: (depth, redo_depth, transactions) (1, 0, 4) -> (2, 0, 5)
- export.set_dither moved the journal for a value it already held: (depth, redo_depth, transactions) (2, 0, 5) -> (3, 0, 6)
- export.set_loudness_report moved the journal for a value it already held: (depth, redo_depth, transactions) (3, 0, 6) -> (4, 0, 7)
- export.set_loudness_report moved the journal for a value it already held: (depth, redo_depth, transactions) (4, 1, 8) -> (5, 0, 9)
- the redo a no-op must not drop is gone: {'can_redo': False, 'can_undo': True, 'redone': False}
```

The last two lines are the redo loss: the no-op sent after an undo took `redo_depth` from 1 to 0, and the `control.redo` after it answered `redone: false`.

## The fix

Each setter now compares the requested value with the one in force and, for a request that changes nothing, skips the setter, the undo step and the transaction payload - the rule `meter.arm` already applies to a repeated arm ([ControlCommandsMeter.cpp:195](../../src/core/ControlCommandsMeter.cpp:195)). The reply keeps its shape and still reports `previous` (equal to the value in force); only the private `__transaction` key is absent, which is exactly what `ControlRegistry::changedNothing()` reads to record no transaction for a call that changed nothing ([ControlRegistry.cpp:322](../../src/core/ControlRegistry.cpp:322)).

- `export.set_dither`: `const bool changes = requested != previous;` at [ControlCommandsExport.cpp:239](../../src/core/ControlCommandsExport.cpp:239), step + setter guarded at 240, record attached at 251.
- `export.set_src_quality`: same comparison at [ControlCommandsExport.cpp:304](../../src/core/ControlCommandsExport.cpp:304); the `Busy` refusal for a converter that cannot be created is kept for every real change (`changes && !setSrcQuality(parsed)`), the step is guarded at 311 and the record attached at 320.
- `export.set_loudness_report`: same comparison at [ControlCommandsExport.cpp:366](../../src/core/ControlCommandsExport.cpp:366), guarded at 367, record attached at 377.
- The three record builders - `attachDitherTransaction`, `attachSrcQualityTransaction`, `attachLoudnessTransaction` ([ControlCommandsExport.cpp:92](../../src/core/ControlCommandsExport.cpp:92), [109](../../src/core/ControlCommandsExport.cpp:109), [126](../../src/core/ControlCommandsExport.cpp:126)) - hold the existing payload verbatim and return immediately for `!changes`. They are there because the complexity ratchet counts the handler lambdas: with the payload inline, `registerExportSetDither` measured CCN 11 (over the 10 target) and the gate failed; with the record building beside it, `python3 -m lizard src/core/ControlCommandsExport.cpp` reports CCN 10 for that function and 6 / 2 for the other two. No gate, baseline or ratchet was touched.

`ExportRenderSettings::setSrcQuality()` was already idempotent ([ExportRenderSettings.cpp:132](../../src/core/ExportRenderSettings.cpp:132)); the defect was entirely the command handlers' unconditional bookkeeping, so the setting holders themselves are unchanged.

## The regression test

`tests/control-export-settings.py` - the existing registered ctest for this command group (`ControlExportSettings`, registered at [tests/CMakeLists.txt:7841](../../tests/CMakeLists.txt:7841)) - gains section 6 at [tests/control-export-settings.py:347](../../tests/control-export-settings.py:347):

- `journal_state()` (line 353) reads the engine's own `control.undo_depth` (`depth`, `redo_depth`) and the recorded transaction `count`.
- `no_op_records_nothing()` (line 360) sends one setter the value it already holds and requires those three numbers not to move.
- 6a (line 372) does that for all three setters, in the state step 5 leaves: `src_quality` = `sinc_best`, dither mode `off`, loudness report `off`.
- 6b (line 382) proves a real change is still exactly ONE step and ONE transaction, that `control.undo` reverses it, and that a no-op sent after that undo leaves the redo reachable (`control.redo` must answer `redone: true`; it answered `false` before the fix).

Test matrix this covers: normal path (6b's real change plus the pre-existing section 4 assertions), failure path (the typed `invalid_args` refusals in sections 4b/5 stay green), reconfiguration path (6a re-sends each setter with the value in force), exhaustion path (none exists - these commands have no queue, buffer or capacity to exhaust, and none was invented), audio-thread constraints (the handlers are control-thread only; the diff adds one comparison per handler and a record builder the control thread calls, and touches no render or process path), supported platforms (portable C++, no platform-specific API).

## Commands and exit codes (all from this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-36.r1/logs`. `<wt>` is the worktree.

| Step | Command | Result |
| --- | --- | --- |
| Gates before editing | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > logs/feature-check-baseline.log 2>&1; echo "EXIT=$?" >> logs/feature-check-baseline.log` | EXIT=0, all eight rows PASS |
| RED (test added, product code untouched) | `cd build/tests && ctest -R '^ControlExportSettings' --output-on-failure > logs/test-red-1.log 2>&1; echo "EXIT=$?" >> logs/test-red-1.log` | EXIT=8 - 2 tests ran, `ControlExportSettings` failed with the five failures quoted above |
| Build with the fix | `timeout 2700 cmake --build <wt>/build --target zene --parallel 4 > logs/build-1.log 2>&1; echo "EXIT=$?" >> logs/build-1.log` | EXIT=0; log shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsExport.cpp.o` |
| GREEN | the same `ctest -R '^ControlExportSettings'` > `logs/test-green-1.log` | EXIT=0, 2/2 passed |
| GREEN detail (same script run directly for its printed replies) | `cd build/tests && python3 <wt>/tests/control-export-settings.py <wt>/build/zene <wt>/tests/data/agent-control-fixture.mmp > logs/test-green-direct.log 2>&1` | EXIT=0; `control.redo` answers `{"redone": true}` |
| Family build | `cmake --build <wt>/build --target AudioResamplerRatioTest ExportQualityControlsTest ExportProjectDialogPresetTest ExportDitherTest AudioResamplerPoolMemoryTest MeterTapTest --parallel 4 > logs/build-4-family.log 2>&1` | EXIT=0 |
| Family, first run | `ctest -R '^(ControlExportSettings\|ControlExportSettingsCleanup\|ControlRenderOutputPublish\|ControlRenderSurround\|ControlMeterCommands\|ControlRealtimeExport\|ControlRenderSections\|ControlStemExportVerb\|AudioResamplerRatioTest\|ExportQualityControlsTest\|ExportProjectDialogPresetTest\|ExportDitherTest\|AudioResamplerPoolMemoryTest\|MeterTapTest)' --output-on-failure > logs/test-family-1.log 2>&1` | EXIT=8 - 13/14; `ControlMeterCommands` refused with "this build has no loadable `audiofileprocessor` module", a missing build artifact rather than a behaviour change |
| Fixture module | `cmake --build <wt>/build --target audiofileprocessor --parallel 4 > logs/build-5-afp.log 2>&1` | EXIT=0 |
| Family with the fix (after the complexity refactor) | the same `ctest -R '^(ControlExportSettings\|...\|MeterTapTest)'` > `logs/test-family-4.log` | EXIT=0, 14/14 passed |

### Step 4b - the test proves the bug (run against the FINAL product diff)

`fix.patch` is the whole product change against the branch's base commit `005dcb217`:

| Step | Command | Result |
| --- | --- | --- |
| Write the patch | `git diff 005dcb217 -- src/core/ControlCommandsExport.cpp > logs/fix.patch` | EXIT=0, 197 lines |
| Revert the product change | `git apply -R logs/fix.patch` | EXIT=0; the file then contains neither `attachDitherTransaction` nor `const bool changes` (checked) |
| Rebuild without it | `timeout 2700 cmake --build <wt>/build --target zene --parallel 4 > logs/build-8-reverted-base.log 2>&1; echo "EXIT=$?" >> logs/build-8-reverted-base.log` | EXIT=0; log shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsExport.cpp.o` |
| RED proof | `ctest -R '^ControlExportSettings' --output-on-failure > logs/test-red-4b-base.log 2>&1; echo "EXIT=$?" >> logs/test-red-4b-base.log` | **EXIT=8** - 1 of 2 failed, five assertions, quoted above |
| Restore the product change | `git apply logs/fix.patch` | EXIT=0; both markers present again (checked) |
| Rebuild with it | the same `cmake --build ... --target zene --parallel 4` > `logs/build-9-restored-final.log` | EXIT=0; the file was recompiled |
| GREEN proof | the same `ctest -R '^ControlExportSettings'` > `logs/test-green-4b-final.log` | **EXIT=0**, 2/2 passed |

An earlier cycle (`logs/fix2.patch`, `logs/build-2-reverted.log`, `logs/test-red-4b.log`, `logs/build-3-restored.log`, `logs/test-green-4b.log`) ran the same cycle against the first form of the fix and gave the same EXIT=8 / EXIT=0. It is superseded by the table above, which reverts the whole diff including the complexity refactor.

### Gates and completion check

| Step | Command | Result |
| --- | --- | --- |
| Gates, after the complexity refactor | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > logs/feature-check-2.log 2>&1; echo "EXIT=$?" >> logs/feature-check-2.log` | EXIT=0: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS |
| Gates, first pass (before the refactor) | the same command > `logs/feature-check-1.log` | EXIT=0 at the time; `submit_check.py` then re-ran the gates and reported `complexity FAIL - new function over target: lmms::registerExportSetDither (CCN 11)`, which is what the refactor above answers |
| Completion check, first run | the same command > `logs/submit-check-1.log` | EXIT=1 - the complexity row above; every other row PASS |
| Completion check, after the refactor and the report update | the same command > `logs/submit-check-2.log` | **EXIT=0**: commits on the branch, working tree clean, report, tests added or changed, and gates (feature_check.py) all PASS |

Files changed: `src/core/ControlCommandsExport.cpp` (product) and `tests/control-export-settings.py` (regression). `src/core/ControlCommandsExport.cpp` is already listed in `tests/fork-sources.txt:1810` and `tests/upstream-modifications.txt:5240`, and the test is already registered at `tests/CMakeLists.txt:7841`, so no registration list changed - the fork-sources gate confirms it. No control command was added, so the `ControlCommandsSnapshot` canary is untouched.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Answered by the step 4b table: `git apply -R logs/fix.patch` (EXIT=0) + rebuild (EXIT=0) -> `ctest -R '^ControlExportSettings'` **EXIT=8**; `git apply logs/fix.patch` (EXIT=0) + rebuild (EXIT=0) -> the same ctest **EXIT=0**, 2/2. Both builds recompiled `ControlCommandsExport.cpp` (shown in `build-8-reverted-base.log` and `build-9-restored-final.log`), so neither run used a stale binary.

**ASK: the test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
Every new assertion is a request/response over the control socket with no sleep, timeout or polling: `control.undo_depth` and `control.transactions` are the engine's own counters, read immediately before and after one synchronous `invoke()` (`ControlRegistry::dispatch` runs the handler and returns after it). No timestamp is compared and nothing is injected. `export.*` does not coalesce - its contract rows carry no coalesce target ([ControlReversibilityTableAction.cpp:179](../../src/core/ControlReversibilityTableAction.cpp:179), [188](../../src/core/ControlReversibilityTableAction.cpp:188)) - so `UndoCoalescer`'s `QElapsedTimer` cannot influence these steps. The file's pre-existing bounded readiness poll (`READY_TIMEOUT`) runs before any assertion and is unchanged.

**ASK: the fix is at the cause and complete: every caller and sibling checked.**
- Callers: `src/gui/ExportQualityControls.cpp:64` invokes `export.set_dither` / `export.set_src_quality` from the export dialog's combo boxes and ignores the reply, so the absent `__transaction` changes nothing for it; `src/gui/modals/ExportProjectDialog.cpp:261` only embeds that widget. `ExportQualityControlsTest` and `ExportProjectDialogPresetTest` both passed in `logs/test-family-4.log`.
- The wider type the value flows into: `ExportRenderSettings` is read by `AudioResampler`, `Sample::play` and `ProjectRenderer::publishRenderSelection`. The fix never skips a write a caller asked for - only a store of the value already there, which those readers already saw. `AudioResamplerRatioTest` (which asserts `export.set_src_quality` reaches `Sample::play`) passed.
- The `Busy` refusal of `export.set_src_quality` is kept for every real change; a no-op cannot reach it, because `setSrcQuality()` returns true for an equal value ([ExportRenderSettings.cpp:132](../../src/core/ExportRenderSettings.cpp:132)).
- Siblings in the file I changed: `export.get_settings` is read-only (`mutating = false`) and records nothing. `export.preset_add/apply/list/remove` live in `ControlCommandsExportPresets.cpp` and write a different value - `ControlExportPreset` carries sample rate, bit depth, stereo mode, format and channels only ([ControlExportPresetSupport.h:76](../../include/ControlExportPresetSupport.h:76)) - so no preset path writes the dither, SRC-quality or loudness value.

**ASK: no collateral damage: old projects and saved data still load as before; no limit or check added that hits other callers.**
No serialisation code is touched: `ExportRenderSettings` is process-wide state that no project file stores (it appears in `ProjectRenderer`, `AudioEngine`, `AudioResampler`, `AudioFileProcessor` and this command file, never in a save/load path), so no document reads or writes differently. The only behaviour that changes is that a call which changes nothing no longer pushes a journal step; a real change still leaves exactly one step and one transaction (6b asserts both counts, and section 4's older assertions still pass). No limit or range was added anywhere.

**ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code that shows it.** Not applicable - the verdict is FIXED, and the RED runs above are the evidence that the defect was present on this branch.

**ASK: sibling commands in the command files you changed - confirm each is consistent.**
`export.get_settings`: read-only, records nothing - consistent, unchanged. `export.set_dither`, `export.set_src_quality`, `export.set_loudness_report`: all three fixed the same way, through the same guard and the same record-builder shape. `export.preset_add`, `export.preset_apply`, `export.preset_list`, `export.preset_remove`: different file, different value (see above) - unaffected. `control.undo`, `control.undo_depth` and `control.transactions` were my instruments and were not changed.

**ASK: the gates pass after the fix.**
`logs/feature-check-2.log`: EXIT=0, all eight rows PASS, including complexity ("no new item in your files") and file-length. `python3 -m lizard src/core/ControlCommandsExport.cpp` reports `registerExportSetDither` at CCN 10 (target 10), `registerExportSetSrcQuality` 6, `registerExportSetLoudnessReport` 2, and the three new record builders 2 each.

## Other findings (not fixed here)

- `settings.set` (`src/core/ControlCommandsSettings.cpp:209`) records its undo step unconditionally, the same shape as the three setters fixed here. It is a different command group, is not named by this finding, and deciding whether writing a config key back verbatim is a no-op is a separate call.
- `ControlMeterCommands` cannot run in a build tree that has not built the `audiofileprocessor` module; it refuses with a clear message instead of failing silently. Building the module fixed it here (`logs/build-5-afp.log`, then `logs/test-family-4.log`).
