FIXED

new-p9-36: FIXED

## What the finding was, and what the code did

`export.set_dither`, `export.set_src_quality` and `export.set_loudness_report` recorded an undo step and emitted a reversible `__transaction` payload on every call, whether or not the request changed anything. The finding's line (`ControlCommandsExport.cpp:173` when it was filed) is the dither handler's `control::addUndoStep(...)`; the two setter siblings below it had the same shape.

The premise held, and the damage is larger than "the stack advances": `ProjectJournal::addJournalAction()` clears the redo stack on every step it pushes ([ProjectJournal.cpp:319](../../src/core/ProjectJournal.cpp:319)), so a no-op set also threw away a redo the user had not used yet.

Before the fix, in this session's RED run:

```
- export.set_src_quality moved the journal for a value it already held: (depth, redo_depth, transactions) (1, 0, 4) -> (2, 0, 5)
- export.set_dither moved the journal for a value it already held: (depth, redo_depth, transactions) (2, 0, 5) -> (3, 0, 6)
- export.set_loudness_report moved the journal for a value it already held: (depth, redo_depth, transactions) (3, 0, 6) -> (4, 0, 7)
- export.set_loudness_report moved the journal for a value it already held: (depth, redo_depth, transactions) (4, 1, 8) -> (5, 0, 9)
- the redo a no-op must not drop is gone: {'can_redo': False, 'can_undo': True, 'redone': False}
```

The last two lines are the redo loss: the no-op sent after an undo took `redo_depth` from 1 to 0, and the `control.redo` after it answered `redone: false`.

## The fix

Each setter now compares the requested value with the one in force and, when they are equal, skips the setter, the undo step and the transaction payload - the rule `meter.arm` already applies to a repeated arm ([ControlCommandsMeter.cpp:195](../../src/core/ControlCommandsMeter.cpp:195)). The reply payload is unchanged in shape and still reports `previous` (equal to the value in force); only the private `__transaction` key is absent, which is exactly what `ControlRegistry::changedNothing()` reads to record no transaction for a call that changed nothing ([ControlRegistry.cpp:322](../../src/core/ControlRegistry.cpp:322)).

- `export.set_dither`: `const bool changes = requested != previous;` at [ControlCommandsExport.cpp:179](../../src/core/ControlCommandsExport.cpp:179), step + setter guarded at 180, transaction guarded at 192.
- `export.set_src_quality`: `const bool changes = parsed != previous;` at [ControlCommandsExport.cpp:259](../../src/core/ControlCommandsExport.cpp:259); the `Busy` refusal of a converter that cannot be created is still reported for a real change (`changes && !setSrcQuality(parsed)`), and the step/transaction are guarded at 266/276.
- `export.set_loudness_report`: `const bool changes = requested != previous;` at [ControlCommandsExport.cpp:336](../../src/core/ControlCommandsExport.cpp:336), step + setter guarded at 337, transaction guarded at 348.

`ExportRenderSettings::setSrcQuality()` was already idempotent ([ExportRenderSettings.cpp:132](../../src/core/ExportRenderSettings.cpp:132)); the defect was entirely the command handler's unconditional bookkeeping, so the setters themselves are unchanged.

## The regression test

`tests/control-export-settings.py` - the existing registered ctest for this command group (`ControlExportSettings`, registered at [tests/CMakeLists.txt:7841](../../tests/CMakeLists.txt:7841)) - gains section 6 at [tests/control-export-settings.py:347](../../tests/control-export-settings.py:347):

- `journal_state()` reads the engine's own `control.undo_depth` (`depth`, `redo_depth`) and the recorded transaction `count`.
- `no_op_records_nothing()` (line 360) sends one setter the value it already holds and requires those three numbers not to move.
- 6a (line 372) does that for all three setters in the state step 5 leaves: `src_quality` = `sinc_best`, dither mode `off`, loudness report `off`.
- 6b (line 382) proves a real change is still exactly ONE step and ONE transaction, that `control.undo` reverses it, and that a no-op sent after that undo leaves the redo reachable (`control.redo` must answer `redone: true`).

