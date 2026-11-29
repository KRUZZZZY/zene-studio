FIXED

# Cluster 3823 - overwrite transaction advertised an unusable `chain.save` inverse

## Verdict: REAL

`src/core/ControlCommandsChain.cpp` `storeWriteTransaction` (existed branch, ~line 179) reported the
inverse of an overwriting `chain.save` as `{op: "chain.save", args: {name, note}}`.

- `chain.save` requires `target` and `name` (`ControlCommandsChain.cpp:301`, `argsSchema` required list),
  so replaying the advertised inverse is refused for the missing `target`.
- Even with a target, a re-capture writes the *current* chain, not the replaced revision.
- The real byte-restoring mechanism is the recorded action checkpoint: `storeWrite` captures the
  previous bytes (`ControlCommandsChain.cpp:160-161`) and `recordStoreWrite` (`:125-138`) puts them back
  through `controlWriteFileBytes`. That is what `control.undo` runs.

## Fix

`storeWriteTransaction` now advertises `op: "control.undo"` with empty args for the overwrite case, the
shape every other action-checkpoint transaction uses (`ControlCommandsAafImport.cpp:292-295`,
`ControlChordSupport.cpp:116`). The mechanism text and `reversible:true` are unchanged. The create case
(`chain.remove {name}`) was already a valid, replayable command and is untouched. No control command was
added; no audio-thread code is involved; the journaled undo step is unchanged (still one step).

## Regression test

`tests/src/core/ControlChainPresetTest.cpp`,
`anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes`: saves a preset, loads another
effect, overwrites, reads the recorded transaction (`stateOf("chain.save")`), asserts the inverse names a
registered command whose required args are all supplied, that it is `control.undo`, replays it as given,
and asserts the preset file bytes equal the pre-overwrite bytes.

The test needs a loadable effect, so the `amplifier` and `tripleoscillator` plugin modules had to be built
(`cmake --build build --target amplifier tripleoscillator`, EXIT=0). Without any plugin module the test
returns early with a `qWarning("... UNEXERCISED ...")` (the same pattern the file already uses for the
boolean-parameter check); it has no skip. On a host that cannot load modules the case is unexercised, not
skipped; I observed that outcome before building the modules (`test-red-direct.log`).

## Evidence (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3823.r1/logs)

| step | command | EXIT |
|---|---|---|
| plugins | `cmake --build build --target amplifier tripleoscillator -j4` (build-plugins.log) | 0 |
| RED build | `cmake --build build --target ControlChainPresetTest -j4` (build-red2.log) | 0 |
| RED run (no fix) | `cd build/tests && ./ControlChainPresetTest anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes` (test-red2.log) | 1 |
| GREEN build | `cmake --build build --target ControlChainPresetTest ChainPresetMenuTest -j4` (build-green.log) | 0 |
| GREEN run | same direct command (test-green-direct.log) | 0 (3 passed, 0 failed) |
| 4b revert | `git diff -- src/core/ControlCommandsChain.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build | `cmake --build build --target ControlChainPresetTest -j4` (build-red-proof.log) | 0 |
| 4b run, fix reverted | direct command (test-red-proof.log) | 1 |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build | (build-green-proof.log) | 0 |
| 4b run, fix applied | direct command (test-green-proof.log) | 0 |
| gates | `python3 .../feature_check.py <worktree>` (gates-1.log) | 0, RESULT: PASS |

RED failure message (test-red-proof.log): `'inverseArgs.contains(required.toString())' returned FALSE.
(the advertised inverse chain.save is missing the required argument 'target')`,
`ControlChainPresetTest.cpp(714)`. This is a behaviour assertion; the test uses only code that exists on
the branch base, so it builds with the fix reverted.

## Family run

`ctest -R "ControlChainPresetTest|ChainPresetMenuTest"` (test-green.log) exits 8: `ChainPresetMenuTest`
passes, and `ControlChainPresetTest` reports 26 passed, 1 failed. The failure is
`aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues` at line 592,
`QCOMPARE(loadEffects(source, 2, &ids), 2)` (actual 1). It fails while loading devices, before any
`chain.save` runs: this tree has only the `amplifier` module built, so only one effect is loadable. I did
not run it on the unmodified tree, so "environment, not the fix" rests on that reading of the assertion
and not on a baseline run. My new test and every other case in the file pass.

## Self-check

- Fails with the product change reverted, passes with it: red EXIT=1 (`test-red-proof.log`), green
  EXIT=0 (`test-green-proof.log`); see the table above.
- Deterministic: no timing, sleeps or threads. It uses a temporary working directory (`m_world`), a
  real file in that store, and replays the recorded transaction through the registry; the bytes compared
  are the file's own.
- Fix at the cause and complete: the only producer of this inverse is `storeWriteTransaction`
  (`ControlCommandsChain.cpp:177`, one caller at `:350`). `control.undo` takes no required arguments and
  is the same inverse other checkpoint commands advertise.
- No collateral damage: only the advertised `inverse` field of the in-memory transaction record changes.
  The recorded undo step, the file bytes written, saved projects and presets are untouched.
- Siblings in `ControlCommandsChain.cpp`/`ControlCommandsChainEdit.cpp`: `chain.list` and
  `chain.get_state` (read-only, no transaction) are unaffected. `chain.save`'s create branch advertises
  `chain.remove {name}`, which is replayable (`name` is its only required argument) and was left alone.
  `chain.rename`'s inverse (`chain.rename {name: to, to: old}`) is a valid replayable command. `chain.apply`
  (`ControlCommandsChainEdit.cpp:142`) and `chain.remove` (`:342`) advertise a command their own `note`
  admits is a redo / not the real inverse; that is the same class of defect, but outside this finding and
  is listed under Other findings rather than changed here. `chain.bypass_all`, `chain.clean`,
  `chain.copy` and `chain.receive` are not defined in the files I changed or read.

Delegation: Haiku ran the red build/test, the plugin build, and the green/proof cycle (build and test
commands, exit codes and log tails); I read the logs, wrote the test and the fix, and reviewed the diff.

## Other findings

- `chain.apply` (`ControlCommandsChainEdit.cpp:142`) advertises `chain.apply` and `chain.remove`
  (`:342`) advertises `chain.remove` of the already-removed preset as their inverse; replaying either does
  not restore the prior state (the real mechanism is `control.undo`).
- `aCapturedChainAppliesToASecondTrack...` needs two loadable effects and fails on a tree where only
  `amplifier` is built; it is environment-dependent and was not changed.
