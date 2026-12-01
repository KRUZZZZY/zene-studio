FIXED

# Cluster 2891 - setting a parameter to its current value created a useless journal checkpoint

## The defect (REAL)

`plugin.param_set` pushed a journal checkpoint before writing the model, with no check that the
requested value differs from the value the model already held:

- `src/core/ControlCommandsPluginParams.cpp:291-307` (before this change): `previous = model->value<float>()`,
  then `model->addJournalCheckPoint()`, then `model->setValue(...)`, and the reply always carried a
  `__transaction` with `reversible: true`.
- `AutomatableModel::setValue` returns at its own guard when `fittedValue(value) == m_value`
  (`src/core/AutomatableModel.cpp:495-503`), but the checkpoint at `:507` sits AFTER that guard, so a
  no-op write never reaches it. The explicit checkpoint in the handler therefore always ran.
- `ProjectJournal::addJournalCheckPoint(JournallingObject*)` pushes a step unconditionally when the
  journal is journalling (`src/core/ProjectJournal.cpp:260-279`): the undo stack gained a step that
  restores the value it already has.
- `ControlRegistry::changedNothing` (`src/core/ControlRegistry.cpp:322-335`) cannot catch it either: a
  call that pushed a step (`step != 0`) is never "changed nothing", and the reply's `__transaction`
  independently marks it as a recorded change.

Result: one `control.undo` after such a write restores the same value the model already held - the undo
is consumed by a change that never happened.

## The fix (at the cause)

`src/core/ControlCommandsPluginParams.cpp:294-302` compares the value as the model stores it - a float,
the same cast the existing range refusal uses (`:283-287`) - and returns before the checkpoint:

```cpp
const float previous = model->value<float>();
if (static_cast<float>(value) == previous)
{
    model->setValue(static_cast<float>(value));
    return parameterSetResult(target.id, pluginId, pluginName, model, models, previous);
}
```

The no-op path still calls `setValue`, so the model's own `dataUnchanged()` signal is emitted exactly as
before; the model's guard returns before its own checkpoint. The reply omits `__transaction`, so
`ControlRegistry::changedNothing` (`src/core/ControlRegistry.cpp:322-335`) records the call as one that
changed nothing (`step == 0`, no descriptor, `TrueInverse` row). The changed path is unchanged: one
checkpoint, then the write, then the same transaction. `parameterSetResult` (`:143-158`) holds the reply
both paths share, so the two paths cannot report different fields.

Checked for consistency: the `name` and `index` routes resolve to the same model before this point
(`controlResolveParameterIn`, `:275-278`), so both are guarded; the double argument is narrowed to float
once, as before; `plugin.param_get` is a read and pushes nothing; the bulk writers
(`plugin.randomise`, `plugin.blend`, `plugin.ab`) are separate commands on a separate path and are
unchanged. No control command was added, and nothing runs on the audio thread: the handler is the
control surface's main-thread dispatch.

## Regression test

`tests/src/core/DeviceAbUndoTest.cpp:193-246`, `aNoOpParameterWriteLeavesTheUndoStackAlone`. The existing
device-undo file already drives `plugin.param_set` against the build's effect module, so the case lives
there. It:

1. loads a real effect on a mixer channel and reads one float parameter (`plugin.param_get`);
2. makes a real edit with a DIFFERENT command (`plugin.bypass`) and records
   `Engine::projectJournal()->topStepSerial()`;
3. writes the parameter with the value it already holds, once by `name` and once by `index`, and asserts
   the serial did not move (`:231`, `:237`);
4. runs ONE `control.undo` and asserts it reports `plugin.bypass` (`:243`), the effect is enabled again,
   and the parameter still holds its value.

No wall clock, sleeps or races: the step serial is a counter, the undo reply names the command it
unwound, and the intervening `plugin.bypass` step means the coalescing window
(`src/core/ControlUndoCoalescing.cpp:127-149`) cannot merge the no-op even if it were the same key.

## Commands and exit codes (all from this session; logs in the run log folder)

