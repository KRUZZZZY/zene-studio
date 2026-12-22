FIXED

# Cluster 4984: hosted effect presets share a directory across plugins

## Verdict

REAL. `resolveControlDevice` took a hosted effect's preset folder from the key's `plugin` attribute, which only the LADSPA host sets. Without it, the folder fell back to the host module's name, so every VST3 effect shared `vst3effect/` and every CLAP effect shared `clapeffect/`.

## Evidence (before the fix)

- `src/core/ControlDeviceState.cpp` before fe099a0083: `handle->folder = key.isValid() ? key.attributes.value("plugin") : handle->pluginName; if (handle->folder.isEmpty()) { handle->folder = handle->pluginName; }`.
- The VST3 key carries `file` + `class` (`src/core/ControlDeviceVst3.cpp:101-102,173-174`), and the CLAP key carries `file` + `id` + `name` (`src/core/ControlDeviceClap.cpp:108,181-183`). Neither key has `plugin`.
- The other hosts have the same problem: LV2 uses `uri` (`src/core/ControlDeviceHosted.cpp:133`), AU uses `component`/`name` (`ControlDeviceAu.cpp:129-130`), and VST2 uses `name`/`uniqueid` (`ControlDeviceVst2.cpp:132-136`).

## Fix

Round 1 (fe099a0083, already on the branch), in `src/core/ControlDeviceState.cpp`:
- A LADSPA key keeps its `plugin` label as the folder name.
- Any other key uses the first of `class`, `id`, `uri`, `component` or `name`. The folder is `<host module>-<percent-encoded identity>`; over 160 characters the name is cut and a SHA-1 suffix keeps it unique.
- A key with none of these (a built-in effect) keeps the module name.

Round 3 (this commit) adds a read-only fallback to the old shared folder, filtered by plugin identity, so presets saved before round 1 stay reachable:
- `include/ControlDeviceSupport.h:263-267`: `ControlDeviceHandle` gains `legacyFolder` (the key's `plugin`, else the module name; empty when it equals `folder`), `identityAttribute` and `identityValue`. Lines 298-309 declare `ControlPresetLocation`, `controlListDevicePresets` and `controlFindDevicePreset`.
- `src/core/ControlDeviceState.cpp:124-164`: `hostedIdentity` is split out of `hostedPresetFolder`. `noteLegacyFolder`, called at `:198`, fills the three new fields only when the folder actually changed. LADSPA effects, built-in effects and instruments therefore have no legacy folder, and their behaviour is unchanged.
- `src/core/ControlDeviceState.cpp:279-387`: `legacyPresetBelongs` accepts an old-folder file only when all of these hold:
  - its root is `zenepluginstate`;
  - its `plugin` attribute equals the descriptor name;
  - the `<key>` in its body carries the same identity attribute and value that the device's folder came from.

  Files without a key, with another plugin's key, or with unreadable XML are skipped. `controlListDevicePresets` reads the new user folder, then the new factory folder, then the old user and old factory folders. A same-named file in a new folder hides the old one, and old entries carry `"legacy": true`. `controlFindDevicePreset` searches in the same order.
- `src/core/ControlCommandsPluginPreset.cpp`:
  - `plugin.preset_list` and `findPreset` (used by `preset_load`) use the two helpers.
  - `userPreset` accepts a legacy user file for `preset_remove`, which deletes it; one undo writes it back.
  - `preset_rename` always renames into the device's own user folder, so renaming a legacy file moves it there; one undo moves it back.
  - `preset_save` is unchanged and always writes the new folder.
  - User files are never migrated in bulk.
- The `plugin.preset_list` description is updated in the registration and in `tools/mcp-zene-control/zene_control/commands_snapshot.json`. Command ids and schemas are unchanged, and no command was added.

Collateral: no project or document format changed. Presets saved under the old shared folder (`vst3effect`, `clapeffect`, `lv2effect`, ...) are still listed and loadable for the plug-in that wrote them, tagged `legacy`. They are no longer offered to other plug-ins of the same host, which is the bug. Folders for LADSPA effects, built-in effects and instruments are identical to before.

Realtime: all of this runs in control-command handlers on the main thread. Nothing touches the audio thread.

## Regression tests

`tests/src/core/ControlDeviceVendorTest.cpp`. The fixture points `ConfigManager` at a `QTemporaryDir` working directory, so the test writes no real user presets.
- Round 1 slots: `vst3ClassesDoNotShareAFolder`, `clapIdsDoNotShareAFolder`, `hostileIdentityStaysOneDirectory`, `longIdentityIsBoundedAndDistinct`, `ladspaAndBuiltinFoldersAreUnchanged`.
- Round 3 slots: `legacyPresetOfTheSamePluginIsListed`, `legacyPresetOfTheSamePluginIsLoaded`, `aSameNamedNewPresetHidesTheLegacyOne`, `renamingALegacyPresetMovesItIntoTheNewFolder`, `removingALegacyPresetDeletesIt`, `aBuiltinIsListedOnce`.
  - Each slot drives the real `plugin.preset_*` commands on the built-in amplifier, hosted under a `class` key on a track's effect chain.
  - The old `amplifier/` folder holds three files: the device's own state (`mine`), the state of another class (`other`) and a state with no key (`nokey`).
  - The test uses only API that exists on the base, so the red build compiles.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4984.r3/logs)

