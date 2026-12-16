FIXED

# Cluster new-p11-60-port - preset folder names can escape the preset directory

## Verdict evidence (REAL, fixed)

- A device's preset folder is device-derived, attacker-shaped input:
  - a hosted effect's folder is the sub-plugin key's `plugin` label for LADSPA (raw, unencoded) or the host module name plus percent-encoded identity for other hosts (`src/core/ControlDeviceState.cpp:271-278`, `hostedPresetFolder`), with `pluginName` fallbacks at `src/core/ControlDeviceState.cpp:310-313` and `:319-326`;
  - an instrument's folder is its display name (`instrumentName()` at `src/core/ControlDeviceState.cpp:311-313`);
  - cluster 4984's legacy shared folder (`legacyFolder`, `noteLegacyFolder` at `:284-293`) is also concatenated into a preset path.
- Before this fix `controlUserPresetDir` / `controlFactoryPresetDir` were plain string concatenation (`ConfigManager` root + `handle.folder` + `'/'`). A LADSPA label such as `../../escape` therefore made `plugin.preset_save` create a directory and write the preset outside the user preset directory, and made `plugin.preset_load` / `plugin.preset_remove` / `plugin.preset_rename` read, delete or move files there. Cluster 4984's `legacyPresetDir` had the same raw concatenation.
- The empty directory also became the current directory: `QDir(QString())` is `QDir(".")`, and `QFileInfo::exists(QString() + fileName)` is relative to the process CWD, so an escaping folder that resolved to an empty directory let `plugin.preset_list` / `plugin.preset_load` list or load files from CWD.
- This round keeps cluster 4984's encoded non-LADSPA identity derivation and its legacy-preset identity filtering intact, and applies containment to all folder sources.

## The fix

- `src/core/ControlDeviceState.cpp:107-234` re-applies the traversal-faithful containment from `bcf696e2e6` onto this target:
  - `walkPresetPath` (`:170-192`) resolves component by component like the filesystem: a symlink component is replaced by its canonical target BEFORE any following `..` is applied (so `link/..` pops the symlink target's parent), a dangling/looping symlink fails closed, and non-existing components are plain names. `absolutePresetPath` does not lexically clean `..` first.
  - `presetBaseRoots` (`:199-210`) expands a Qt search-path base (`data:/presets/`) to one real root per registered search path, and `containedPresetDir` (`:217-234`) requires containment under EVERY root. `:/` resource bases keep a lexical check. A drive letter is not treated as an alias, and the path prefix handles `/`, `C:/` and `//server/share` (`:150-163`).
  - `isPresetSeparator` (`:116-123`) treats `\` as a separator only under `Q_OS_WIN32`; on Linux `Foo\Bar`, `..\outside` and `a\..\..\outside` remain single literal contained folder names.
  - Every contained folder keeps the byte-identical old concatenation `baseDir + folder + '/'` (`:234`), so presets saved before this check stay reachable.
  - `controlUserPresetDir` (`:398-401`), `controlFactoryPresetDir` (`:403-406`) and `legacyPresetDir` (`:413-419`) all delegate to `containedPresetDir`; `legacyPresetDir` also returns empty for an empty legacy folder.
- `presetFolderEscape` (`:423-433`) reports an escaping own folder or legacy folder as typed `InvalidArgs`; `controlCheckDevicePresetFolders` (`:518-521`) exports that check.
- `controlListDevicePresets` (`:523-535`) and `controlFindDevicePreset` (`:537-548`) call the check, skip empty roots (never pass `""` to `QDir`/relative path lookup), and only consult the legacy location when `legacyPresetDir` is non-empty/contained. `presetFiles` (`:459-463`), `appendLegacyPresets` (`:488-498`) and `legacyPresetLocation` (`:500-514`) also guard empty directories defensively. Existing old-signature calls (`controlListDevicePresets(handle)` / `controlFindDevicePreset(handle, fileName)`) remain source-compatible via the default `error = nullptr` and return empty on refusal.
- `include/ControlDeviceSupport.h:317-343` documents the empty-directory contract and declares the error-aware APIs.
- `src/core/ControlCommandsPluginPreset.cpp` propagates the typed refusal through every preset command:
  - `plugin.preset_list` (`:152-154`) calls `controlListDevicePresets(handle, &error)` and returns the InvalidArgs error.
  - `plugin.preset_save` (`:198-203`) calls `controlCheckDevicePresetFolders` and refuses before `mkpath`.
  - `plugin.preset_load` (`:269-274`, via `findPreset` at `:117-120`) returns the InvalidArgs error instead of building an empty path.
  - `plugin.preset_remove` and `plugin.preset_rename` share `userPreset` (`:336-343`), which checks folders and propagates `controlFindDevicePreset`'s error before removing/renaming.
- No command ids or schemas changed, no command was added, and no reversibility class changed (a refusal records no undo step). The GUI instrument preset save still opens the user's save dialog and is unchanged. Chain/export presets use fixed component names and `controlSafePresetName`, not `handle.folder`.

## Regression test

`tests/src/core/ControlDevicePresetDirTest.cpp` (new binary, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`, with the `amplifier` dependency and `LMMS_TEST_PLUGIN_DIR` convention of `ControlDeviceVendorTest`; `ControlDeviceVendorTest` and its cluster 4984 cases were not modified and still pass).

