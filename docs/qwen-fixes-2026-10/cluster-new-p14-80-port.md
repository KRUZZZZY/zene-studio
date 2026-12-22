FIXED

# Cluster new-p14-80-port: undoing an effect load loses the chain's prior enabled state

## Verdict

FIXED. `control::journalEffectLoad()` recorded the inverse of an effect load without the chain's own on/off switch, so its undo removed the device and let `EffectChain::removeEffect` switch the chain off; a load onto a switched-off chain left it switched on after the undo. The recorder now takes the value the switch had **before** the append, and its undo puts it back without journalling (new parameter `chainWasEnabled`).

This is the port of commit `a2ff19e7bc` (`cluster new-p14-80`), which exists in this repository's history but is not an ancestor of this branch (checked with `git merge-base --is-ancestor a2ff19e7bc HEAD`, exit 1). The product change is applied by hand here because the branch's `ControlStructuralSupport.cpp` had since gained the `JournalPause` lines from the sibling gui-1203 fix, and `tests/CMakeLists.txt` / `tests/fork-sources.txt` / `tests/upstream-modifications.txt` had moved; a straight `git apply` of that patch does not apply cleanly. The adaptation is the same change: the undo closure keeps the existing `JournalPause` and adds the switch restore.

## Evidence that the finding is real (this branch, before the fix)

