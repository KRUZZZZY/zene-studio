FIXED

# cluster new-p23-15 — `plugin.bypass` recorded an undo step even when the enabled state did not change

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-15`
(branch `bugs/qwen-new-p23-15`). Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-15.r1/logs`.

## Verdict: REAL

### What the code did (before the fix)

`src/core/ControlCommandsPlugin.cpp:472-476` (the handler as it stood):

```cpp
const bool previouslyEnabled = effect->isEnabled();
effect->setEnabled(!args.value(QStringLiteral("bypass")).toBool());
...
result.insert(QStringLiteral("__transaction"), transaction);   // ALWAYS
```

The command is `true_inverse` (`src/core/ControlReversibilityTableLive.cpp:288-291`,
`R("plugin.bypass", RC::TrueInverse, true, "the On/Off control is the Effect's enabled
model", "ProjectJournal (Effect enabled-model checkpoint)", "")`).

`Effect::setEnabled()` (`include/Effect.h:204-207`) is `m_enabledModel.setValue(enabled)`,
and `AutomatableModel::setValue()` returns **before** `addJournalCheckPoint()`
(`src/core/AutomatableModel.cpp:495-503`) when the value is unchanged. So a repeated
`plugin.bypass` pushed **no journal step** — but it still returned `__transaction`, and
`ControlRegistry::changedNothing()` (`src/core/ControlRegistry.cpp:322-334`) refuses to
treat a call as a no-op when the result carries `__transaction`:

```cpp
if (step != 0 || result.result.contains(QStringLiteral("__transaction"))) { return false; }
```

So the call counted as `changed`, and `recordTransactionOf()`
(`src/core/ControlRegistry.cpp:602-672`) appended a Transaction record. That record
describes no step (`step == 0`), so the registry downgrades it:

```cpp
if (tx.reversible && step == 0 && applies != "command" && applies != "journal_later")
    { tx.reversible = false; tx.mechanism.prepend("no journal step was recorded ..."); }
```

`control.undo` then reads the **newest** record first (`undoLastCommand`,
`src/core/ControlCommandsControl.cpp:465-476` → `answerIrreversibleTop`, `:423-429`) and
returned `ControlErrorKind::Irreversible`, leaving the real edit in place. One no-op
bypass shadowed the edit the caller meant to take back — exactly the finding's claim, and
the same defect class the note verbs fixed in `ControlNoteNoOpUndoTest.cpp`.

### The fix (cause, not symptom)

`src/core/ControlCommandsPlugin.cpp:475-495`: the requested state is named once and the
transaction descriptor is emitted **only when the call actually changes the enabled state**:

```cpp
const bool previouslyEnabled = effect->isEnabled();
const bool wanted = !args.value(QStringLiteral("bypass")).toBool();
effect->setEnabled(wanted);
...
if (wanted != previouslyEnabled)
{
    QJsonObject transaction;
    ... // before / inverse / reversible / mechanism — unchanged
    result.insert(QStringLiteral("__transaction"), transaction);
}
```

With no descriptor and no journal step, the registry's existing no-op rule fires
(`changedNothing()` returns true for a `true_inverse` call with `step == 0` and no
`__transaction`), so `changed: false` is reported, no record is appended, and the journal,
the record list and any coalescing run are left exactly as they were. Nothing else in the
handler changed: the reply's `target`, `plugin`, `enabled` and `processing` fields, the
reversible-record payload for a real change, the inverse and its `!previouslyEnabled`
arithmetic are byte-for-byte what they were. `setEnabled(wanted)` is still called
unconditionally, so the no-op path's signal behaviour is unchanged too.

## Regression test

`tests/src/core/ReversibilityUndoDeviceTest.cpp:617-678`
(`aBypassThatChangesNothingRecordsNoUndoStep`), in the file that already owns the
`plugin.bypass` undo proofs. It builds its own `RevtestBypassEffect` (already in that file,
line 115) on a live track chain, so it needs no loadable device and carries no skip:

1. a real `bypass:true` records exactly one transaction with `reversible:true`;
2. the same `bypass:true` again records **nothing** (this is the assertion that fails
   without the fix: `Actual (transactionCount()): 13`, `Expected (records + 1): 12`);
3. `control.undo` then still takes back the real change (`undone_command ==
   "plugin.bypass"`, and the effect is enabled again);
4. the other direction — `bypass:false` on an already-enabled effect — records nothing.

### Test matrix