Test matrix and cases:
- Normal/contained path: `foldersInsideThePresetDirectoryAreUnchanged` (nested `a/b`, `a/../b`, `Foo..Bar`, `.`, empty folder) and `symlinkFollowedByDotDotInsideStaysAllowed`.
- Failure/traversal: `foldersEscapingThePresetDirectoryAreRefused` (own folder, pluginName fallback), `aSymlinkedFolderPointingOutsideIsRefused`, `symlinkFollowedByDotDotIsCheckedAsTraversed` (absolute, relative, dangling links), `backslashFolderFollowsTheHostSeparatorRule` (literal backslash folders on non-Windows), `legacyFolderTraversalIsNotRead` (legacy `../../outside` not listed/found), `ownFolderTraversalIsRejectedByEveryPresetCommand` (raw LADSPA label `../../escape`; all five commands return InvalidArgs and leave escape files untouched), `legacyFolderSymlinkEscapeIsRejectedByEveryPresetCommand` (legacy `amplifier` symlink to outside; all five commands return InvalidArgs), and `legacyFolderSymlinkEscape...` / `ownFolder...` cover the shared CWD/empty-root path with a `CurrentDirGuard` set to the temp world.
- Reconfiguration: `factorySymlinkPointingOutsideIsRefused` adds a factory search root at runtime via `QDir::addSearchPath("data", ...)`, checks a symlink in that root plus a clean folder, and restores previous search paths with an RAII guard.
- Exhaustion/fail-closed: dangling symlink refuses; empty roots are skipped by `presetFiles`/list/find; over-long identities remain covered by existing `ControlDeviceVendorTest::longIdentityIsBoundedAndDistinct`; no new allocation or unbounded loop is added.
- Audio-thread constraints: none of these functions run on the audio thread; all are control-command handlers and path helpers on the main thread. No locks, logging, signals or allocations were added to audio code.
- Platform build requirements: header-definition binding kept together (`include/ControlDeviceSupport.h` + `.cpp`); host-specific backslash handling and Windows drive/UNC prefix logic are compiled with the existing Qt APIs (`QDir::searchPaths`, `QFileInfo::isSymLink/canonicalFilePath`), Qt 5/6 compatible, no POSIX-only absolute-path test.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p11-60-port.r3/logs)

