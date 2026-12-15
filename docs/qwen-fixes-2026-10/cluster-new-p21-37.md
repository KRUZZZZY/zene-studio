FIXED

# Cluster new-p21-37 — chain.clean marked the project modified when it removed nothing

## Verdict: REAL (the modified flag); the "records an undo step" clause is already handled by the dispatcher

Finding: `chain.clean` records an undo step even when nothing is removed, `src/core/ControlCommandsMixerTools.cpp:512` (historical line), confidence low.
Current code: `clean()` at `src/core/ControlCommandsMixerTools.cpp:479-496`. It collected the bypassed devices, then called
`Engine::getSong()->setModified();` unconditionally (was `:492`). With no bypassed device the removal loop removes nothing, but the
project was still marked modified: a saved project reported unsaved changes over a call that changed not one device.

The finding makes two claims; they have different verdicts on this branch:

- "records an undo step": **not true here**. `removeDevicesRecorded` (`src/core/ControlDeviceMoves.cpp:132-166`) pushes one
  `addStructuralUndoStep` per device it actually takes out, inside the loop; an empty list runs the loop zero times, so no step is
  pushed. The dispatcher then classifies the call as changed-nothing (`src/core/ControlRegistry.cpp:322-333` `changedNothing`,
  `:379-382` `recordsItsOwnStep`) and writes no transaction record. The new tests assert `journal->undoDepth()` across the call, and
  those assertions passed in the RED run (test log `test-1-red.log`, lines `:352` and `:377` of
  `tests/src/core/DeviceMovesUndoTest.cpp`).
- "the project is marked modified even when bypassed is empty": **real**, and that is what the new tests pin (RED: both fail at the
  post-call `!isModified()` assertion).

The sibling removal command was fixed the same way before: `mixer.console_apply` (`src/core/ControlCommandsDeviceTools.cpp:288`,
cluster 4760) guards its `setModified()` on `removed > 0`.

## Fix

`src/core/ControlCommandsMixerTools.cpp:491-495`:

```cpp
const int removed = removeDevicesRecorded(chainFinder(args), bypassed);
// Nothing removed (nothing bypassed, or the journal refused every step) is no edit: marking the project
// modified then dirties a saved file over a call that changed not one device (new-p21-37, as mixer.console_apply).
if (removed > 0) { Engine::getSong()->setModified(); }
return ControlResult::success({{QStringLiteral("removed"), removed}});
```

- The reply (`{"removed": n}`), the `Refused` branch for an oversized device state (`:487-490`), and every removal path are unchanged.
- It also covers the journal-refusal path: when `removeDevicesRecorded` cannot record a step it returns 0 and the devices stay
  (`ControlDeviceMoves.cpp:147-157`, new-p22-93), so `chain.clean` no longer dirties the project over a removal that did not happen.
- `chain.clean` stays `RC::TrueInverse` (`src/core/ControlReversibilityTableDevices.cpp:294`): it leaves one structural step per
  removed device, merged into one undo step by the dispatcher. No command added, no schema change.

## Test matrix (step 3)

| Path | Test | Result |
|---|---|---|
| normal: bypassed devices removed, one undo step, devices restored | `DeviceCopyTest::aChainIsBypassedAndCleaned` (existing) | PASS (family run) |
| normal: nothing bypassed, empty chain | new `DeviceMovesUndoTest::cleaningAnEmptyChainLeavesTheProjectClean` | RED without the fix, green with it |
| normal: nothing bypassed, one enabled device in the chain (device kept) | new `DeviceMovesUndoTest::cleaningAChainWithNoBypassedDeviceLeavesTheProjectClean` | RED without the fix, green with it |
| failure: a bypassed device's state over the snapshot limit | unchanged `devicesRecordable` refusal, `ControlCommandsMixerTools.cpp:487-490` | no change |
| exhaustion: journal not journalling, so no removal is recorded | existing `DeviceMovesUndoTest::removeDevicesRecordedKeepsDevicesWhenTheJournalRefusesTheStep` | PASS (family run) |
| reconfiguration: `chain` n names a rack's parallel chain | `resolveChainTarget`/`resolveDeviceChain` unchanged; the removal helper finds the chain again per run | no change |
| audio thread | a control command on the UI/control thread; no audio-path code touched, nothing allocated or locked | n/a |
| supported platforms | no platform-specific code, no new API, no Qt-6-only call | n/a |