| path | how it is covered |
| --- | --- |
| normal path | (1) a real bypass and (4) a real un-bypass still record one reversible transaction each; `ReversibilityUndoTest` and `theBypassInverseReplaysToTheStateBeforeTheCommand` cover the inverse replay |
| no-op / failure path | (2) and (4) the value the device already has records nothing; `track.add` refusal and an unresolvable target still fail before any record (handler unchanged, `resolveControlTarget`/`resolveControlEffect` ahead of the new guard) |
| exhaustion | the record list's caps and eviction are untouched (no new record for a no-op is strictly less pressure); `UndoBoundsTest`/`ControlNoteNoOpUndoTest` cover the caps and stay green |
| reconfiguration | no project/save/load code touched, no new command, no schema or description change, so no snapshot or saved-data reconfiguration path moves |
| audio thread | the handler runs on the control thread only; the change adds one bool comparison and removes work. No allocation, lock, wait, I/O or signal on any per-period path; `Effect::setEnabled`/`AutomatableModel::setValue` are unchanged |
| platforms | plain C++20, no new API (no Qt-6-only call, no `std::filesystem`, no absolute POSIX paths); built and run here on GCC 16.2.1 / Qt 6.12.0 |

## Commands and EXIT codes (copied from the logs)

Every command below was run in this session; the log file named beside it holds the output.

```
$ cd <worktree> && cmake --build build --target ReversibilityUndoDeviceTest -j4 > logs/build-1-red.log 2>&1
EXIT=0
$ cd build/tests && ctest -R "^ReversibilityUndoDeviceTest$" --output-on-failure > logs/test-1-red.log 2>&1
EXIT=8
   # RED: FAIL! aBypassThatChangesNothingRecordsNoUndoStep ... Actual 13, Expected 12
   # (that run also failed two pre-existing slots for a build-tree gap, see "Other findings")
$ cd <worktree> && cmake --build build --target ReversibilityUndoDeviceTest zene -j4 > logs/build-2-green.log 2>&1
EXIT=0
$ cd build/tests && ctest -R "^ReversibilityUndoDeviceTest$" --output-on-failure > logs/test-2-green.log 2>&1
EXIT=8   # only the two pre-existing LADSPA slots; my slot: PASS
$ cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen ./ReversibilityUndoDeviceTest aBypassThatChangesNothingRecordsNoUndoStep > logs/test-3-green-slot.log 2>&1
EXIT=0
$ cd <worktree> && cmake --build build --target ReversibilityUndoTest ReversibilityContractTest ControlRegistryTest ControlRegistryObserverTest ControlNoteNoOpUndoTest ClipEffectsTest -j4 > logs/build-3-family.log 2>&1
EXIT=0
$ cd build/tests && ctest -R "^(ReversibilityUndoTest|ReversibilityContractTest|ControlRegistryTest|ControlRegistryObserverTest|ControlNoteNoOpUndoTest|ClipEffectsTest|ReversibilityUndoDeviceTest)$" --output-on-failure > logs/test-5-family-green.log 2>&1
EXIT=0   # 100% tests passed out of 7
$ cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen ./ReversibilityUndoDeviceTest > logs/test-6-device-binary-green.log 2>&1
EXIT=0   # Totals: 7 passed, 0 failed, 2 skipped (the file's two pre-existing skips)
```

### 4b — the test catches the bug

```
$ cd <worktree> && git diff -- src/core/ControlCommandsPlugin.cpp > logs/fix.patch
DIFF_EXIT=0                       # 70 lines
$ git apply -R logs/fix.patch
APPLY_R_EXIT=0                    # git diff --stat: only the test file remains changed
$ cd <worktree> && cmake --build build --target ReversibilityUndoDeviceTest -j4 > logs/build-4-reverted.log 2>&1
BUILD_EXIT=0
$ cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen ./ReversibilityUndoDeviceTest > logs/test-7-red-after-revert.log 2>&1
EXIT=1                            # FAIL! aBypassThatChangesNothingRecordsNoUndoStep - Totals: 6 passed, 1 failed, 2 skipped
$ cd <worktree> && git apply logs/fix.patch
APPLY_EXIT=0
$ cd <worktree> && cmake --build build --target ReversibilityUndoDeviceTest zene -j4 > logs/build-5-reapplied.log 2>&1
BUILD_EXIT=0
$ cd build/tests && ZENE_CONTROL_CHECK_RESULTS=1 QT_QPA_PLATFORM=offscreen ./ReversibilityUndoDeviceTest > logs/test-8-green-after-reapply.log 2>&1
EXIT=0                            # Totals: 7 passed, 0 failed, 2 skipped
```

### Gates

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-feature-check.log 2>&1
GATES_EXIT=0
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

### Commands snapshot canary (no new command, no description change)

```
$ cd build/tests && ctest -R "^ControlCommandsSnapshot$" --output-on-failure > logs/test-9-snapshot-canary.log 2>&1
EXIT=0
```

Registration: `src/core/ControlCommandsPlugin.cpp` is an inherited file and was already in
`tests/upstream-modifications.txt`; this cluster's reason is appended there (a new line,
tab-separated, file ends with a newline). `tests/src/core/ReversibilityUndoDeviceTest.cpp`
is already in `tests/fork-sources.txt`. No new product file, no new command.

## Self-check