- RED test-first build: `cmake --build build --target ControlDevicePresetDirTest -j4 > logs/build-4-red.log 2>&1` EXIT=0; test: `cd build/tests && ctest -R '^ControlDevicePresetDirTest$' --output-on-failure > logs/test-2-red.log 2>&1` EXIT=8 (7 failures: own/factory traversal, symlink outside, symlink+`..`, factory search root symlink, legacy traversal, own-folder commands, legacy-symlink commands; `Totals: 5 passed, 7 failed`).
- Proof patch and reverse: `git diff -- include/ControlDeviceSupport.h src/core/ControlCommandsPluginPreset.cpp src/core/ControlDeviceState.cpp > logs/fix.patch` EXIT=0; `git apply -R logs/fix.patch` EXIT=0.
- RED with final product patch reverted: `cmake --build build --target zene ControlDevicePresetDirTest -j4 > logs/build-11-red-final.log 2>&1` EXIT=0; `cd build/tests && ctest -R '^ControlDevicePresetDirTest$' --output-on-failure > logs/test-8-red-final.log 2>&1` EXIT=8.
- Restore: `git apply logs/fix.patch` EXIT=0.
- GREEN: `cmake --build build --target zene ControlDevicePresetDirTest ControlDeviceVendorTest ControlDeviceCatalogueTest ControlHostedDeviceCatalogueTest ControlRegistryTest LibraryBrowserTest ControlChainPresetTest ControlHostedBusLayoutTest -j4 > logs/build-12-green-final.log 2>&1` EXIT=0; `cd build/tests && ctest -R '^ControlDevicePresetDirTest$' --output-on-failure > logs/test-9-green-final.log 2>&1` EXIT=0; family `ctest -R '^(ControlDevicePresetDirTest|ControlDeviceVendorTest|ControlDeviceCatalogueTest|ControlHostedDeviceCatalogueTest|ControlRegistryTest|LibraryBrowserTest|ControlChainPresetTest|ControlHostedBusLayoutTest)$' --output-on-failure > logs/test-10-family-final.log 2>&1` EXIT=0 (8/8 tests passed).
- Check-namespace after the literal `//` parser fix: `python3 tests/scripted/check-namespace > logs/check-namespace-1.log 2>&1` EXIT=0 (`0 errors`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-60-port > logs/feature-check-final.log 2>&1` EXIT=0:

```
feature-check kads-new-p11-60-port (base b3003349e, 8 changed files; logs in /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p11-60-port/build/feature-check)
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

- **Regression FAILS with product change reverted, PASSES with it:** RED run without the three product files: `build-11-red-final.log` build EXIT=0, `test-8-red-final.log` ctest EXIT=8. Restored with `git apply logs/fix.patch` (EXIT=0), same test `test-9-green-final.log` ctest EXIT=0. The test only calls APIs/signatures that exist on the base (`controlListDevicePresets(handle)` and `controlFindDevicePreset(handle, name)` are the old one/two-argument calls, and all command assertions go through the existing registry), so the reverted build compiles and the failure is an assertion failure, not a compile error.
- **Deterministic test:** no sleeps, timers, threads or wall-clock checks. All files live in a private `QTemporaryDir` working directory (`initTestCase` -> `ConfigManager::setWorkingDir`) cleared before each slot; symlinks are created deterministically in that temp tree (the standard `if (QFile::link(...))` platform guard is used only for the OS link primitive; on this Linux box all links succeed); current-directory and `QDir` search paths are mutated only behind RAII guards that restore them. Test has no `QSKIP`/`QEXPECTFAIL`.
- **Cause and completeness:** containment is centralized in `containedPresetDir`/`walkPresetPath` and applied at all three preset roots (`controlUserPresetDir`, `controlFactoryPresetDir`, `legacyPresetDir`). Every caller of those roots was checked: `controlListDevicePresets`, `controlFindDevicePreset`, `plugin.preset_list`, `plugin.preset_save`, `plugin.preset_load`, `plugin.preset_remove`, `plugin.preset_rename`. Other `plugin.*` commands (`plugin.load`, `plugin.param_*`, `plugin.state_*`) do not build preset paths from `handle.folder`; `plugin.state_*` takes an explicit user path by contract. Chain/export presets use fixed folders.
- **No collateral damage:** contained folders return exactly `baseDir + folder + '/'` (asserted by `foldersInsideThePresetDirectoryAreUnchanged` and `symlinkFollowedByDotDotInsideStaysAllowed`), `legacyPresetBelongs` identity filtering is unchanged, and legacy presets under contained folders remain listed/loaded/removed/renamed as proven by the untouched `ControlDeviceVendorTest` cluster 4984 slots (family EXIT=0). Only escaping folders are refused; no limit was added for legitimate callers. No project/document format changed.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; verdict is FIXED with the before-fix code evidence above.
- **Undo/realtime:** no new command, no reversibility class change, and no audio-thread code touched; preset commands run in control handlers on the main thread. A refused preset command records no undo step.
- **Gates:** `feature_check.py` output is recorded in `logs/feature-check-final.log` below with its unpiped EXIT code; all rows PASS. `submit_check.py` output is recorded in `logs/submit-check-final.log`.

## Other findings

- A symlink swapped into the preset tree between the containment check and the file operation is the usual check/use race any path validation has; this finding is the folder traversal contract, not TOCTOU hardening.
- A preset file that is itself a symlink inside a contained folder is out of scope of this folder-traversal finding.
