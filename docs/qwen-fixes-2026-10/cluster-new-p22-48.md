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

Round 2 note (the send-back): round 1's regression test skipped when the built-in amplifier module
was absent (`if (amp.isEmpty()) { QSKIP(...) }`). That skip is **removed**. The test now builds its
own device (`NonFiniteParameterEffect`, `tests/src/core/DeviceToolsTest.cpp:248-282`) and puts it on
the channel's own chain, so it needs no module of the build and always asserts. The diff against the
base adds no `QSKIP` and no `QEXPECT_FAIL`
(`git diff 3436a808b6 -- tests/src/core/DeviceToolsTest.cpp tests/src/core/DeviceToolsTestParts1.h`
contains neither).

## Evidence (file:line, this tree)

Base `3436a808b6`, before the fix:

- `src/core/ControlCommandsPluginParams.cpp:269` (base):
  `if (static_cast<float>(value) < model->minValue<float>() || static_cast<float>(value) > model->maxValue<float>())`.
  For a NaN both comparisons are false, so the `return rangeRefusal(...)` at `:271` was skipped and
  `model->setValue(static_cast<float>(value))` at `:283` stored the NaN. Measured, not inferred:
  `test-1-red.log` shows `Actual (…errorKind): 0` (`Ok`) against
  `Expected (ControlErrorKind::InvalidArgs): 3`, at `tests/src/core/DeviceToolsTestParts1.h(417)`.
- Why the schema does not catch it first: the pre-handler check is
  `ControlRegistry::validateArgs(cmd->argsSchema, args)` (`src/core/ControlRegistry.cpp:255`), and
  the `value` property is a bare `numberProperty()` (`src/core/ControlVocabulary.cpp:80-83`). The
  type test is `typeMatches()`, `"number" -> value.isDouble()` (`src/core/ControlSchema.cpp:46-49`),
  and a `QJsonValue` holding a NaN *is* a Double (`isDouble()` true; the same measurement is
  recorded in `docs/qwen-fixes-2026-10/cluster-new-p16-294.md`). So the handler's range check is the
  only gate, and it was the one that let NaN through.

After the fix:

