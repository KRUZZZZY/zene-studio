FIXED

new-p8-28: `plugin.organise` could change the stored name without recording an undo step.

## Evidence

REAL on this branch. In `organise()` the handler took the catalogue display name into the
entry at [ControlCommandsPluginOrganise.cpp:91](src/core/ControlCommandsPluginOrganise.cpp:91)
(`after.name = name`, the `device` path of `namedKey()` at line 71), but the change check at
the old line 92 compared only `favourite`, `hidden` and `folder`. `setEntry(key, after)` was
then called unconditionally: for a stored (non-default) entry it writes the new name into the
persisted config JSON ([PluginOrganiser.cpp:99](src/core/PluginOrganiser.cpp:99)-[102](src/core/PluginOrganiser.cpp:102),
name field at [PluginOrganiser.h:54](include/PluginOrganiser.h:54)), emits the notifier because
the JSON differs ([PluginOrganiser.cpp:106](src/core/PluginOrganiser.cpp:106)), and returned
without an undo step or a `__transaction` (the old line 97 comment even said "the name alone
... no edit to claim"). That contradicts the command's own contract: `plugin.organise` is
registered as one undo step ([ControlCommandsPluginOrganise.cpp:157](src/core/ControlCommandsPluginOrganise.cpp:157),
"Kept in the config file, not the project; one undo step") and its reversibility row is
TrueInverse via "the recorded undo step writes the previous entry back"
([ControlReversibilityTableDevices.cpp:48](src/core/ControlReversibilityTableDevices.cpp:48)-[51](src/core/ControlReversibilityTableDevices.cpp:51)),
where the entry object includes `name` ([PluginOrganiser.cpp:151](src/core/PluginOrganiser.cpp:151)-[155](src/core/PluginOrganiser.cpp:155)).

Fix: the `changed` check now includes the name, but only where the name is actually stored.
`setEntry` removes a default entry instead of storing it
([PluginOrganiser.cpp:96](src/core/PluginOrganiser.cpp:96); `isDefault()` at
[PluginOrganiser.h:56](include/PluginOrganiser.h:56) ignores `name`), so a name-only refresh
on a default (unstored) entry changes no stored value. Counting that would record a spurious
undo step whose undo/redo both just remove an absent entry — the no-op-shadowing the existing
comment at [ControlCommandsPluginOrganise.cpp:98](src/core/ControlCommandsPluginOrganise.cpp:98)
forbids. The fix at [ControlCommandsPluginOrganise.cpp:95](src/core/ControlCommandsPluginOrganise.cpp:95)-[96](src/core/ControlCommandsPluginOrganise.cpp:96)
is therefore `... || (after.name != before.name && !after.isDefault())`, after which the
existing undo step ([line 99](src/core/ControlCommandsPluginOrganise.cpp:99)) and transaction
([line 102](src/core/ControlCommandsPluginOrganise.cpp:102)) apply unchanged, carrying the
previous entry including its old name.

Callers and siblings checked:

- `key` path (GUI effect picker, [EffectPickerOrganiser.cpp:52](src/gui/modals/EffectPickerOrganiser.cpp:52)):
  `namedKey` sets `name = entry(key).name` ([ControlCommandsPluginOrganise.cpp:63](src/core/ControlCommandsPluginOrganise.cpp:63)),
  so `after.name == before.name` and behaviour is unchanged. Covered by
  `EffectPickerOrganiserTest` (below).
- `device` path (Plug-in Manager row actions, [CommandLists.cpp:135](src/gui/CommandLists.cpp:135)-[138](src/gui/CommandLists.cpp:138)):
  this is the affected path; a name-only refresh on a stored entry is now one honest undo step.
- `plugin.prefer_format` sibling in the same file ([ControlCommandsPluginOrganise.cpp:122](src/core/ControlCommandsPluginOrganise.cpp:122)):
  already counts its own field before recording a step; unchanged.
- `pluginorganiser::setEntry` has no other product caller (only this handler), so no sibling
  path persists a name refresh silently.

## Regression test

`DeviceOrganiserTest::aNameOnlyRefreshOfAStoredEntryIsOneUndoStep`
([DeviceOrganiserTest.cpp:186](tests/src/core/DeviceOrganiserTest.cpp:186)): it finds the first
catalogue device with a non-empty organiser key and display name, seeds a stored entry
(`favourite: true`, name `"Stale Display Name"`) directly via `setEntry`, then calls
`plugin.organise` by `device` with the same `favourite: true` and no other field. It asserts
the stored name becomes the catalogue display name, exactly one transaction is recorded
(step count +1, [line 221](tests/src/core/DeviceOrganiserTest.cpp:221)), the transaction's
`before` carries the stale name, `control.undo` restores the stale name (favourite kept) and
`control.redo` restores the display name. It then removes the entry and asserts the same
`device` call on the now-default entry records no step and leaves the entry default.

Test matrix:

- Normal: name-only refresh of a stored entry — new test, above.
- Failure: both-identifiers refusal and neither-identifier refusal are unchanged code paths,
  covered by the existing tests in the same suite (`aDeviceAndAKeyAreNotBothAccepted`,
  `theOrganiserMarksADevice`), which pass.
- Reconfiguration/no-op: name refresh on an unstored default entry records no step — second
  half of the new test. Key-path no-op signal behaviour is covered by
  `theOrganiserSignalsItsChanges`.
- Audio thread: `PluginOrganiser` is UI/control thread only
  ([PluginOrganiser.h:45](include/PluginOrganiser.h:45)); the change adds one field comparison
  on the control thread and nothing on any audio path. No commands added, so the
  ControlCommandsSnapshot canary does not move.
- Saved data: organiser entries are config-file state, unchanged in format; old configs load
  exactly as before (a missing `name` still parses as empty).
- Platform: the test picks its device dynamically from `controlDeviceCatalogue()` instead of
  hard-coding a `dev-<n>`. It needs one module with a real key beside the test binary; the
  first draft failed `$LOGS/test-1.log` (`index >= 0` at file line 202) because a targeted
  build of `DeviceOrganiserTest` alone had built no plugin module, so the catalogue held only
  LADSPA fixtures whose host descriptor is absent there. `tests/CMakeLists.txt` now adds a
  guarded `add_dependencies(... amplifier)` for this test (the pattern used for
  `DeviceToolsChainTest` at [tests/CMakeLists.txt:3581](tests/CMakeLists.txt:3581)), so a
  targeted build produces `libamplifier.so`. Run here on Linux; other platforms not run.

## Commands and results

`$LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-28.r1/logs`. Builds run from the
worktree; ctest runs use `build/tests` as the working directory. No command was piped.

| # | Command | EXIT | Log / result |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target DeviceOrganiserTest -j4 > $LOGS/build-1.log 2>&1` | 0 | first draft built (no plugin module yet) |
| 2 | `ctest -R DeviceOrganiserTest --output-on-failure > $LOGS/test-1.log 2>&1` | 8 | wrong-reason RED: `'index >= 0' returned FALSE` — catalogue had no keyed device; superseded by step 4 |
| 3 | `cmake --build build --target DeviceOrganiserTest -j4 > $LOGS/build-2.log 2>&1` | 0 | with the CMake amplifier dependency; built `libamplifier.so` |
| 4 | `ctest -R DeviceOrganiserTest --output-on-failure > $LOGS/test-2.log 2>&1` | 8 | RED before the fix: `Actual (stepCount()): 5, Expected (stepsBefore + 1): 6` at `DeviceOrganiserTest.cpp:221` (the name itself was already updated, silently) |
| 5 | `cmake --build build --target zene DeviceOrganiserTest -j4 > $LOGS/build-3.log 2>&1` | 0 | with the fix |
| 6 | `ctest -R DeviceOrganiserTest --output-on-failure > $LOGS/test-3.log 2>&1` | 0 | GREEN: `100% tests passed out of 1` |
| 7 | `cmake --build build --target EffectPickerOrganiserTest -j4 > $LOGS/build-4.log 2>&1` | 0 | sibling target built |
| 8 | `ctest -R EffectPickerOrganiserTest --output-on-failure > $LOGS/test-4.log 2>&1` | 0 | sibling (`key`-path caller) still passes |
| 9 | `git diff -- src/core/ControlCommandsPluginOrganise.cpp > $LOGS/fix.patch` then `git apply -R $LOGS/fix.patch` | 0 / 0 | product fix reverted, test retained |
| 10 | `cmake --build build --target DeviceOrganiserTest -j4 > $LOGS/build-5.log 2>&1` | 0 | rebuilt without the fix |
| 11 | `ctest -R DeviceOrganiserTest --output-on-failure > $LOGS/test-5.log 2>&1` | 8 | RED without the fix (4b): same `5 vs 6` step-count failure at line 221 |
| 12 | `git apply $LOGS/fix.patch` | 0 | fix re-applied |
| 13 | `cmake --build build --target zene DeviceOrganiserTest -j4 > $LOGS/build-6.log 2>&1` | 0 | rebuilt with the fix |
| 14 | `ctest -R DeviceOrganiserTest --output-on-failure > $LOGS/test-6.log 2>&1` | 0 | GREEN with the fix (4b): `100% tests passed out of 1` |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-28 > $LOGS/feature-check-1.log 2>&1` | 0 | RESULT: PASS — all eight gates PASS (`complexity`/`file-length`: no new item in the changed files) |

## Self-check

1. **Test fails without the fix, passes with it.** Without: step 11 EXIT=8, `stepCount()`
   actual 5 vs expected 6 at `DeviceOrganiserTest.cpp:221` (`$LOGS/test-5.log`); also step 4
   EXIT=8 before the fix was first applied. With: step 14 EXIT=0, `100% tests passed out of 1`
   (`$LOGS/test-6.log`). The `fix.patch` apply/reverse exits are step 9/12.
2. **Deterministic.** No sleeps, timers, wall clock or threads: the test drives
   `ControlRegistry::invoke` synchronously, seeds state via `pluginorganiser::setEntry`, and
   reads back `pluginorganiser::entry()`, the `control.transactions` count and the recorded
   transaction. The device is selected as the first catalogue entry with a non-empty key and
   display name, so it does not depend on a fixed `dev-<n>` either.
3. **Callers and siblings.** Listed in the Evidence section: the `key` path cannot change the
   name (`namedKey` reads it from the stored entry), the `device` path is the fixed one,
   `plugin.prefer_format` already counts its field, and `setEntry` has no other product
   caller. `EffectPickerOrganiserTest` (the `key`-path sibling) passes, step 8 EXIT=0.
4. **No collateral damage.** Saved projects are untouched (organiser state is config-file
   state, format unchanged). The only new undo steps are for a stored-entry name change that
   previously persisted silently; a name refresh on an unstored default entry still records
   nothing (second half of the new test). No schema, description or command was added or
   changed, so the snapshot canary and reversibility table are unchanged. Full family:
   `DeviceOrganiserTest` 8 of 8 functions pass inside the one executable (step 14), no test
   weakened (no assertion removed, no skip added).
5. **Gates.** `feature_check.py` as-is: step 15 EXIT=0, `RESULT: PASS`, all eight gates PASS
   (`$LOGS/feature-check-1.log`). Complexity of the new test function and the changed handler
   is within the gate (no new item).
6. **Realtime/undo.** Nothing new runs on the audio thread; the handler is control-thread
   only. Undo remains one step: the same `addUndoStep` closure now also covers the name,
   because `before`/`after` snapshots always carried the whole entry.
7. **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** The verdict on line 1 is
   FIXED, not either of those: the defect was reproduced on this branch before the fix
   (step 4, EXIT=8, name persisted with no step recorded) and the code evidence is in the
   Evidence section above.

## Files committed for this verdict

- `src/core/ControlCommandsPluginOrganise.cpp` (the `changed` check)
- `tests/src/core/DeviceOrganiserTest.cpp` (the regression test)
- `tests/CMakeLists.txt` (guarded `amplifier` build dependency for the test)
- `docs/qwen-fixes-2026-10/cluster-new-p8-28.md` (this report)

## Other findings

None noticed in the touched code beyond this bug. (For the record: a hand-edited config entry
that is default-valued but carries a name is removed by `setEntry` without an undo step; such
an entry cannot be produced by the product, and `setEntry` could not restore it on undo
either, so it is left as-is and out of scope for this finding.)
