FIXED

# Cluster new-p10-197: Huge or NaN integer-port metadata is converted unsafely

## Verdict: FIXED

The finding is real. Before the fix, `src/core/LadspaControl.cpp:71-76`
cast the plugin's integer/enum port bounds and default straight from
`LADSPA_Data` (float) to `int`, including the step expression
`1 + static_cast<int>( m_port->max - m_port->min ) / 400`, and
`LadspaControl::setValue` at original `src/core/LadspaControl.cpp:167`
cast its `_value` the same way. Those hints come from the LADSPA plugin
descriptor via `LadspaManager::getLowerBound/getUpperBound/getDefaultSetting`
(`src/core/LadspaManager.cpp:410-514`, returned unchecked) into
`port_desc_t::{min,max,def}` (`include/LadspaBase.h:72-75`) in
`LadspaEffect::pluginInstantiation` (`plugins/LadspaEffect/LadspaEffect.cpp:541-588`),
with no finiteness or range check anywhere on the path. A float-to-int
conversion of NaN, infinity, or a value outside the int range is undefined
behaviour in C++; on this x86-64 build it yields `INT_MIN`, which the RED
run below shows collapsing a huge port's range to
`[-2147483648, -2147483648]` and sending a huge `setValue` to the knob
minimum instead of the maximum.

## Fix

- `include/LadspaBase.h:64-84`: new `ladspaDataToInt(LADSPA_Data)` — NaN
  becomes 0, values at or beyond +/-2^31 (infinities included) clamp to
  `INT_MAX`/`INT_MIN`, everything else converts exactly as before. It is the
  one place the conversion now happens.
- `src/core/LadspaControl.cpp:69-90`: the Integer/Enum constructor case
  converts `max`, `min` and `def` through `ladspaDataToInt` and computes the
  step span from the clamped ints in 64 bits (absolute span, since
  `setRange` swaps an inverted pair anyway), so the subtraction cannot
  overflow either. The `setRange(max, min, step)` argument order and the
  integer `span/400 + 1` step formula are unchanged for in-range ports.
- `src/core/LadspaControl.cpp:173-177`: `setValue` for Integer/Enum converts
  through `ladspaDataToInt`; the FloatModel then clamps into the knob
  range as it always did.
- `plugins/LadspaBrowser/LadspaPortDialog.cpp:135,149,163` (sibling of the
  same pattern, found by searching for the other `static_cast<int>` on
  integer hint values): the displayed integer min/default/max now use
  `ladspaDataToInt`. After the fix the only remaining
  `static_cast<int>(...)` on a `LADSPA_Data` in the tree is the guarded one
  inside the helper itself.
- Toggled (`_value > 0.0f`, `static_cast<bool>`) and Floating/Time paths do
  no float-to-int conversion and are unchanged. No audio-thread, undo,
  command, or save-format behaviour changes: constructor and `setValue` run
  on the control thread, and saved projects store the FloatModel value,
  which for every in-range port is byte-identical to before.

Registration: `tests/src/plugins/LadspaControlIntBoundsTest.cpp` is added to
`tests/fork-sources.txt` and `tests/all-sources.txt` and registered last in
`tests/CMakeLists.txt`; `include/LadspaBase.h`, `src/core/LadspaControl.cpp`,
`plugins/LadspaBrowser/LadspaPortDialog.cpp` and `tests/CMakeLists.txt`
gained cluster entries in `tests/upstream-modifications.txt`.

## Regression test

`tests/src/plugins/LadspaControlIntBoundsTest.cpp` constructs real
`LadspaControl`s over hand-built `port_desc_t`s (normal: 0..10 def 3;
huge bounds +/-1e30; enum 0..3e9; NaN bounds/default; infinite bounds with
a 1e30 default; `setValue` with 1e30/-1e30/NaN/+inf on a -10..10 port) and
asserts the knob range, step, value and `control.value()`. Deterministic:
no timing, sleeps, races, or plugin `.so` involved. RED (before the fix,
`logs/test-1-red.log`, EXIT=8): the normal case passed and the five
huge/NaN/inf/setValue cases failed at their assertions with the UB result
`-2.147484e+09` in place of the clamped bound/value.

## Evidence

All commands run in the worktree; build/test logs are numbered files in the
run log folder. ctest was run from `build/tests`.