- `src/core/ControlCommandsPluginParams.cpp:267-276`: the value is converted once
  (`const float stored`, `:268`) and the check is
  `if (!(stored >= model->minValue<float>() && stored <= model->maxValue<float>()))` (`:273`). The
  float cast is kept, so the documented leniency ("0.1 is the minimum 0.1f, not below
  0.100000001") is unchanged; only the values that are *not inside* the range are now refused, and
  NaN is one of them because both comparisons fail. Same branch count as before (`!(a && b)` ==
  `a || b`), so the complexity gate sees no new item.
- `src/core/ControlCommandsPluginParams.cpp:287`: `model->setValue(stored)` writes exactly the value
  the range check admitted (same conversion, stated once).
- The refusal is the existing `rangeRefusal()` (`:187-195`), `invalid_args`, naming the model's own
  min/max - the same message and kind an out-of-range finite value gets, so no client contract
  changes shape.
- Regression test: `tests/src/core/DeviceToolsTestParts1.h:403-424`
  (`DeviceToolsTest::aNonFiniteParameterValueIsRefusedBeforeItIsStored`), declared at
  `tests/src/core/DeviceToolsTest.cpp:354-359`. The device is `NonFiniteParameterEffect`
  (`tests/src/core/DeviceToolsTest.cpp:248-282`): one `FloatModel` 0..200 named "Volume", appended
  to `channel(1)->m_fxChain` and addressed by `control::effectIdOf(effect)`, which is the `fx-<n>`
  `resolveControlEffect()` matches on (`src/core/ControlDeviceSupport.cpp:287-291`); its model is
  found the way a loaded device's is (`controlEffectParameters`, `src/core/ControlDeviceSupport.cpp:334-340`).
  The test sends NaN, `+inf` and `-inf` through `plugin.param_set` and requires `invalid_args` with
  `Volume` still 100 each time, then sets 40 and reads 40 back, so a refusal that was really the
  whole command failing would not pass.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal path | the new test sets `Volume` 40 inside 0..200 and reads it back (`DeviceToolsTestParts1.h:421-422`); `ClipEffectsTest` (`plugin.param_set` on a clip target, Panning -30) and `ControlChainPresetTest` (real loaded devices) pass | PASS (`test-6-family.log` EXIT 0) |
| failure path | NaN, `+inf`, `-inf` refused with `invalid_args`, model unchanged (`:412-419`) | RED before the fix (EXIT 8), GREEN after (EXIT 0) |
| exhaustion | not applicable: the command allocates no resource and the parameter list is the device's own; no cap is involved in this change | - |
| reconfiguration | the inverse transaction replays `previous`, the model's own float (`:290-310`), so undo of a set is unchanged; `ControlReversibilityTranscript` drives save/undo/redo around `param_set` | PASS (`test-7-transcript.log` EXIT 0) |
| audio thread | the handler runs on the UI thread (`ControlRegistry::runOnUiThread`, `src/core/ControlRegistry.cpp:219-230`); the diff adds two comparisons and no allocation, lock, wait, log or signal | reasoned; no audio-path code touched |
| platforms | only `float`/`double` comparisons; no Qt-6-only API, no POSIX-only code | builds here; no platform-specific code added |

## Changed files

Product (fork-owned; `tests/fork-sources.txt` already lists it - no list change):

- `src/core/ControlCommandsPluginParams.cpp`

Tests and docs:

- `tests/src/core/DeviceToolsTest.cpp` (the test's device + declaration)
- `tests/src/core/DeviceToolsTestParts1.h` (the test)
- `docs/qwen-fixes-2026-10/cluster-new-p22-48.md` (this report)

No new file, no new control command, no `ControlCommandsSnapshot` change, no CMake change, no
header/signature change (nothing to rebuild beyond `zene` and the test target).

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-48.r2/logs`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-48`. Builds ran
from the worktree, tests from `build/tests`. Since round 1 the branch was freshened onto
`050/m0-train-54` (`e95d266f0c`), so the product fix is already committed and the RED run is made by
reverse-applying the product diff.

| # | Command | EXIT | Log / result |
|---|---|---|---|
| 1 | `git diff 3436a808b6..HEAD -- src/core/ControlCommandsPluginParams.cpp > …/fix.patch` | 0 | `fix.patch`, 27 lines |
| 2 | `git apply -R …/fix.patch` | 0 | product change reverted; `git status` shows it modified |
| 3 | `cmake --build build --target DeviceToolsTest -j4` | 0 | `build-1-red.log` |
| 4 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (RED, no product change) | **8** | `test-1-red.log`: `FAIL! … Actual …: 0 Expected …: 3`, `Totals: 22 passed, 1 failed, 0 skipped` |
| 5 | `git apply …/fix.patch` | 0 | product change restored |
| 6 | `cmake --build build --target zene DeviceToolsTest -j4` | 0 | `build-2-green.log` |
| 7 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (GREEN) | **0** | `test-2-green.log`: `100% tests passed` |
| 8 | `./DeviceToolsTest aNonFiniteParameterValueIsRefusedBeforeItIsStored` | **0** | `test-3-green-function.log`: `PASS`, `Totals: 3 passed, 0 failed, 0 skipped` |
| 9 | `git diff 3436a808b6..HEAD -- …PluginParams.cpp > fix.patch; echo EXIT_save=$?` | 0 | `apply-reverse.log` |
| 10 | `git apply -R $L/fix.patch` | 0 | `apply-reverse.log` (`EXIT_reverse_apply=0`) |
| 11 | `cmake --build build --target DeviceToolsTest -j4` (reverted) | 0 | `build-3-reverted.log` |
| 12 | `ctest -R "^DeviceToolsTest$" --output-on-failure` (reverted) | **8** | `test-4-reverted-red.log`: same assertion, `22 passed, 1 failed, 0 skipped` |
| 13 | `git apply $L/fix.patch` | 0 | `apply-restore.log` |
| 14 | `cmake --build build --target zene DeviceToolsTest -j4` | 0 | `build-4-restored.log` |
| 15 | `ctest -R "^DeviceToolsTest$" --output-on-failure` | **0** | `test-5-restored-green.log`: `100% tests passed` |
| 16 | `ctest -R "DeviceTools\|ClipEffectsTest\|ControlChainPresetTest" --output-on-failure` | **0** | `test-6-family.log`: 4/4 passed |
| 17 | `ctest -R "^ControlReversibilityTranscript$" --output-on-failure` | **0** | `test-7-transcript.log`: 1/1 passed |
| 18 | `bash tests/fork-sources-gate.sh` | 0 | `gate-fork-sources.log` |
| 19 | `bash tests/all-sources-reproduce.sh` | 0 | `gate-all-sources-reproduce.log` |
| 20 | `bash tests/no-upstream-regression-gate.sh` | 0 | `gate-no-upstream-regression.log` |
| 21 | `tests/scripted/check-namespace` | 0 | `gate-check-namespace.log` |
| 22 | `bash tests/no-tautology-gate.sh` | 0 | `gate-no-tautology.log` |
| 23 | `python3 tests/doc-figures-gate.py` | 0 | `gate-doc-figures.log` |
| 24 | `PATH=<scratch venv>/bin:$PATH bash tests/complexity-gate.sh --check` | **0** | `gate-complexity.log`: `PASS (check mode: no regressions; baseline not written)`; no line names a file this branch changed |
| 25 | `bash tests/file-length-gate.sh --check` | **0** | `gate-file-length.log`: `PASS (check mode: no regressions)`, the 4 files over 500 are pre-existing and not mine |
| 26 | `python3 …/qwen/feature_check.py <worktree>` | **1 (blocked)** | `gates-1.log`: the tool cannot prepare its base listing - see "Gate blocker" below |

## Gate blocker (environment, not this change)

`feature_check.py` cannot finish in this lane. Its two SIMPLE rows are the same gates as rows 18-23
(they pass). Before printing its table it computes a base listing
(`feature_check.base_listings()`), and for this round's base it has no cached one:

```
bunny-guard: 'git -C …/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane
  File "…/qwen/feature_check.py", line 60, in base_listings
    subprocess.run(["git", "-C", str(tree), "checkout", "-q", "--detach", base], check=True)
subprocess.CalledProcessError: Command '[…]' returned non-zero exit status 97.
```

Reproduced with `gates-1.log` (unpiped EXIT 1). The base `23cd3568d9` is this round's freshen merge
of `050/m0-train-54`; round 1's base `3436a808b6` had a cache, so the same command passed then. The
tool needs `…/qwen/gate-baselines/23cd3568d9….json`; the lane guard refuses the `checkout --detach`
that would prepare it, and the cache directory is read-only for this lane
(`OSError: [Errno 30] Read-only file system` when a scratch script tried to write the file, see
`warm-baseline.log`; a direct probe, `touch …/qwen/gate-baselines/.probe-write`, answers
`touch: cannot touch …: Read-only file system`, EXIT 1). The ratchet semantics themselves are still
answered directly: both gates pass
and neither lists a single item in `src/core/ControlCommandsPluginParams.cpp`,
`tests/src/core/DeviceToolsTest.cpp` or `tests/src/core/DeviceToolsTestParts1.h` (rows 24-25), which
is exactly the filter `feature_check` applies (`item_file(l) in changed` and a key absent from the
base listing). The `lizard` binary the complexity gate needs is absent from the system python
(`pip install --user` is refused by PEP 668), so row 24 ran with a scratch venv
(`$TMPDIR/zene-r2-lizard`, installed for this run only; `venv-lizard.log`, `pip-lizard.log`).

The completion check reports that single row as its only FAIL (`submit-1.log`, unpiped EXIT 1):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p22-48.md
  PASS  tests added or changed - tests/src/core/DeviceToolsTest.cpp, tests/src/core/DeviceToolsTestParts1.h
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix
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
  (`amountOf()` refuses a non-finite `amount`, `src/core/ControlCommandsDeviceParams.cpp:308-318`);
  the values they write are computed from the models' own values. `plugin.preset_load`,
  `plugin.state_load` and `chain.apply` restore whole state documents, not a ranged model value.
- The other two-comparison range checks in the command surface (`automation.add_point`,
  `automation.move_point`, `automation.write_to_end`, `automation.draw_shape`) were already written
  as "inside the range" by cluster new-p16-294; this file was the follow-up that report named
  (`docs/qwen-fixes-2026-10/cluster-new-p16-294.md`, "Other findings"). No other
  `> model->maxValue<float>()` check remains in `src/core/ControlCommands*`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `test-4-reverted-red.log` EXIT **8** (`Actual …: 0`, `Expected …: 3`). Restored:
  `test-5-restored-green.log` EXIT **0**. The first RED run of this round, before restoring the
  product change, is `test-1-red.log` EXIT **8** with the same assertion.
- **The test is deterministic and cannot skip.** No wall clock, sleep or thread. It injects the
  three non-finite doubles (`std::numeric_limits<double>::quiet_NaN()`, `±infinity()`) into the
  command's `value` argument and reads the value back through `plugin.param_get`; the device is the
  test's own `NonFiniteParameterEffect` on the channel chain, so no module of the build is needed
  and there is no `QSKIP`: `test-3-green-function.log` reports `3 passed, 0 failed, 0 skipped`, and
  the same totals appear in the RED log (`22 passed, 1 failed, 0 skipped`). This is the round-2
  correction of the send-back: the added `QSKIP` line is gone, and
  `git diff 3436a808b6 -- tests/…` adds neither `QSKIP` nor `QEXPECT_FAIL` (checked this session).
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
- **Gates row in the completion check.** `submit-1.log` shows that row as the only FAIL
  (`RESULT: FAIL - 1 item(s) to fix`, EXIT 1), and `feature_check.py` cannot complete here for the
  environment reason given in "Gate blocker": its base-listing cache for `23cd3568d9` is missing,
  the lane guard refuses the `checkout --detach` it would use to build it (exit 97), and the cache
  directory is read-only (`warm-baseline.log`). All eight gates it aggregates were run directly:
  six SIMPLE rows EXIT 0 (rows 18-23), complexity EXIT 0 and file-length EXIT 0 (rows 24-25), with
  no item in any file this branch changed.

## Other findings

- `lizard` is not installed for the system python on this box (`python3 -c "import lizard"` fails;
  `pip install --user` is refused by PEP 668), so the complexity gate silently reports no
  regressions when run without it - the round-1 `feature_check` row passed for that reason
  (`build/feature-check/complexity.log` said "lizard is not installed"). The gate itself exits 2, so
  a CI run with the tool present is the real check.
- The `feature_check.py` base-listing cache cannot be populated from a Bunny lane: `worktree` and
  `checkout --detach` are denied by `bunny/shims/git`, and `qwen/gate-baselines/` is read-only.
  Every lane whose `FIX-BASE` moves to a new train tip will fail that step until the harness warms
  the cache.
- The command surface's schema `checkRange` (`src/core/ControlSchema.cpp:78-95`) also uses `<`/`>`,
  so a schema-level `minimum`/`maximum` cannot refuse a NaN either. No command in this group declares
  a numeric minimum on `value`, so it is not a live defect here; worth a look in its own finding.