- `git diff -- include/ControlDeviceSupport.h src/core/ControlCommandsPluginPreset.cpp src/core/ControlDeviceState.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0
- RED build `cmake --build build --target zene ControlDeviceVendorTest -- -j4 > logs/build-red.log 2>&1` EXIT=0
- RED run `cd build/tests && ctest -R ControlDeviceVendorTest --output-on-failure > logs/test-red.log 2>&1` **EXIT=8**: `Totals: 11 passed, 4 failed`. The failures:
  - `legacyPresetOfTheSamePluginIsListed` at line 343: `mine.size()` is 0, expected 1.
  - `legacyPresetOfTheSamePluginIsLoaded` at line 356: "no preset 'mine' for plugin 'amplifier' (looked in .../presets/amplifier-Reverb%20A/, ...)".
  - `renamingALegacyPresetMovesItIntoTheNewFolder` at line 389 and `removingALegacyPresetDeletesIt` at line 404: "no user preset 'mine' for 'amplifier'".
  - `aSameNamedNewPresetHidesTheLegacyOne` and `aBuiltinIsListedOnce` are guards and pass both before and after the fix.
- `git apply logs/fix.patch` EXIT=0
- GREEN build `cmake --build build --target zene ControlDeviceVendorTest LibraryBrowserTest ControlRegistryTest ControlChainPresetTest ControlDeviceCatalogueTest ControlHostedBusLayoutTest -- -j4 > logs/build-green.log 2>&1` EXIT=0
- GREEN run `cd build/tests && ctest -R ControlDeviceVendorTest --output-on-failure > logs/test-green.log 2>&1` **EXIT=0**: 100% tests passed out of 1.
- Family run `ctest -R "ControlDeviceVendorTest|LibraryBrowserTest|ControlRegistryTest|ControlChainPresetTest|ControlDeviceCatalogueTest|ControlHostedBusLayoutTest" --output-on-failure > logs/test-family.log 2>&1` **EXIT=0**: 100% tests passed out of 6.
- Gates `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates.log 2>&1` EXIT=0, `RESULT: PASS`. All 8 rows pass: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your files").

Earlier rounds' proof of the per-plugin folder is in runs/4984.r1 and runs/4984.r2: the red run exited 8 with 4 slots failing, and the green run exited 0.

Not verified: a real VST3/CLAP/LV2 plug-in end to end (the tests host the built-in amplifier under a hosted-style key); the factory-folder legacy branch (the factory directory is read-only data and is not redirected in the test); the full ctest suite; TSan (not available on this box, and nothing here runs off the main thread).

Delegation: Sonnet wrote the regression slots first (red, `sonnet-test-1.log`) and then implemented the design I specified across the header, `ControlDeviceState.cpp`, `ControlCommandsPluginPreset.cpp` and the snapshot description. Haiku ran the reverse/red/apply/green sequence, the family run and the gates. I diagnosed the bug, designed the fallback, reviewed both diffs line by line and wrote this report and the commit.

## Other findings

- `controlRestoreEffectState` (`src/core/ControlDeviceSupport.cpp:513-560`) checks a hosted document's identity only through `hosted_id` (LADSPA `plugin`) and `hosted_uri` (LV2). A state file written for one VST3 class or CLAP id is therefore accepted by any other effect of the same host, for example through `plugin.state_load` with an explicit path. The legacy preset fallback filters by the embedded key, so it does not depend on this check. Follow-up proposal: compare the embedded `<key>`'s identity attribute (from the same `hostedIdentity` order) in `controlRestoreEffectState`.

## Self-check

- Red/green: with the three product files reverted (`git apply -R logs/fix.patch`), the red build exits 0 and the run exits 8. Four new slots fail on assertions about the reported behaviour: the legacy preset is not listed, loaded, renamed or removed. They are not compile errors, because the test uses only commands and functions that exist on the base. With the patch reapplied, the run exits 0.
- Deterministic: no timing, sleeps or threads. Files are written into a private `QTemporaryDir` preset tree that is cleared after every slot, and the assertions compare command results and file existence.
- No skips: the test contains no `QSKIP` or `QEXPECT_FAIL`.
- Cause and siblings:
  - The fallback lives in the one place that knows the old folder rule (`resolveControlDevice` → `noteLegacyFolder`).
  - Every consumer of the preset folder now goes through it: `preset_list`, `preset_load` (`findPreset`), `preset_remove` and `preset_rename` (`userPreset`).
  - `preset_save` intentionally writes only to the new folder.
  - All five identity attributes (VST3 `class`, CLAP `id`, LV2 `uri`, AU `component`, VST2 `name`) go through the same `hostedIdentity` helper.
- Collateral:
  - No saved-data format changed.
  - Folders for LADSPA effects, built-in effects and instruments are unchanged; `aBuiltinIsListedOnce` checks that a built-in's file is listed once, with no `legacy` tag.
  - Old files stay where they are until the user renames or removes them.
  - `ControlRegistryTest` and `LibraryBrowserTest`, which use the preset commands, pass.
- Complexity / length: the gates' complexity and file-length rows report no new item. `ControlDeviceState.cpp` is 490 lines and the test file is 440.
- Commands: no control command was added, and ids and schemas are unchanged; only the `plugin.preset_list` description text changed, matched in the offline snapshot.
- Realtime: nothing new runs on the audio thread.
- Registration: no new files. The fork-sources and no-upstream-regression gates pass.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict is FIXED; see Evidence for the defect at file:line.