| command | EXIT |
|---|---|
| `cmake --build build --target DeviceAbUndoTest -j4` (build-1.log) | 0 |
| `cd build/tests && ./DeviceAbUndoTest aNoOpParameterWriteLeavesTheUndoStackAlone` (test-red-1.log, without the fix) | 1 |
| `cmake --build build --target zene DeviceAbUndoTest -j4` (build-2.log) | 0 |
| the same test with the fix (test-green-1.log) | 0 |
| `ctest -R '^DeviceAbUndoTest$' --output-on-failure` from build/tests (test-1.log) | 0 |
| `ctest -R '<12 device/parameter tests>' --output-on-failure` (test-2.log) | 8 |
| `cmake --build build --target <same 12 tests> -j4` (build-3.log) | 0 |
| `git diff -- src/core/ControlCommandsPluginParams.cpp > logs/fix.patch` | 0 |
| `git apply -R logs/fix.patch` (fix.patch reverse-applied; `fix-revert.log`) | 0 |
| `cmake --build build --target zene DeviceAbUndoTest -j4` (build-4.log; `ControlCommandsPluginParams.cpp` recompiled) | 0 |
| the test with the product change reverted (test-red-2.log) | 1 |
| `cmake --build build --target ControlAutomationModesTest -j4` (build-4b.log) | 0 |
| `ctest -R '^ControlAutomationModesTest$'` reverted (test-preexisting.log) | 8 |
| `git apply logs/fix.patch` (restored; `fix-revert.log`) | 0 |
| `cmake --build build --target zene DeviceAbUndoTest -j4` (build-5.log) | 0 |
| the test restored (test-green-2.log) | 0 |
| `ctest -R '<the same 11 tests, ControlAutomationModesTest excluded>'` (test-3.log) | 0 |
| `python3 .../feature_check.py <worktree>` (feature_check-1.log) | 0 |

Exit 8 in test-2.log is `ControlAutomationModesTest`: five of its cases fail with
"this song exposes no automatable device parameter ... the binary needs the instrument modules
(LMMS_TEST_PLUGIN_DIR)". It is pre-existing and unrelated: the same five failures, on the same
assertions, appear in test-preexisting.log, which was run with `fix.patch` reverse-applied and the
binary rebuilt from the reverted source (build-4b.log rebuilt it after build-4). The other 11 tests in
the family pass (test-3.log).

feature_check-1.log:

```
feature-check kads-2891 (base 697aa92bb, 2 changed files)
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

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
- Reverted: `git apply -R logs/fix.patch` EXIT 0, `cmake --build build --target zene DeviceAbUndoTest -j4`
  EXIT 0 (build-4.log shows `Building CXX object .../ControlCommandsPluginParams.cpp.o`),
  `cd build/tests && ./DeviceAbUndoTest aNoOpParameterWriteLeavesTheUndoStackAlone` EXIT 1 (test-red-2.log:
  `FAIL! : ... 'journal->topStepSerial() == serial' returned FALSE`).
- Restored: `git apply logs/fix.patch` EXIT 0, rebuild EXIT 0 (build-5.log), the same test EXIT 0
  (test-green-2.log, `Totals: 3 passed, 0 failed`).

**The test is deterministic: no wall-clock timing, sleeps or races.**
It reads the journal's step serial (`ProjectJournal::topStepSerial()`) before and after the write and
asserts the undo reply's `undone_command`; no timing, no sleeps, no threads. The intervening
`plugin.bypass` call is a different command, so the coalescing rule cannot merge the two parameter
writes regardless of the coalescing window or the clock. No test seam was needed.

**The fix is at the cause and complete: every caller and sibling checked.**
The two routes into the handler (by `name` and by `index`) resolve to the same model and are both
guarded - the test drives both. The narrow point is the value compare: it uses the same
`static_cast<float>` the range check already uses (`ControlCommandsPluginParams.cpp:283-287`), i.e. the
value as the model stores it. A request that merely FITS onto the stored value through the model's
epsilon snap (`lmms_math.h:255-261`, within `F_EPSILON * step` of 0/min/max) is a different request, not
"the current value", and is unchanged; `m_hasStrictStepSize` (the other fit path) is never enabled in
this tree - only its setter exists (`include/AutomatableModel.h:400`), with no caller. Siblings:
`plugin.param_get` is a read; `plugin.randomise` / `plugin.blend` / `plugin.ab` are separate bulk
commands on `ControlCommandsDeviceParams.cpp`, untouched. No caller is rejected by the guard: every
write that changes the value still checkpoints and writes exactly as before, and every existing refusal
(read-only, range, boolean) still runs BEFORE the guard (`:273-292`).

**No collateral damage.**
Saved data is untouched: the change is a dispatch-time no-op guard, no project or preset field changed,
so old projects load and render as before. The no-op reply still carries the same five schema fields
(`target`, `plugin`, `device_plugin`, `previous`, `parameter`); it only omits `__transaction`, which is
not part of the result schema and which the registry reads as "recorded nothing". 11 of the 12 device
and parameter tests pass (test-3.log); the twelfth is the pre-existing `ControlAutomationModesTest`
failure above.

**ALREADY-FIXED / FALSE-POSITIVE code pointer.**
Not applicable - the verdict is FIXED, so this item is answered by the code references in "The defect".

## Other findings

- `ControlAutomationModesTest` fails on this build for five cases because its song exposes no automatable
  device parameter (the message names the missing instrument modules). It fails identically with this
  fix reverted and its binary rebuilt (test-preexisting.log); it is an environment/build-tree issue, not
  this cluster.
- `plugin.randomise` and `plugin.blend` write many parameters through their own helper and were not
  audited for the same no-op shape; that is a separate command surface and outside this finding.