**ASK 1 — the regression test FAILS with the product change reverted and PASSES with it.**
Yes, both runs are above and in the logs: reverted → `EXIT=1`
(`logs/test-7-red-after-revert.log`, `FAIL! ... aBypassThatChangesNothingRecordsNoUndoStep`,
`Actual 13, Expected 12`); restored → `EXIT=0` (`logs/test-8-green-after-reapply.log`).
The earlier `EXIT=8` runs in `test-1-red.log`/`test-2-green.log` were the *whole binary*
before the LADSPA helper targets existed in this build tree; the slot-level and post-build
runs are the ones that prove the pair.

**ASK 2 — the test is deterministic.** It reads no clock and waits for nothing: the seam is
the registry's own bookkeeping — `control.transactions`' `count`, the top record's
`reversible` flag from `stateOf("plugin.bypass")`, and `control.undo` — plus the effect's
own `isEnabled()` after each synchronous call. No timestamps, no sleeps, no threads, no
test-order dependence (it creates its own track and effect and removes the effect in a
`qScopeGuard`).

**ASK 3 — fix at the cause, every caller and sibling checked.**
- Callers of `Effect::setEnabled()` in product code: the `plugin.bypass` handler is the
  only one in `src/core` (`setEnabled(` grep: `src/core/ControlCommandsPlugin.cpp:477`);
  the GUI's rack On/Off LED drives `m_enabledModel` through its bound checkbox
  (`EffectControls`), not this handler, and `Effect::setEnabled` itself is unchanged, so no
  GUI path changes behaviour.
- The other path into the same function: `runHandler` is the only dispatcher, and the guard
  is inside the handler, so commands invoked from Lua, scripts or the socket get the same
  no-op semantics.
- Sibling `plugin.*` commands in the file I changed: `plugin.list`, `plugin.load`,
  `plugin.unload`, `plugin.move`, `plugin.param_get`/`param_set`, `plugin.preset_*`,
  `plugin.state_load`/`state_save`, `plugin.bus.*`, `plugin.midi_part*` — none of them goes
  through `registerPluginBypass`; each still emits its own descriptor unconditionally,
  which is their existing behaviour and out of this finding's scope. I deliberately did not
  change them (`plugin.param_set` in particular takes an explicit `addJournalCheckPoint()`
  before `setValue`, a separate question, listed under Other findings).
- The wider type: the value flows `QJsonValue(bool)` → `!` → `Effect::setEnabled(bool)` →
  `BoolModel::setValue`. A BoolModel always fits a bool, so `wanted` and the model's
  post-write value agree; the guard compares the requested state, and the reply still
  reports the state read back after the write.

**ASK 4 — no collateral damage.** No save/load, project-file or data-format code touched;
no new command, no schema, no description change — the registered surface is unchanged and
the canary agrees: `ctest -R "^ControlCommandsSnapshot$"` → `EXIT=0`
(`logs/test-9-snapshot-canary.log`). A real bypass records exactly what it recorded before —
`ReversibilityUndoTest`, `ReversibilityContractTest` (table anti-drift),
`ReversibilityUndoDeviceTest` (7 passed), `ClipEffectsTest` (drives `plugin.bypass` true then
false on clip chains), `ControlRegistryTest`, `ControlRegistryObserverTest` and
`ControlNoteNoOpUndoTest` all pass in `logs/test-5-family-green.log` (EXIT=0). The guard
removes work for a no-op and adds none anywhere else.

**ASK 5 — ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED, and the
pre-fix behaviour is reproduced in `logs/test-7-red-after-revert.log`.

**ASK 6 — siblings in the command files changed.** Extra file changed in this cluster
besides the handler: `tests/upstream-modifications.txt` (the ledger line above) and the test
file. Of the `plugin.*` family (57 ids), only `plugin.bypass` was changed; the reason the
fix does not apply to the others is stated in ASK 3.

## Other findings (not fixed here)

- `plugin.param_set` (`src/core/ControlCommandsPluginParams.cpp:278-279`) calls
  `model->addJournalCheckPoint()` **before** `model->setValue(stored)`, unconditionally, so
  re-setting a parameter to its current value pushes a real journal checkpoint — a genuine
  no-op undo step, unlike `plugin.bypass`. Different command, different mechanism, not this
  finding.
- This build tree had no LADSPA host plugin until the device-helper test targets were
  built, so `ReversibilityUndoDeviceTest`'s two `plugin.load`-of-a-LADSPA-effect slots and
  `ControlReversibilityTranscript` failed for that reason in `logs/test-1-red.log` /
  `logs/test-4-family.log` ("the LADSPA host plugin 'ladspaeffect' is not in this build").
  After `logs/build-3-family.log` those slots pass (`logs/test-6-device-binary-green.log`,
  `logs/test-5-family-green.log`). Environment, not this change.
- `tests/src/core/ReversibilityUndoDeviceTest.cpp` still contains two `QSKIP`s
  (`deviceCommandsUndoToTheirPreCommandState`, `unloadUndoRefusesWhenTheDeviceCannotBeRestored`)
  that predate this cluster when no loadable instrument exists. I added no skip, and the new
  test does not depend on a loadable device.