The new tests need no plugin module and no fixture plugin: they use `project.new` for a clean document and the file's own
`LoadUndoEffect` (`tests/src/core/DeviceMovesUndoTest.cpp:86-98`) for the device. No `QSKIP`/`QEXPECT_FAIL` anywhere.

## Commands and results (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-37.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build (new tests, fix absent) | `cmake --build build --target zene DeviceMovesUndoTest -j4` (build-1.log) | 0 |
| RED test | `cd build/tests && ctest -R '^DeviceMovesUndoTest$' --output-on-failure` (test-1-red.log) | 8: 13 passed, 2 failed — `cleaningAnEmptyChainLeavesTheProjectClean` `:353` and `cleaningAChainWithNoBypassedDeviceLeavesTheProjectClean` `:378` (`'!Engine::getSong()->isModified()' returned FALSE`) |
| GREEN build (fix in) | same build (build-2-green.log) — `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControlCommandsMixerTools.cpp.o` | 0 |
| GREEN test | same ctest (test-2-green.log) | 0 |
| family build | `cmake --build build --target zene DeviceCopyTest MixerToolsTest UndoHonestyTest UndoHonestyStateTest DeviceToolsTest -j4` (build-3-family.log) | 0 |
| family tests | `cd build/tests && ctest -R '^(DeviceMovesUndoTest\|DeviceCopyTest\|MixerToolsTest\|UndoHonestyTest\|UndoHonestyStateTest\|DeviceToolsTest)$' --output-on-failure` (test-3-family.log) | 0 (6/6) |
| 4b patch | `git diff -- src/core/ControlCommandsMixerTools.cpp > logs/fix.patch` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | 0 |
| 4b mutant build | `cmake --build build --target zene DeviceMovesUndoTest -j4` (build-4-nofix.log) | 0 |
| 4b mutant test | `cd build/tests && ctest -R '^DeviceMovesUndoTest$' --output-on-failure` (test-4-red-nofix.log) | 8: both new tests FAIL at `:353` and `:378` again |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b green again build | `cmake --build build --target zene DeviceMovesUndoTest -j4` (build-5-reapplied.log) | 0 |
| 4b green again test | `cd build/tests && ctest -R '^DeviceMovesUndoTest$' --output-on-failure` (test-5-green-reapplied.log) | 0 (100% passed out of 1) |
| gates (step 5) | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-1.log) | 0 |
| gates again on the committed tree | the same command (gates-2-final.log, "3 changed files", every row PASS) | 0 |
| completion check (step 8) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-37` (submit-3-final.log, "RESULT: PASS - submit", no FAIL) | 0 |

Gate table (gates-1.log):

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** 4b ran exactly as the procedure states: `git diff -- src/core/ControlCommandsMixerTools.cpp > logs/fix.patch` EXIT=0, `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R '^DeviceMovesUndoTest$'` EXIT=8 with both new tests failing (`'!Engine::getSong()->isModified()' returned FALSE`, `:353`, `:378`, test-4-red-nofix.log); `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, same ctest EXIT=0 (test-5-green-reapplied.log). The first RED run, before the fix was written, gave the same EXIT=8 and the same two failures (test-1-red.log).
- **The test is deterministic: no wall-clock timing, sleeps or races.** No timer, sleep, thread or clock is used. The seam is the document's own state: `project.new` (via the registry) yields an unmodified project, the chain is addressed by channel id, and the call's effect is read from `Song::isModified()` and `ProjectJournal::undoDepth()` before and after. The device is the file's `LoadUndoEffect`, created and appended directly, so no plugin discovery or scan affects it.
- **The fix is at the cause and complete: every caller and sibling checked.** Callers of `chain.clean`: the registry (agent/socket/Lua) and the GUI menu `src/gui/shell/ShellCommandMenus.cpp:461`; both reach the same handler, and the handler is where the flag is set, so both are fixed at once. Every place that dirties the project after a device removal was compared: `removeConsoles` (`ControlCommandsDeviceTools.cpp:288`) uses the identical `removed > 0` rule (cluster 4760), so the two removal commands now answer the same way. `removeDevicesRecorded`'s other callers did not change: `chain.copy` with replace (`ControlCommandsDeviceCopy.cpp:224`, no `setModified` of its own) and `rack.wrap` (`ControlCommandsRackWrap.cpp:171`). `kill`/`remove` paths that delete devices go through their own commands and their own `setModified` calls, untouched. Sibling set from the commands snapshot (chain.*, meter.*, routing.*, vca.*): `chain.apply`, `chain.bypass_all`, `chain.copy`, `chain.get_state`, `chain.list`, `chain.receive`, `chain.remove`, `chain.rename`, `chain.save`, `meter.arm`, `meter.get_state`, `meter.input`, `meter.inputs`, `meter.measure_file`, `meter.set_peak_watch`, `meter.set_reference`, `meter.speak`, `routing.get_state`, `routing.matrix`, `routing.usage`, `vca.assign`, `vca.color_members`, `vca.create`, `vca.edit_fade`, `vca.edit_move`, `vca.edit_slip`, `vca.edit_split`, `vca.edit_trim`, `vca.get_state`, `vca.list`, `vca.remove`, `vca.rename`, `vca.set_gain`, `vca.set_links`, `vca.set_mute`, `vca.set_parent`, `vca.set_phase_lock`, `vca.set_solo`, `vca.track_add`, `vca.track_remove`, `vca.unassign` — `chain.copy` is the only one of them that shares `removeDevicesRecorded` (examined above: it has no
`setModified` of its own and every copy it makes is a real change); none of the others calls `clean()` or `removeDevicesRecorded`, none
shares the guarded line, and none reads the flag `chain.clean` writes, so the fix changes nothing for them. `chain.bypass_all` (`:463-477`) has the analogous no-op shape of its own (see Other findings) and was deliberately left alone: the finding names `chain.clean` only, and changing `bypass_all` would alter a command outside this bug.
- **No collateral damage: old projects and saved data still load as before; no limit or check added.** No file format, loader or model code is touched; the only product change is when the modified flag is set. No new limit or refusal was introduced — `devicesRecordable` and the `Refused` reply are untouched, and the reply object of `chain.clean` is byte-for-byte the same (`{"removed": n}`). A call that removes devices still marks the project modified (existing test `DeviceCopyTest::aChainIsBypassedAndCleaned`, plus the family run). Old projects are unaffected because the flag is a session state, never saved.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** The verdict is REAL, so this does not apply; the part of the finding that is not real (the undo step) is evidenced above by `src/core/ControlDeviceMoves.cpp:132-166` plus `src/core/ControlRegistry.cpp:322-333` and by the undo-depth assertions that already passed in the RED run.
- **Realtime.** `chain.clean` is a registry command on the control/UI thread; the diff adds no allocation, lock, wait, signal or I/O to any audio-path function (the changed line only calls `Song::setModified()` conditionally). No header changed, so no target needed rebuilding beyond `zene` and the tests above.
- **Registration.** Both changed files are already listed in `tests/fork-sources.txt` (`:1866` `src/core/ControlCommandsMixerTools.cpp`, `:2908` `tests/src/core/DeviceMovesUndoTest.cpp`); no new file was added, so no list file changed and its trailing newline is untouched. `fork-sources` and `all-sources-reproduce` gates PASS.
- **Completion check (step 8).** `submit_check.py <worktree> new-p21-37` printed `RESULT: PASS - submit`, EXIT=0, with no FAIL row (submit-3-final.log) and the gate row PASS; every ASK item above is answered here with the log names and exit codes. The proof manifest is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-37.r1/logs/proof.json` (unit, worktree, the commit that holds the product code, the two regression tests with `red_exit` 8 / `green_exit` 0, and the fixed line).

## Other findings

- `chain.bypass_all` (`src/core/ControlCommandsMixerTools.cpp:463-477`) records an undo step (`addUndoStep`, `:474`) and calls
  `setModified()` (`:475`) unconditionally, so bypassing an already-bypassed chain (or switching an already-on chain on) costs an undo
  step that changes nothing and dirties the project. Same class of defect as this cluster; a different command, so not changed here.
- `chain.copy` with `replace: true` on a destination that has no devices calls `removeDevicesRecorded` with an empty list and then
  copies — the copy is a real change, so that path is fine; it has no `setModified` of its own.
