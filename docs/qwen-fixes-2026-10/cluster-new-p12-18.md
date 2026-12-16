FIXED

# new-p12-18: `plugin.blend` does not blend every parameter as advertised

## Verdict evidence

REAL. `plugin.blend`'s loop reused `isSetting`, which rejects every model whose parent is an
`Effect` — the effect's own switch, mix and decay — while the command's description promises
"every parameter":

- `src/core/ControlCommandsDeviceParams.cpp:280-284` (before the fix): `isSetting` returned
  false for `qobject_cast<const Effect*>(model->parent()) != nullptr`.
- The same file, `plugin.blend` registration (`:450-451` after the fix): "Mix the two settings
  plugin.ab stored for an effect: every parameter set 'amount' of the way from slot A's value
  to slot B's".
- The excluded models are real stored parameters, not bookkeeping:
  `src/core/Effect.cpp:64-66` constructs `m_enabledModel` ("Effect enabled"),
  `m_wetDryModel` ("Wet/Dry mix") and `m_autoQuitModel` ("Decay"), all parented by the
  `Effect` itself.
- `plugin.ab` stores and recalls them: `parameterValues` in
  `src/core/ControlCommandsDeviceCopy.cpp:251-256` snapshots every
  `controlEffectParameters(effect)` value (which includes the three above,
  `src/core/ControlDeviceSupport.cpp:329-342`), and a recall restores the full settings
  document (`ControlCommandsDeviceCopy.cpp:353-361`, `controlRestoreEffectState`), whose
  generic part carries on/wet/autoquit (`src/core/Effect.cpp:111-115`).
- The sibling command states its exclusion explicitly and blend does not:
  `plugin.randomise` (`ControlCommandsDeviceParams.cpp:445-447`) says "The device's on/off
  switch, mix and decay stay", and the existing test
  `DeviceToolsTest::settingsAreRandomisedAndBlended` asserts the switch stays under
  randomise. That carve-out is randomise's contract and is unchanged here.

So if only the mix (say) differed between slots A and B, `plugin.blend` succeeded, wrote the
other parameters to the values they already had, and left the mix untouched.

Reproduced RED before the fix: with A = (Volume 100, mix 0, decay 1000) and
B = (Volume 200, mix 1, decay 3000), heard at (40, -0.5, 500), a 0.5 blend moved Volume to
150 but left the mix at -0.5 (log `test-2-red.log`, then `test-8-reverted.log`).

## Fix

`src/core/ControlCommandsDeviceParams.cpp`:

- Added `isBlendable` (`:292-295`): a parameter blend may change is any stored parameter
  except a tempo-synced knob's meter model child and a plug-in-declared read-only parameter
  (both already excluded by `isSetting`, for the same reasons: a meter follows the knob above
  it, and `plugin.param_set` refuses read-only parameters). The Effect-parent exclusion is
  dropped for blend only.
- `blend`'s loop (`:396`) now tests `isBlendable` instead of `isSetting`.
- `isSetting` and `plugin.randomise` are untouched: randomise still leaves the device's own
  switch, mix and decay alone, as its description promises. The regression test asserts this
  sibling guard explicitly.
- No command was added, removed or re-described, so the control-command snapshot does not
  move; no header changed; no saved data changes shape (A/B slots are session-only, and the
  values blend writes are the same values A/B recall already writes).

Boolean note: interpolating the on/off switch is the same arithmetic blend already applied
to plug-in boolean parameters (`AutomatableModel::castValue<bool>` rounds,
`include/AutomatableModel.h:209-213`); at amount 1.0 the result is exactly slot B's switch.

Realtime/undo: blend runs on the control thread and writes through the existing
`writeValues`/`writeModelsRecorded` path (one journalling undo step, no new allocation,
lock or logging on the audio thread). Writing the enabled model fires the same
`onEnabledChanged`/latency refresh `plugin.param_set` and `plugin.bypass` on that model
already fire.

## Regression test

