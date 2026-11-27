FIXED

# Cluster new-p22-48 - NaN passes the range check in plugin.param_set

## Verdict

**FIXED.** The finding is real on this tree. `plugin.param_set` refused an out-of-range value with
`value < min || value > max`, and every comparison against NaN is false, so a NaN was accepted and
written to the parameter model. The check is now written as "inside the range"
(`!(v >= min && v <= max)`), the form the `automation.*` value checks already use
(`ControlCommandsAutomationTools.cpp:180`, `ControlCommandsAutomationEdit.cpp:77`,
`ControlCommandsAutomationLanes.cpp:136`), so a NaN is refused with the same typed `invalid_args`
refusal and never reaches `setValue`. The infinities were already refused by the old form and still
are.

## Evidence (file:line, this tree)

Base `3436a808b`, before the fix:

- `src/core/ControlCommandsPluginParams.cpp:269` (base):
  `if (static_cast<float>(value) < model->minValue<float>() || static_cast<float>(value) > model->maxValue<float>())`.
  For a NaN both comparisons are false, so the `return rangeRefusal(...)` at `:271` was skipped and
  `model->setValue(static_cast<float>(value))` at `:283` stored the NaN. Measured, not inferred:
  `logs/test-1-red.log` shows `Actual (…errorKind): 0` (`Ok`) against
  `Expected (ControlErrorKind::InvalidArgs): 3`, at `tests/src/core/DeviceToolsTestParts1.h(417)`.
- Why the schema does not catch it first: the pre-handler check is
  `ControlRegistry::validateArgs(cmd->argsSchema, args)` (`src/core/ControlRegistry.cpp:255`), and
  the `value` property is a bare `numberProperty()` (`src/core/ControlVocabulary.cpp:80-83`). The type test
  is `typeMatches()`, `"number" -> value.isDouble()` (`src/core/ControlSchema.cpp:46-49`), and a
  `QJsonValue` holding a NaN *is* a Double (`isDouble()` true; the same measurement is recorded in
  `docs/qwen-fixes-2026-10/cluster-new-p16-294.md`). So the handler's range check is the only gate,
  and it was the one that let NaN through.

After the fix:

- `src/core/ControlCommandsPluginParams.cpp:267-276`: the value is converted once
  (`const float stored`, `:268`) and the check is
  `if (!(stored >= model->minValue<float>() && stored <= model->maxValue<float>()))` (`:273`). The
  float cast is kept, so the documented leniency ("0.1 is the minimum 0.1f, not below
  0.100000001") is unchanged; only the values that are *not inside* the range are now refused, and
  NaN is one of them because both comparisons fail. The same branch count as before (`!(a && b)` ==
  `a || b`), so the complexity gate sees no new item.
- `src/core/ControlCommandsPluginParams.cpp:287`: `model->setValue(stored)` writes exactly the value
  the range check admitted (same conversion, stated once).
- The refusal is the existing `rangeRefusal()` (`:187-195`), `invalid_args`, naming the model's own
  min/max - the same message and kind an out-of-range finite value gets, so no client contract
  changes shape.
- Regression test: `tests/src/core/DeviceToolsTestParts1.h:403-424`
  (`DeviceToolsTest::aNonFiniteParameterValueIsRefusedBeforeItIsStored`), declared at
  `tests/src/core/DeviceToolsTest.cpp:317-320`. It loads the built-in amplifier on mixer channel 1,
  sets `Volume` to 100, then sends NaN, `+inf` and `-inf` through `plugin.param_set` and requires
  `invalid_args` and `Volume` still 100 each time, then sets 40 and reads 40 back so a refusal that
  was really the whole command failing would not pass.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal path | the new test sets `Volume` 40 inside 0..200 and reads it back (`DeviceToolsTestParts1.h:421-422`); `ClipEffectsTest` (`plugin.param_set` on a clip target, Panning -30) and `ControlChainPresetTest` (real devices) pass | PASS (`test-6-family.log` EXIT 0) |
| failure path | NaN, `+inf`, `-inf` refused with `invalid_args`, model unchanged (`:412-419`) | RED before the fix (EXIT 8), GREEN after (EXIT 0) |
| exhaustion | not applicable: the command allocates no resource and the parameter list is the device's own; no cap is involved in this change | - |
| reconfiguration | the inverse transaction replays `previous`, the model's own float (`:290-310`), so undo of a set is unchanged; `ControlReversibilityTranscript` drives save/undo/redo around `param_set` | PASS (`test-7-transcript.log` EXIT 0) |
| audio thread | the handler runs on the UI thread (`ControlRegistry::runOnUiThread`, `src/core/ControlRegistry.cpp:219-230`); the diff adds two comparisons and no allocation, lock, wait, log or signal | reasoned; no audio-path code touched |
| platforms | only `float`/`double` comparisons; no Qt-6-only API, no POSIX-only code | builds here; no platform-specific code added |

## Changed files

Product (fork-owned; `tests/fork-sources.txt` already lists it - no list change):

- `src/core/ControlCommandsPluginParams.cpp`

Tests and docs:

- `tests/src/core/DeviceToolsTest.cpp` (declaration)
- `tests/src/core/DeviceToolsTestParts1.h` (definition)
- `docs/qwen-fixes-2026-10/cluster-new-p22-48.md` (this report)

No new file, no new control command, no `ControlCommandsSnapshot` change, no CMake change, no
header/signature change (nothing to rebuild beyond `zene` and the test target).

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-48.r1/logs`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-48`. Builds ran
from the worktree, tests from `build/tests`.

| # | Command | EXIT | Log / result |
|---|---|---|---|
| 0 | `git status --short` (before any edit) | 0 | no output: clean tree |
| 1 | `cmake --build build --target DeviceToolsTest amplifier -j4` | 0 | `build-1-baseline.log`: test target and the amplifier module the fixture loads (`libamplifier.so`) built |
| 2 | `cmake --build build --target DeviceToolsTest -j4` | 0 | `build-2-red.log`: nothing left to compile - the test source was already picked up by the compile step of build 1 |
| 3 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (RED, fix not applied) | **8** | `test-1-red.log`: `FAIL!  : aNonFiniteParameterValueIsRefusedBeforeItIsStored … Actual …: 0 Expected …: 3`, `Totals: 22 passed, 1 failed, 0 skipped` |
| 4 | fix applied; `cmake --build build --target zene DeviceToolsTest -j4` | 0 | `build-3-green.log`: `ControlCommandsPluginParams.cpp.o` compiled, `zene` and `DeviceToolsTest` relinked |
| 5 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (GREEN) | **0** | `test-2-green.log`: `100% tests passed` |
| 6 | `./DeviceToolsTest aNonFiniteParameterValueIsRefusedBeforeItIsStored` | **0** | `test-3-green-function.log`: `PASS`, `Totals: 3 passed, 0 failed, 0 skipped` - the case runs, it is not skipped |
| 7 | `git diff -- src/core/ControlCommandsPluginParams.cpp > …/fix.patch` | 0 | `fix.patch`, 27 lines |
| 8 | `git apply -R …/fix.patch` | 0 | product change reverted (`git status`: only the two test files modified) |
| 9 | `cmake --build build --target DeviceToolsTest -j4` (reverted) | 0 | `build-4-reverted.log` |
| 10 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (reverted) | **8** | `test-4-reverted-red.log`: same assertion, `Actual …: 0 / Expected …: 3` - the test fails without the product change |
| 11 | `git apply …/fix.patch` | 0 | product change restored |
| 12 | `cmake --build build --target zene DeviceToolsTest -j4` | 0 | `build-5-restored.log` |
| 13 | `ctest -R "^DeviceToolsTest$" --output-on-failure` | **0** | `test-5-restored-green.log`: `100% tests passed` |
| 14 | `cmake --build build --target DeviceToolsChainTest ClipEffectsTest ControlChainPresetTest -j4` | 0 | `build-6-family.log` |
| 15 | `ctest -R "DeviceTools\|ClipEffectsTest\|ControlChainPresetTest" --output-on-failure` | **0** | `test-6-family.log`: 4/4 passed (DeviceToolsTest, DeviceToolsChainTest, ClipEffectsTest, ControlChainPresetTest) |
| 16 | `ctest -R "^ControlReversibilityTranscript$" --output-on-failure` | **0** | `test-7-transcript.log`: passes; the socket transcript's per-parameter edge/refusal section (section E) still holds |
| 17 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gates-1.log`: every row PASS, `RESULT: PASS`, 3 changed files |
| 18 | the same, with this report in the tree | **0** | `gates-2.log`: every row PASS, `RESULT: PASS`, 4 changed files (see below) |

Gate table (`gates-2.log`, the run that includes this report; unpiped EXIT 0):

```
feature-check kads-new-p22-48 (base 3436a808b, 4 changed files; logs in .../build/feature-check)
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

## Callers and siblings (completeness)

- The only path into the changed handler is `ControlRegistry::dispatch` -> `runHandler`; nothing in
  the tree calls `plugin.param_set` internally. The GUI writes models directly, not through the
  command, so no GUI slider can now be refused for a value it legitimately produced (a slider's
  value is inside its own model's min..max by construction).
- The command's inverse transaction replays the model's `previous` value, which is a float the model
  itself held, so it is inside the range; undo/redo of a set is unaffected (`test-7`, and
  `ControlChainPresetTest`/`ClipEffectsTest` pass).
- Siblings in the same file: `plugin.param_get` only reads. Siblings of the same family that take a
  numeric value (`plugin.randomise`, `plugin.blend`) validate their own scalar first
  (`amountOf()` refuses a non-finite `amount`, `src/core/ControlCommandsDeviceParams.cpp:308-318`); the
  values they write are computed from the models' own values. `plugin.preset_load`,
  `plugin.state_load` and `chain.apply` restore whole state documents, not a ranged model value.
- The other two-comparison range checks in the command surface (`automation.add_point`,
  `automation.move_point`, `automation.write_to_end`, `automation.draw_shape`) were already written
  as "inside the range" by cluster new-p16-294; this file was the follow-up that report named
  (`docs/qwen-fixes-2026-10/cluster-new-p16-294.md`, "Other findings"). No other
  `> model->maxValue<float>()` check remains in `src/core/ControlCommands*`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-4-reverted-red.log` EXIT **8** (`Actual …: 0`, `Expected …: 3`). Restored:
  `test-5-restored-green.log` EXIT **0**. The first RED run before any fix (`test-1-red.log`, EXIT 8)
  shows the same assertion.
- **The test is deterministic.** No wall clock, no sleep, no thread. It injects the three
  non-finite doubles (`std::numeric_limits<double>::quiet_NaN()`, `±infinity()`) into the command's
  `value` argument and reads the value back through `plugin.param_get`; the fixture is the built-in
  amplifier loaded by name, and the test `QSKIP`s loudly if this build has no amplifier module (it
  did not skip here: `0 skipped` in `test-3-green-function.log`).
- **The fix is at the cause and complete.** The cause is the polarity of the range check in the
  handler that owns the value; it is now the same "inside the range" form the automation family
  uses, so NaN cannot pass any of the command surface's range checks. Every caller (the registry is
  the only one) and every sibling that can reach `setValue` with a command argument was walked -
  see "Callers and siblings" above.
- **No collateral damage.** The float conversion and the model's own min/max remain the authority,
  so the documented `0.1 == 0.1f` leniency is kept and finite values inside the range are accepted
  exactly as before (the new test proves a normal set still lands, `:421-422`). Old projects are
  untouched: no save/load format, no model range and no registration changed. One edge case does
  change message, not outcome: a NaN sent to a *boolean* parameter used to be refused by
  `booleanRefusal()` and is now refused by the range check first (still `invalid_args`, still
  nothing written); the fractional-boolean refusal (`0.5`) is unchanged and still says "not a
  boolean".
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED
  runs above are the proof the bug was present on this branch.

## Other findings

- `src/core/ControlCommandsDeviceParams.cpp:322-331` (`seedOf`) and
  `ControlCommandsMixer*.cpp` scalar readers were not audited here; only the `param_set` family in
  this cluster's scope was changed. `seedOf`'s own neighbour `amountOf` already guards `isfinite`.
- The command surface's schema `checkRange` (`src/core/ControlSchema.cpp:78-95`) also uses `<`/`>`,
  so a schema-level `minimum`/`maximum` cannot refuse a NaN either. No command in this group declares
  a numeric minimum on `value`, so it is not a live defect here; worth a look in its own finding.