- `src/core/EffectChain.cpp:293` - `EffectChain::appendEffect()` ends with `m_enabledModel.setValue(true)`: loading a device switches the chain on.
- `src/core/EffectChain.cpp:339-341` - `EffectChain::removeEffect()` ends with `if (m_effects.empty()) { m_enabledModel.setValue(false); }`: taking the LAST device off switches it off.
- `src/core/ControlStructuralSupport.cpp:779` (before the fix) - `journalEffectLoad(EffectChain*, Effect*, const ControlDeviceEntry&, int)`; its undo closure only called `removeRecordedEffect()`, and its redo only re-appended; no captured switch.
- The sibling that already did it right: `journalRemovalDocument()` captures `chain->isEnabled()` before the removal (`src/core/ControlStructuralSupport.cpp:745`) and its undo restores it through `setEnabledUnjournalled()` (`src/core/ControlStructuralSupport.cpp:767`). `EffectChain::setEnabledUnjournalled()` is declared at `include/EffectChain.h:67`.
- Callers of `journalEffectLoad()`, all of which append before recording: `src/core/ControlCommandsPlugin.cpp:176` (`plugin.load`), `src/core/ControlCommandsTrackPresets.cpp:136` (`plugin.replace`), `src/core/ScriptDawEdit.cpp:239` (a script's `chain():loadEffect()`).

## The fix

The value cannot be inferred after the append: `appendEffect()` always leaves the switch ON, so "ON before an empty chain" and "OFF before an empty chain" look identical afterwards. Each caller therefore captures the flag **before** `controlInstantiateDevice()` (which appends) and hands it to the recorder:

| file | capture | call |
| --- | --- | --- |
| `src/core/ControlCommandsPlugin.cpp` | `:167` | `:179` |
| `src/core/ControlCommandsTrackPresets.cpp` | `:134` | `:139` |
| `src/core/ScriptDawEdit.cpp` | `:232` | `:242` |

`journalEffectLoad()` now records that value and, in one `JournalPause` scope, removes the device and calls `setEnabledUnjournalled(chainWasEnabled)`; its redo runs under the same pause, because re-appending switches the chain on and must not push a checkpoint of its own. One recorded load stays ONE undo step.

## Test matrix

| path | case | where |
| --- | --- | --- |
| normal | empty chain switched ON, `plugin.load`, undo: still ON, and the undo pushed no checkpoint | `EffectLoadSwitchUndoTest::anEffectLoadUndoRestoresAnEnabledChainsSwitch` |
| normal | redo after that undo: device back and chain ON (the append the redo replays) | same case |
| opposite direction | chain switched OFF with a device, `plugin.load`, undo: device gone, chain still OFF | `EffectLoadSwitchUndoTest::anEffectLoadUndoLeavesASwitchedOffChainOff` |
| reconfiguration / sibling command | `plugin.replace` on a chain switched OFF: one undo puts the old device back and the chain OFF | `EffectLoadSwitchUndoTest::anEffectReplaceUndoRestoresASwitchedOffChain` |
| failure | a load the engine refuses records no step (the existing failure path is unchanged; redo failure stays covered by `UndoHonestyTest::redoReportsLoadedEffectItCannotInstantiate`, green in `test-04-family.log`) | `tests/src/core/UndoHonestyTest.cpp` |
| exhaustion | the journal is cleared before each case, so the recorded load is the only step; every case asserts `undoDepth() == 0` after the undo (the undo's own switch write would leave 1) | all three cases |
| audio thread | none of the changed code runs per period: the three commands and the two journal closures are UI/control-thread; `appendEffect`/`removeEffect` already take the engine's change guard (unchanged); no allocation, lock, wait or log was added to a render path | by construction |
| platforms | no Qt-6-only API (QJsonArray::at, QJsonObject), no POSIX-only path in the test; the header change rebuilt `zene` and every test target that includes it | `build-04-green-family.log` |

The three cases live in `tests/src/core/EffectLoadSwitchUndoTest.cpp` (138 code lines) because `tests/src/core/UndoHonestyTest.cpp` is at the file-length ratchet (500 code lines at this branch's base). That file's only change is the extra argument on its existing direct `journalEffectLoad()` call; the same adaptation was made at the other direct test call site, `tests/src/core/DeviceMovesUndoTest.cpp:143`.

## Commands, logs and exit codes

Log folder `L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-80-port.r2/logs`, worktree `W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-80-port`.

| command | log | exit |
| --- | --- | --- |
| `cd $W && cmake --build build --target cmake_check_build_system` | `build-01-configure.log` | 0 |
| `cd $W && cmake --build build --target EffectLoadSwitchUndoTest DeviceMovesUndoTest UndoHonestyTest -j4` | `build-02-green.log` | 0 |
| `cd $W/build/tests && ctest -R '^EffectLoadSwitchUndoTest$' --output-on-failure` | `test-02-green.log` | 0 |
| `cd $W && git diff -- include/ControlStructuralSupport.h src/core/ControlStructuralSupport.cpp src/core/ControlCommandsPlugin.cpp src/core/ControlCommandsTrackPresets.cpp src/core/ScriptDawEdit.cpp > $L/fix.patch` | `-` | 0 |
| `cd $W && git apply -R $L/fix.patch` | `-` (`REVERSE_EXIT=0`) | 0 |
| `cd $W && cmake --build build --target EffectLoadSwitchUndoTest -j4` | `build-03-red.log` | 0 |
| `cd $W/build/tests && ctest -R '^EffectLoadSwitchUndoTest$' --output-on-failure` | `test-03-red.log` | **8** (2 failed, 3 passed: `anEffectLoadUndoRestoresAnEnabledChainsSwitch` and `anEffectReplaceUndoRestoresASwitchedOffChain`) |
| `cd $W && git apply $L/fix.patch` | `-` (`APPLY_EXIT=0`) | 0 |
| `cd $W && cmake --build build --target zene EffectLoadSwitchUndoTest UndoHonestyTest UndoHonestyStateTest DeviceMovesUndoTest ScriptDawRemovalUndoTest ScriptDawBindingTest ScriptDawModelRegistrationTest -j4` | `build-04-green-family.log` | 0 |
| `cd $W/build/tests && ctest -R '^(EffectLoadSwitchUndoTest\|UndoHonestyTest\|UndoHonestyStateTest\|DeviceMovesUndoTest\|ScriptDawRemovalUndoTest\|ScriptDawBindingTest\|ScriptDawModelRegistrationTest)$' --output-on-failure` | `test-04-family.log` | 0 (7/7) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` | `gate-01.log` | 1 - `FAIL fork-sources`, `FAIL all-sources-reproduce` (new test file not yet tracked by git, and this report not yet written; both fixed by staging + this report) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $W` (after staging) | `gate-02.log` | 0 (`RESULT: PASS`, all eight rows) |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $W new-p14-80-port` | `submit-01.log` | 0 (`RESULT: PASS - submit`; the five `?` items are answered in Self-check below) |

`fix.patch` is the diff of the five product files (not the tests): `include/ControlStructuralSupport.h`, `src/core/ControlStructuralSupport.cpp`, `src/core/ControlCommandsPlugin.cpp`, `src/core/ControlCommandsTrackPresets.cpp`, `src/core/ScriptDawEdit.cpp`.

### Why this red run needed no test-side adapter

The new test file drives `plugin.load` / `plugin.replace` only, so it compiles against both the old and the new recorder signature and its red run is a genuine failing test (`test-03-red.log`, exit 8), not a build error. The two direct test call sites adapted to the new signature (`UndoHonestyTest.cpp`, `DeviceMovesUndoTest.cpp`) are not built in the red run.

## Registration

- New test source `tests/src/core/EffectLoadSwitchUndoTest.cpp`: `tests/CMakeLists.txt` (in `LMMS_TESTS`, in the plugin-module group that sets `LMMS_TEST_PLUGIN_DIR`, plus `add_dependencies(... amplifier bassbooster)`), `tests/fork-sources.txt` and `tests/all-sources.txt` (one inserted line in LC_ALL=C sorted position among the data lines).
- The two product files changed are already registered (fork-sources and the divergence ledger); the ledger gains a new-p14-80 entry for `include/ControlStructuralSupport.h`, `src/core/ControlStructuralSupport.cpp` and `tests/CMakeLists.txt`.
- No new control command, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted with `git apply -R $L/fix.patch` (exit 0), rebuilt (`build-03-red.log`, exit 0), ran `ctest -R '^EffectLoadSwitchUndoTest$'` from `build/tests`: exit **8**, with `FAIL! anEffectLoadUndoRestoresAnEnabledChainsSwitch 'chain.isEnabled()' returned FALSE` and `FAIL! anEffectReplaceUndoRestoresASwitchedOffChain '!chain.isEnabled()' returned FALSE` (`test-03-red.log`). Restored with `git apply $L/fix.patch` (exit 0), rebuilt (`build-04-green-family.log`, exit 0), same family ctest: exit **0** (`test-04-family.log`, 7/7).
2. **The test is deterministic.** No sleeps, timers or wall-clock values anywhere: each case clears the journal (`ProjectJournal::clearJournal()`), drives the registered command through `ControlRegistry::instance()->invoke()`, reads the engine's own `EffectChain` and asserts `undoDepth()`. The device is whatever `plugin.list` names first as a loadable effect (the build's own modules), and the replace case names `amplifier`/`bassbooster` by plugin name - the same fixture the neighbouring undo tests use.
3. **The fix is at the cause and complete; every caller and sibling checked.** All three product callers of `journalEffectLoad()` capture the switch before their append and pass it (table above), and the two test call sites (`UndoHonestyTest.cpp:267`, `DeviceMovesUndoTest.cpp:146`) pass the value their chain really had before their own append. The removal sibling (`journalRemovalDocument`) already captured and restored the same flag; it is unchanged and its tests (`ScriptDawRemovalUndoTest`, 8 cases) pass. Every target that includes the changed header was rebuilt (`build-04-green-family.log`) and run (`test-04-family.log`, 7/7).
4. **No collateral damage.** No save or load format changed: the switch is still saved by `EffectChain::saveSettings` and read by `loadSettings` exactly as before, and the undo writes the model through the existing `setEnabledUnjournalled()`. No new limit or refusal was added. A load the engine refuses still records nothing (`loadEffect` returns before the recorder). The one behavioural change outside the reported case is that the load's undo no longer pushes a stray checkpoint of the enabled model (asserted by `undoDepth() == 0`).
5. **If the verdict is ALREADY-FIXED or FALSE-POSITIVE (submit_check `?` item).** Not applicable - the verdict is FIXED. The code that would show otherwise is absent: before this change `src/core/ControlStructuralSupport.cpp:779` had no `isEnabled()` read at all (the sibling recorder at `:745` did), `git merge-base --is-ancestor a2ff19e7bc HEAD` exits 1 (the prior fix is not on this branch), and the red run above shows the switch being lost.
6. **Sibling commands in the changed command files.** `plugin.load` and `plugin.replace` are the two commands that record a load step and both are fixed and tested. `plugin.unload` uses `journalRemovalDocument`, which already captured and restored the switch (its own tests pass). `plugin.copy`/`chain.copy`, `plugin.param_*`, `plugin.state_*`, `plugin.move`, `plugin.bypass` and `plugin.list` do not call `journalEffectLoad` (no load step is recorded by them) and are untouched. `chain.save`/`chain.load`/`chain.clear` and the rack commands do not record a load step either.
7. **Realtime.** Nothing added runs on the audio thread: the changes are in `loadEffect`, `pluginReplace`, `applyLoadEffect` (all control/UI thread) and in the journal closures that `control.undo`/`control.redo` run. No allocation, free, lock, wait, I/O or log call was added to a render path. The switch write goes through the existing `BoolModel` setter the removal undo already uses.
8. **Old projects.** `EffectChain::saveSettings`/`loadSettings` are unchanged, so an existing project loads its chains with the switch and devices it saved; the fix only affects what the recorded inverse of a load puts back.

## Other findings

- A script's `chain():loadEffect()` is not a control command (it runs through the script command queue, not `ControlRegistry::runHandler`), so when it loads onto a switched-off chain the append's own switch checkpoint is not merged into the recorded step, and the script load can leave two steps where `plugin.load` leaves one. That is pre-existing and outside this finding; it was not tested here. The switch value itself is now captured and restored on that path too (`src/core/ScriptDawEdit.cpp:232`).
