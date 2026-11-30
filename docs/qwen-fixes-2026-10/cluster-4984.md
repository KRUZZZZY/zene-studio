FIXED

# Cluster 4984: hosted effect presets share a directory across plugins

## Verdict

REAL. `resolveControlDevice` took a hosted effect's preset folder from the key's `plugin` attribute, which only the LADSPA host sets, and fell back to the host module's name otherwise.

## Evidence (before the fix)

- `src/core/ControlDeviceState.cpp:128-134` (HEAD before the fix): `handle->folder = key.isValid() ? key.attributes.value("plugin") : handle->pluginName; if (handle->folder.isEmpty()) { handle->folder = handle->pluginName; }`.
- The VST3 key carries `file` + `class` (`src/core/ControlDeviceVst3.cpp:101-102,173-174`); the CLAP key carries `file` + `id` + `name` (`src/core/ControlDeviceClap.cpp:108,181-183`). Neither has `plugin`, so every VST3 effect got `vst3effect` and every CLAP effect `clapeffect`.
- Siblings with the same defect: LV2 (`uri`, `src/core/ControlDeviceHosted.cpp:133`), AU (`component`/`name`, `ControlDeviceAu.cpp:129-130`), VST2 (`name`/`uniqueid`, `ControlDeviceVst2.cpp:132-136`).
- `handle.folder` feeds only `controlUserPresetDir` / `controlFactoryPresetDir` (`ControlDeviceState.cpp`, the two functions after `controlRestoreDeviceState`), used by `plugin.preset_*`.

## Fix

`src/core/ControlDeviceState.cpp`: new anonymous helpers `hostedPresetFolder` and `encodedPresetFolderName`.
- A key with a `plugin` attribute (LADSPA) keeps that name unchanged.
- Otherwise the first of `class`, `id`, `uri`, `component`, `name` gives the identity; the folder is `<host module name>-<percent-encoded identity>`. Percent-encoding is injective (distinct identities never share a folder) and removes `/`, so `..` or `a/b` cannot leave the presets directory (the host prefix also means a lone `..` is not a directory name).
- An encoded identity over 160 characters is cut and suffixed with a SHA-1 of the whole identity, so it stays within file-name limits and distinct.
- A key with none of those attributes (built-ins) keeps the module name, as before.

Behaviour change to note: presets a user already saved for a VST3/CLAP/LV2/AU/VST2 effect sit in the old shared folder (`vst3effect`, `clapeffect`, ...) and are not listed under the new per-plugin folder. Built-in and LADSPA effects and instruments are unchanged. No migration was added (outside the finding).

No audio-thread code, no control command and no schema was touched.

## Regression tests