The test matrix this covers: normal path (6b's real change + the pre-existing section 4 assertions), failure path (the typed `invalid_args` refusals in sections 4b/5 stay green), reconfiguration path (6a: the same command re-sent with the value in force), exhaustion path (none exists here - these three commands have no queue, buffer or capacity to exhaust; nothing was invented for it), audio-thread constraints (the handlers are control-thread only; the diff adds one comparison and two branches to each handler and nothing to any render or process path), platform (no platform-specific API; the change is portable C++ and the socket test is POSIX-only in the same way it already was).

## Commands and exit codes (all from this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-36.r1/logs`.

| Step | Command | Result |
| --- | --- | --- |
| Gates before editing | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-baseline.log 2>&1; echo "EXIT=$?" >> logs/feature-check-baseline.log` | EXIT=0, all eight rows PASS |
| RED (test added, product code untouched) | `cd build/tests && ctest -R '^ControlExportSettings' --output-on-failure > logs/test-red-1.log 2>&1; echo "EXIT=$?" >> logs/test-red-1.log` | EXIT=8 - 2 tests ran, `ControlExportSettings` failed with the five failures quoted above |
| Build with the fix | `timeout 2700 cmake --build <worktree>/build --target zene --parallel 4 > logs/build-1.log 2>&1; echo "EXIT=$?" >> logs/build-1.log` | EXIT=0; the log shows `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsExport.cpp.o` |
| GREEN | the same `ctest -R '^ControlExportSettings'` > `logs/test-green-1.log` | EXIT=0, 2/2 passed |
| GREEN detail (same script, run directly for its printed replies) | `cd build/tests && python3 <worktree>/tests/control-export-settings.py <worktree>/build/zene <worktree>/tests/data/agent-control-fixture.mmp > logs/test-green-direct.log 2>&1` | EXIT=0; `control.redo` now answers `{"redone": true}` |
| 4b revert | `git diff -- src/core/ControlCommandsExport.cpp > logs/fix.patch` | EXIT=0 |
| 4b revert | `git apply -R logs/fix.patch` | EXIT=0 |
| 4b rebuild without the fix | `timeout 2700 cmake --build <worktree>/build --target zene --parallel 4 > logs/build-2-reverted.log 2>&1; echo "EXIT=$?" >> logs/build-2-reverted.log` | EXIT=0 |
| 4b RED proof | the same `ctest -R '^ControlExportSettings'` > `logs/test-red-4b.log` | EXIT=8 - the same five failures, `ControlExportSettings` failed |
| 4b restore | `git apply logs/fix.patch` | EXIT=0 |
| 4b rebuild with the fix | the same `cmake --build ... --target zene --parallel 4` > `logs/build-3-restored.log` | EXIT=0 |
| 4b GREEN proof | the same `ctest -R '^ControlExportSettings'` > `logs/test-green-4b.log` | EXIT=0, 2/2 passed |
| Family build | `cmake --build <worktree>/build --target AudioResamplerRatioTest ExportQualityControlsTest ExportProjectDialogPresetTest ExportDitherTest AudioResamplerPoolMemoryTest MeterTapTest --parallel 4 > logs/build-4-family.log 2>&1` | EXIT=0 |
| Family, first run | `ctest -R '^(ControlExportSettings\|ControlExportSettingsCleanup\|ControlRenderOutputPublish\|ControlRenderSurround\|ControlMeterCommands\|ControlRealtimeExport\|ControlRenderSections\|ControlStemExportVerb\|AudioResamplerRatioTest\|ExportQualityControlsTest\|ExportProjectDialogPresetTest\|ExportDitherTest\|AudioResamplerPoolMemoryTest\|MeterTapTest)' --output-on-failure > logs/test-family-1.log 2>&1` | EXIT=8 - 13/14; `ControlMeterCommands` refused with "this build has no loadable `audiofileprocessor` module", a missing build artifact, not a behaviour change |
| Fixture module | `cmake --build <worktree>/build --target audiofileprocessor --parallel 4 > logs/build-5-afp.log 2>&1` | EXIT=0 |
| Family, after the fixture existed | the same `ctest -R '(ControlExportSettings\|...\|MeterTapTest)'` > `logs/test-family-3.log` | EXIT=0, 14/14 passed |
| Gates with the fix | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-1.log 2>&1; echo "EXIT=$?" >> logs/feature-check-1.log` | EXIT=0, all eight rows PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

Files changed: `src/core/ControlCommandsExport.cpp` (product) and `tests/control-export-settings.py` (regression). `src/core/ControlCommandsExport.cpp` is already listed in `tests/fork-sources.txt:1810` and `tests/upstream-modifications.txt:5240`, and the test is already registered at `tests/CMakeLists.txt:7841`, so no registration list changed; the fork-sources gate confirms it. No control command was added, so the `ControlCommandsSnapshot` canary is untouched.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Answered by the 4b rows above: revert + rebuild -> `EXIT=8` (`ControlExportSettings` failed with the five quoted assertions); restore + rebuild -> `EXIT=0`, 2/2. Both builds were `EXIT=0`, and the logs show the same test binary (`build/zene`) being driven by the same script.

**ASK: the test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
Every new assertion is a request/response over the control socket with no sleep, no timeout and no polling: `control.undo_depth` and `control.transactions` are the engine's own counters, read immediately before and after one synchronous `invoke()` of the command (`ControlRegistry::dispatch` runs the handler on the UI thread and returns after it). Nothing in the new code compares timestamps. `export.*` does not coalesce - its contract rows ([ControlReversibilityTableAction.cpp:179](../../src/core/ControlReversibilityTableAction.cpp:179) and [188](../../src/core/ControlReversibilityTableAction.cpp:188)) carry no coalesce target - so `UndoCoalescer`'s `QElapsedTimer` cannot affect these steps. The file's pre-existing readiness polling (`READY_TIMEOUT`, bounded, before any assertion) is unchanged and is not part of the new checks.

**ASK: the fix is at the cause and complete: every caller and sibling checked.**
- Callers of the three commands: `src/gui/ExportQualityControls.cpp:73-90` (the export dialog's Dither and Resampling combo boxes) invokes and ignores the reply, so the absent `__transaction` changes nothing for it; `src/gui/modals/ExportProjectDialog.cpp:261` only embeds that widget. `ExportQualityControlsTest` and `ExportProjectDialogPresetTest` both passed in `logs/test-family-3.log`.
- The other path into the same values: `ExportRenderSettings` is read by `AudioResampler`, `Sample::play` and `ProjectRenderer::publishRenderSelection`; the fix never skips a write that a caller asked for - it skips only a write of the value already stored, which those readers already see.
- The `Busy` refusal of `export.set_src_quality` (a converter that cannot be created) is kept for every real change; a no-op cannot reach it because `setSrcQuality()` returns true for an equal value.
- Siblings in the file I changed: `export.get_settings` is read-only (`mutating = false`) and records nothing. `export.preset_add/apply/list/remove` live in `ControlCommandsExportPresets.cpp` and write a different value - `ControlExportPreset` carries sample rate, bit depth, stereo mode, format and channels only ([ControlExportPresetSupport.h:76](../../include/ControlExportPresetSupport.h:76)), so no preset path writes the dither, SRC-quality or loudness values and none of them is affected.
- `settings.set` has the same unconditional-step shape ([ControlCommandsSettings.cpp:209](../../src/core/ControlCommandsSettings.cpp:209)) but is a different command group, is not named by this finding, and is reported under Other findings rather than changed here.

**ASK: no collateral damage: old projects and saved data still load as before; no limit or check added that hits other callers.**
No serialisation code is touched: `ExportRenderSettings` is process-wide state that no project file stores (it appears in `ProjectRenderer`, `AudioEngine`, `AudioResampler`, `AudioFileProcessor` and this command file, and in no save/load path), so no saved document reads or writes differently. The only behaviour that changed is that a call which changes nothing no longer pushes a journal step: the depth and the recorded transaction set for identical calls are the only observable difference, and any real change still produces exactly one step and one transaction (6b asserts the counts, and section 4's existing assertions still pass). No limit or range was added anywhere.

**ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code that shows it.** Not applicable - the verdict is FIXED, and the RED run above is the evidence that the defect was present on this branch.

**ASK: sibling commands in the command files you changed - confirm each is consistent.**
`export.get_settings`: read-only, records nothing - consistent, unchanged. `export.set_dither`, `export.set_src_quality`, `export.set_loudness_report`: all three fixed the same way. `export.preset_add`, `export.preset_apply`, `export.preset_list`, `export.preset_remove`: different file, different value (see above) - unaffected. `control.undo` / `control.undo_depth` / `control.transactions` are my measuring instruments and were not changed.

## Other findings (not fixed here)

- `settings.set` (`src/core/ControlCommandsSettings.cpp:209`) records its undo step unconditionally, the same shape as the three setters fixed here. It is a different command group, not named by this finding, and calling it a bug needs its own decision (a config key that is written back verbatim may still be a deliberate step).
- `ControlMeterCommands` cannot run in a build tree that has not built the `audiofileprocessor` module; it refuses with a clear message rather than failing silently. Building the module fixed it here (`logs/build-5-afp.log`, then `logs/test-family-3.log`).