`DeviceToolsTest::blendMovesTheEffectOwnedMixDecayAndSwitch`
(`tests/src/core/DeviceToolsTest.cpp:422-485`, declared at `:395`; synthetic device
`BlendTestEffect`/`BlendTestControls` at `tests/src/core/DeviceToolsTest.cpp:283-323`,
a controls-owned Volume parameter plus the generic effect models — following the
`NonFiniteParameterEffect` precedent in the same file, so the case needs no plug-in module
of the build and cannot skip; no `QSKIP`/`QEXPECT_FAIL` added). The definition sits in
`DeviceToolsTest.cpp` rather than `DeviceToolsTestParts1.h` because that header is at the
file-length ratchet (the same definition placed there failed the gate, see below).

The case drives the real commands end to end on a channel chain:

1. Store A (Volume 100, mix 0, decay 1000, on) and B (Volume 200, mix 1, decay 3000, on),
   set the heard state to (40, -0.5, 500), blend at 0.5, assert 150 / 0.5 / 2000.
2. One `control.undo` restores (40, -0.5, 500) — the blend is one undo step.
3. Store A on / B off for "Effect enabled", hear it on, blend at 1.0, assert off.
4. Sibling guard: `plugin.randomise` (amount 1, seed 7) leaves mix, decay and the switch
   exactly as they were.

Test matrix: normal path = steps 1 and 3; failure path (nothing stored, refused) is already
covered by `settingsAreRandomisedAndBlended` and the non-finite-amount cases in
`DeviceToolsChainTest::aNonFiniteNumberIsRefusedNotWritten`; exhaustion = not applicable
(no cap involved; the empty-models refusal at `ControlCommandsDeviceParams.cpp:402` is
unchanged); reconfiguration = step 4 (randomise's contract unchanged) plus the one-step
undo in step 2; audio thread = no new work there (see above; local TSan does not run on
this box, so this is by construction, not measured); platforms = no new files or APIs.

## Commands run (all output in the run log folder, unpiped)

RED (test written first, product untouched at that point):

- `cmake --build build --target DeviceToolsTest -j4 > .../logs/build-2-red.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R DeviceToolsTest -V > .../logs/test-2-red.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  FAIL at the mix assertion: `'std::abs(valueOf(QStringLiteral("Wet/Dry mix")) - 0.5) < 1e-3' returned FALSE`.

GREEN (after the fix):

- `cmake --build build --target DeviceToolsTest -j4 > .../logs/build-3-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R DeviceToolsTest -V > .../logs/test-3-green.log 2>&1; echo EXIT=$?` -> EXIT=0
  (24 passed, 0 failed, 0 skipped)
- `cmake --build build --target zene DeviceToolsChainTest DeviceAbUndoTest -j4 > .../logs/build-4-family.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'DeviceToolsChainTest|DeviceAbUndoTest' -V > .../logs/test-4-family.log 2>&1; echo EXIT=$?` -> EXIT=0
  (DeviceAbUndoTest 7 passed, DeviceToolsChainTest 13 passed)

4b proof that the test catches the bug (final test location; product patch only):

- `git diff -- src/core/ControlCommandsDeviceParams.cpp > .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `git apply -R .../logs/fix.patch; echo APPLY_R_EXIT=$?` -> APPLY_R_EXIT=0
- `cmake --build build --target DeviceToolsTest -j4 > .../logs/build-8-reverted.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R DeviceToolsTest -V > .../logs/test-8-reverted.log 2>&1; echo EXIT=$?` -> EXIT=8
  (23 passed, 1 failed: the same mix assertion)
- `git apply .../logs/fix.patch; echo APPLY_EXIT=$?` -> APPLY_EXIT=0
- `cmake --build build --target DeviceToolsTest DeviceToolsChainTest DeviceAbUndoTest zene -j4 > .../logs/build-9-final.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R 'DeviceToolsTest|DeviceToolsChainTest|DeviceAbUndoTest' -V > .../logs/test-9-final.log 2>&1; echo EXIT=$?` -> EXIT=0
  (24 + 13 + 7 passed, 0 failed)

Note: an earlier RED/GREEN pair (`test-1-red.log`/`test-3-green.log`) used the amplifier
module; that module is absent from this build's test plugin dir, so those cases skipped and
the test was rewritten on the synthetic device. The 4b pair above is the proof of record.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=1
  (first run: `FAIL file-length NEW: new file over 500 lines: tests/src/core/DeviceToolsTestParts1.h (528)`;
  fixed by moving the new test definition into `DeviceToolsTest.cpp`, leaving that header
  byte-identical to the base)
- Same command to `.../logs/gates-2.log` -> EXIT=0, RESULT: PASS (all 8 gates PASS, saved unpiped)

## Registration

Both changed files were already registered (`src/core/ControlCommandsDeviceParams.cpp` and
`tests/src/core/DeviceToolsTest.cpp` are in `tests/fork-sources.txt`); no new product or test
file was created, so no list entry changes. The gate run above confirms this
(`fork-sources PASS`, `all-sources-reproduce PASS`).

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes):
  reverted — `git apply -R .../logs/fix.patch` (EXIT=0), rebuild
  `.../logs/build-8-reverted.log` (EXIT=0), `ctest -R DeviceToolsTest -V`
  `.../logs/test-8-reverted.log` EXIT=8 (23 passed, 1 failed, the mix assertion);
  re-applied — `git apply .../logs/fix.patch` (EXIT=0), rebuild
  `.../logs/build-9-final.log` (EXIT=0), `ctest -R 'DeviceToolsTest|DeviceToolsChainTest|DeviceAbUndoTest' -V`
  `.../logs/test-9-final.log` EXIT=0 (24 + 13 + 7 passed, 0 failed).