| Check | Command | EXIT |
| --- | --- | --- |
| RED build (test only, no fix) | `cmake --build build --target LadspaControlIntBoundsTest -j4 > .../logs/build-5-red.log 2>&1; echo EXIT=$?` | 0 |
| RED run | `ctest -R '^LadspaControlIntBoundsTest$' --output-on-failure > .../logs/test-1-red.log 2>&1; echo EXIT=$?` | 8 (5 assertion failures: huge bounds, enum bounds, NaN metadata, infinite bounds/huge default, setValue clamping) |
| GREEN build | `cmake --build build --target LadspaControlIntBoundsTest LadspaPortDialogTest zene -j4 > .../logs/build-6-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `ctest -R '^LadspaControlIntBoundsTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` | 0 |
| Family (first run, binaries not yet built) | `ctest -R 'Ladspa' --output-on-failure > .../logs/test-3-family.log 2>&1; echo EXIT=$?` | 8 (3 "Not Run" - executables not built in this lane; the 3 built ones passed) |
| Family targets built | `cmake --build build --target LadspaChannelCountsTest LadspaManagerTest LadspaDescriptionTest -j4 > .../logs/build-7-family.log 2>&1; echo EXIT=$?` | 0 |
| Family run | `ctest -R 'Ladspa' --output-on-failure > .../logs/test-4-family.log 2>&1; echo EXIT=$?` | 0 (6/6) |
| Step 4b patch capture | `git diff -- include/LadspaBase.h src/core/LadspaControl.cpp plugins/LadspaBrowser/LadspaPortDialog.cpp > .../logs/fix.patch; echo EXIT=$?` | 0 |
| Step 4b revert | `git apply -R .../logs/fix.patch; echo EXIT=$?` then rebuild `.../logs/build-12-revert.log` | apply 0, build 0 |
| Step 4b RED run | `ctest -R '^LadspaControlIntBoundsTest$' --output-on-failure > .../logs/test-9-revert.log 2>&1; echo EXIT=$?` | 8 (same 5 assertion failures, test reached its assertions - no build failure) |
| Step 4b restore | `git apply .../logs/fix.patch; echo EXIT=$?` then `cmake --build build --target LadspaControlIntBoundsTest LadspaPortDialogTest LadspaChannelCountsTest LadspaManagerTest LadspaDescriptionTest LadspaGlobalLinkTest zene -j4 > .../logs/build-13-restore.log 2>&1; echo EXIT=$?` | apply 0 (one pre-existing trailing-whitespace warning on the PortDialog def line), build 0 |
| Step 4b GREEN run (family) | `ctest -R 'Ladspa' --output-on-failure > .../logs/test-10-family-restore.log 2>&1; echo EXIT=$?` | 0 (6/6, includes LadspaControlIntBoundsTest) |
| Gates (first) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` | 1 (fork-sources/all-sources-reproduce: the new test file was untracked, so the recipe did not derive it) |
| Gates (files staged, then rerun) | same command, `.../logs/gates-2.log` | 0 (all 8 rows PASS, complexity and file-length "no new item in your files") |

Files committed: `include/LadspaBase.h`, `src/core/LadspaControl.cpp`,
`plugins/LadspaBrowser/LadspaPortDialog.cpp`, `tests/CMakeLists.txt`,
`tests/all-sources.txt`, `tests/fork-sources.txt`,
`tests/upstream-modifications.txt`,
`tests/src/plugins/LadspaControlIntBoundsTest.cpp`, and this report.

## Self-check

- Verdict evidence: REAL and FIXED. The unchecked casts were at
  `src/core/LadspaControl.cpp:71-76` and `:167` (pre-fix numbering, as the
  finding states); the RED runs (`logs/test-1-red.log`,
  `logs/test-9-revert.log`, both EXIT=8) show the resulting wrong ranges
  and values from the real `LadspaControl` class.
- The regression test FAILS with the product change reverted and PASSES
  with it: step 4b on the final code — reverting only the three product
  files via `logs/fix.patch` gives EXIT=8 at the behavioural assertions
  (`logs/test-9-revert.log`), restoring gives EXIT=0
  (`logs/test-10-family-restore.log`). The test does not reference
  `ladspaDataToInt`, so the revert is a runtime RED, not a compile failure.
- The test is deterministic: no wall-clock timing, sleeps or races. It
  injects its inputs directly as hand-built `port_desc_t` values (1e30,
  NaN via `quiet_NaN()`, infinities) into a real `LadspaControl` in the
  test thread and reads back the knob model synchronously.
- The fix is at the cause and complete: the single conversion point is the new helper in
  `include/LadspaBase.h:69`; every caller was checked — the constructor
  bounds/step/default, `setValue`, and the sibling display casts in
  `LadspaPortDialog.cpp` (found by searching for `static_cast<int>` on
  hint values; the only remaining such cast is the guarded one inside the
  helper). Toggled and Floating/Time paths perform no float-to-int
  conversion.
- No collateral damage: old projects and saved data still load as before,
  and no limit added here hits other callers that legitimately exceed it
  (out-of-range values clamp, they are not rejected). For in-range integer ports the conversion is
  identical (truncate toward zero, same step formula, same setRange order),
  proven by the normal-port case in the test and the 6/6 Ladspa family.
  No project/save format change; no new limit rejects legitimate callers —
  out-of-range values clamp to the int ends and then into the port's own
  range, which is the model's pre-existing clamping behaviour.
- Realtime/undo/commands: the change is in model construction and
  `setValue` (control thread) plus a dialog label; nothing allocates,
  locks, logs, or waits on the audio thread, and no control command was
  added. No `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*`,
  or `AudioEngine*` file was touched, so no state-sequence artifact applies.
- Gates: `feature_check.py` EXIT=0 with all rows PASS (`logs/gates-2.log`)
  after staging the new test file so the all-sources recipe derives it.
- ALREADY-FIXED/FALSE-POSITIVE item: not applicable — the verdict is
  FIXED on a real bug, evidenced by the pre-fix casts at
  `src/core/LadspaControl.cpp:71-76` and `:167` and the RED runs above.

## Other findings

- The Floating/Time branches of the same constructor pass float bounds
  straight to `FloatModel::setRange` with no finiteness check, so a NaN or
  infinite float hint can still produce a NaN/inf model range there. That
  is outside this finding (integer-port metadata) and was left unchanged.
