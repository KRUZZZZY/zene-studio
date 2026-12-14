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
(`cmake --build build --target amplifier tripleoscillator`, EXIT=0). The QA follow-up makes the test
fail explicitly if it cannot create a track or load an effect, rather than reporting an unexercised pass.

## Evidence (round 2; logs in /home/kruzzzzy/.config/kads/zene/state/runs/3823.r2/logs)

Round 1 was sent back because the test returned silently when no instrument/effect loaded. The test now
fails explicitly (`QVERIFY2(!source.isEmpty(), ...)`, `QVERIFY2(loadEffects(source, 1, &ids) == 1, ...)`
at the start of the test; commit 189274b113), so it cannot pass without exercising the overwrite and the
inverse. This round re-ran the whole cycle on that test.

| step | command | EXIT |
|---|---|---|
| plugins | `cmake --build build --target amplifier tripleoscillator bassbooster -j4` (build-plugins.log) | 0 |
| GREEN build | `cmake --build build --target ControlChainPresetTest ChainPresetMenuTest -j4` (build-green.log) | 0 |
| family | `cd build/tests && ctest -R "ControlChainPresetTest\|ChainPresetMenuTest" --output-on-failure` (test-green.log) | 0, 100% passed out of 2 |
| GREEN run | `cd build/tests && ./ControlChainPresetTest anOverwriteAdvertisesAReplayableInverseThatRestoresThePreviousBytes` (test-green-direct.log) | 0 (3 passed, 0 failed, 0 skipped) |
| 4b revert | `git diff 34b5e30a24 HEAD -- src/core/ControlCommandsChain.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build | `cmake --build build --target ControlChainPresetTest -j4` (build-red-proof.log) | 0 |
| 4b run, fix reverted | same direct command (test-red-proof.log) | 1 (2 passed, 1 failed) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build | (build-green-proof.log) | 0 |
| 4b run, fix applied | same direct command (test-green-proof.log) | 0 (3 passed, 0 failed) |

RED failure message (test-red-proof.log): `'inverseArgs.contains(required.toString())' returned FALSE.
(the advertised inverse chain.save is missing the required argument 'target')`,
`ControlChainPresetTest.cpp(711)`. A behaviour assertion; the test uses only code on the branch base, so it
builds with the fix reverted.

## Family run

With `bassbooster` also built, the family passes: both `ControlChainPresetTest` (including
`aCapturedChainAppliesToASecondTrackWithTheSameDevicesAndValues`, which needs two loadable effects) and
`ChainPresetMenuTest` pass. The earlier round-1 failure of that case was only a missing second effect module.

The regression needs a loadable instrument and a loadable effect module in `build/plugins` (the test's
`CMakeLists.txt` entry defines `LMMS_TEST_PLUGIN_DIR`). On a host where none can load, it fails loudly
instead of passing.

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

Delegation: Haiku (round 2) ran the plugin build, the green family run and the fix-reverted red/green proof cycle and reported exit codes and log tails; I verified them against the log files and wrote the report.

## Other findings

- `chain.apply` (`ControlCommandsChainEdit.cpp:142`) advertises `chain.apply` and `chain.remove`
  (`:342`) advertises `chain.remove` of the already-removed preset as their inverse; replaying either does
  not restore the prior state (the real mechanism is `control.undo`).