- The test is deterministic: no wall-clock timing, sleeps or races. It drives the control
  commands synchronously (`plugin.param_set`, `plugin.ab`, `plugin.blend`,
  `plugin.randomise`, `control.undo`) on a synthetic device built by the test
  (`BlendTestEffect`, `tests/src/core/DeviceToolsTest.cpp:293-323`), with fixed parameter
  values and a fixed randomise seed (7); nothing is timed and no audio is rendered.
- The fix is at the cause and complete: `isSetting` had exactly two callers in
  `ControlCommandsDeviceParams.cpp` — `randomise` (kept, with its documented switch/mix/decay
  carve-out asserted by the new test's sibling guard and by the pre-existing
  `settingsAreRandomisedAndBlended`) and `blend` (now `isBlendable`, `src/core/ControlCommandsDeviceParams.cpp:292-295,396`).
  The tempo-meter and read-only exclusions shared with `plugin.param_set`
  (`src/core/ControlCommandsPluginParams.cpp:265`) are preserved for blend; the stored-value
  indexing (`a[k]`/`b[k]` over `controlEffectParameters`, `:384-399`) is unchanged, so
  plug-in parameters blend exactly as before (asserted: Volume 100/200 at 0.5 gives 150).
- No collateral damage: no limit or check was added (the empty-parameter refusal at
  `:402` is unchanged and now simply reached by fewer devices); no command, schema or saved
  format changed — A/B slots are session-only (`src/core/ControlCommandsDeviceCopy.cpp:30-31`)
  and blend writes the same model values a recall writes. Old projects load exactly as
  before (no serialisation touched). The family suites `DeviceToolsTest`,
  `DeviceToolsChainTest` and `DeviceAbUndoTest` pass (see above), and all gates pass
  (`.../logs/gates-2.log`, EXIT=0).
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable — the verdict is FIXED; the bug's
  evidence is the `isSetting` Effect-parent exclusion in the old blend loop against the
  "every parameter" description, cited at the top of this report.

## Other findings

- None fixed here. Unrelated: in this build the amplifier module is not available to the
  tests, so several pre-existing `DeviceToolsTest`/`DeviceToolsChainTest` cases skip; they
  ran (not skipped) once `zene` was built in the family run above.