`tests/src/core/ControlDeviceVendorTest.cpp` (an existing built target; the lane's build tree cannot be reconfigured, so a new test target could not be built here: `bunny-guard: configuring is the parent's job`, `logs/reconfigure.log`). Added slots: `vst3ClassesDoNotShareAFolder`, `clapIdsDoNotShareAFolder`, `hostileIdentityStaysOneDirectory`, `longIdentityIsBoundedAndDistinct`, `ladspaAndBuiltinFoldersAreUnchanged`. They host the built-in amplifier under a key carrying the attributes and go through the existing `resolveControlDevice` + `controlUserPresetDir`.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4984.r1/logs)

Run by the Haiku assistant; exit codes copied from its report and checked against the logs.

- `git diff -- src/core/ControlDeviceState.cpp > logs/fix2.patch` EXIT=0; `git apply -R logs/fix2.patch` EXIT=0
- RED build `cmake --build build --target ControlDeviceVendorTest -- -j4 > logs/build-red2.log 2>&1` EXIT=0
- RED run `cd build/tests && ctest -R ControlDeviceVendorTest --output-on-failure > logs/test-red2.log 2>&1` **EXIT=8**: 5 passed, 4 failed (`vst3ClassesDoNotShareAFolder` line 162, `clapIdsDoNotShareAFolder` 176, `hostileIdentityStaysOneDirectory` 195, `longIdentityIsBoundedAndDistinct` 207; first message path `.../presets/amplifier/` shows the shared folder). `ladspaAndBuiltinFoldersAreUnchanged` passes in both runs, as intended.
- `git apply logs/fix2.patch` EXIT=0
- GREEN build `cmake --build build --target zene ControlDeviceVendorTest -- -j4 > logs/build-green2.log 2>&1` EXIT=0
- GREEN run `ctest -R ControlDeviceVendorTest --output-on-failure > logs/test-green2.log 2>&1` **EXIT=0** (100% passed)
- Family: build `ControlDeviceCatalogueTest ControlChainPresetTest ControlHostedBusLayoutTest` EXIT=0; `ctest -R "ControlDeviceCatalogueTest|ControlChainPresetTest|ControlHostedBusLayoutTest|ControlDeviceVendorTest" > logs/test-family2.log 2>&1` EXIT=0, 4/4 passed.
- Gates: `python3 .../feature_check.py <worktree> > logs/gates-1.log 2>&1` EXIT=0, RESULT: PASS (all 8 rows PASS).

Not verified: a real VST3/CLAP plug-in end to end (the tests use the built-in amplifier under a hosted-style key); the full ctest suite; TSan (not available; nothing runs on the audio thread).

## Delegation

Delegation: Haiku ran the red/green builds and ctest runs and the family run (a first attempt failed because a new test target cannot be configured in this lane; the test was then moved into the existing target). I wrote the fix and tests and reviewed the logs.

## Other findings

None.

## Self-check

- Red/green: with `src/core/ControlDeviceState.cpp` reverted (`git apply -R logs/fix2.patch`) the test run exits 8 with 4 failing new slots (`logs/test-red2.log`); with the fix reapplied it exits 0 (`logs/test-green2.log`). The red build exited 0, so the red failure is a behaviour assertion, not a missing helper: the test only uses `resolveControlDevice`, `controlUserPresetDir` and `Effect::instantiate`, which exist on the base.
- Deterministic: no timing, sleeps or threads. The seam is the effect's own key: the built-in amplifier is instantiated under a key with fixed attributes (`class`, `id`, `plugin`), and the assertions compare strings returned by pure functions of that key.
- Cause and siblings: the cause is the single folder derivation in `resolveControlDevice`; both users of `handle.folder` (`controlUserPresetDir`, `controlFactoryPresetDir`) share it. The LV2, AU and VST2 hosts had the same defect (their keys carry `uri`, `component`, `name`) and are covered by the same helper; LADSPA (`plugin`) and built-ins/instruments take the unchanged path. `resolveControlDevice` callers (`ControlCommandsChain.cpp:110`, `ControlCommandsPluginPreset.cpp:97,126`, `ControlCommandsPluginState.cpp:91,169,272`, `ControlCommandsPorts.cpp:94`, `ControlDeviceState.cpp:201`) only read `pluginName`/`effect`/`folder` and need no change.
- Collateral: no project or saved-document format changes; the folder only addresses preset files. Presets already saved under the old shared folder (`vst3effect`, `clapeffect`, `lv2effect`, ...) are no longer listed for individual plug-ins (stated above, no migration added); LADSPA, built-in effect and instrument folders are identical to before (`ladspaAndBuiltinFoldersAreUnchanged`). The 160-character cut applies only to the new folder names, and a new name is never rejected.
- Not ALREADY-FIXED / FALSE-POSITIVE: verdict is FIXED, see Evidence.

## Round 2 re-verification (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4984.r2/logs)

Round 1 left the work committed (fe099a0083); round 2 re-ran the proof from scratch, run by me (the Haiku assistant was unavailable).

- `git diff fe099a0083~1 fe099a0083 -- src/core/ControlDeviceState.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0
- RED build `cmake --build build --target ControlDeviceVendorTest -- -j4 > logs/build-red.log 2>&1` EXIT=0
- RED run `cd build/tests && ctest -R ControlDeviceVendorTest --output-on-failure > logs/test-red.log 2>&1` **EXIT=8** (5 passed, 4 failed)
- `git apply logs/fix.patch` EXIT=0 (git status clean again afterwards)
- GREEN build `cmake --build build --target zene ControlDeviceVendorTest ControlDeviceCatalogueTest ControlChainPresetTest ControlHostedBusLayoutTest -- -j4 > logs/build-green.log 2>&1` EXIT=0
- GREEN run `ctest -R "ControlDeviceVendorTest|ControlDeviceCatalogueTest|ControlChainPresetTest|ControlHostedBusLayoutTest" --output-on-failure > logs/test-green.log 2>&1` **EXIT=0**, 4/4 passed
- Gates `python3 .../feature_check.py <worktree> > logs/gates.log 2>&1` EXIT=0, RESULT: PASS (8 rows)

Delegation: none this round, because Haiku was unavailable (account blocked); I ran the builds and tests myself.
