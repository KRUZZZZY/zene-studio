FIXED

# Cluster new-p14-222 — configured plug-in paths cannot contain semicolons

Finding: configured plug-in folders were stored as one `;`-separated config
string and read back by splitting on `;`, so a legal Unix folder such as
`/home/me/plugins;legacy` was stored/read as two different paths and never
searched correctly.

## Verdict: REAL (evidence at base)

| Evidence | Where |
|---|---|
| `configured()` split the stored value on `;` | `src/core/PluginPaths.cpp:64-67` at base |
| `setConfigured()` joined the folders with `;` | `src/core/PluginPaths.cpp:69-78` at base |
| Contract stated the `;`-separated storage | `include/PluginPaths.h:35-37` at base |

## Fix

Store the folders as a compact JSON array and read that first; anything that
is not a JSON array is read as the legacy `;`-separated string, exactly as
before (`src/core/PluginPaths.cpp:51-78` (`decodeConfigured` /
`encodeConfigured`), `:96-110` (`configured` / `setConfigured`)). The header
contract was updated to match (`include/PluginPaths.h:35-38`). A JSON array
round-trips `;`, quotes and backslashes in a folder name; the cleaning in
`setConfigured()` (trim, drop empties, de-duplicate) is unchanged
(`src/core/PluginPaths.cpp:101-110`).

Callers and siblings checked: every caller goes through
`configured()`/`setConfigured()` — `plugin.paths_get` / `plugin.paths_set`
(`src/core/ControlCommandsPluginPaths.cpp:44-78`, including its undo lambdas
at `:74`), the VST3 scan (`plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:97-99`
via `searchDirs()`), LV2 start-up (`src/core/lv2/Lv2Manager.cpp` via
`PluginPaths.h`), and `searchDirs()` itself (`src/core/PluginPaths.cpp:130-143`).
No other code reads the raw `paths/*dirs` config keys (searched
`vst3dirs`/`clapdirs`/`lv2dirs`: only `PluginPaths.cpp`/`.h`). No control
command was added or changed, so the ControlCommandsSnapshot canary is
unmoved; `plugin.paths_set` undo stays the one step it already recorded.

Realtime: `PluginPaths` is control-thread only (header contract); nothing
that runs per audio period changed, and no allocation/lock/log was added to
an audio-thread path.

## Regression test

In the existing suite file `tests/src/core/DeviceOrganiserTest.cpp`
(new slots at `:110-143`; no new test file, no registration change —
`src/core/PluginPaths.cpp` and `include/PluginPaths.h` are already in
`tests/fork-sources.txt:2225` and `:1360`).

| Path | Slot | Assertion |
|---|---|---|
| normal | `semicolonPathsRoundTrip` (`:112-132`) | a real temp folder named `plugins;legacy` plus a path containing backslash, quote and `;` round-trip as exactly two paths; blank/duplicate inputs are still cleaned; `searchDirs()` returns the `;` folder first |
| reconfiguration / failure | same slot | `plugin.paths_set` replaces (not appends), `control.undo` restores the two paths, clearing gives an empty list |
| old data | `legacySeparatedPathsStillLoad` (`:135-143`) | a raw legacy config value `/old/a;/old/b` still loads as two paths |

No wall-clock timing, sleeps or races: the test drives the synchronous
`pluginpaths::` API and the synchronous `plugin.paths_set`/`control.undo`
commands and compares the returned lists immediately. `QTemporaryDir` is
the only fixture. `LMMS_PLUGIN_DIR` is never set.

## Commands and exit codes (from the logs in the run's log folder)

Initial RED (test added, product code untouched; one transient compile
error in the new test itself was fixed first: `build-1.log` EXIT=2,
`QCOMPARE` macro passed 3 arguments):

| Command | Exit | Log |
|---|---:|---|
| `cmake --build build --target DeviceOrganiserTest -j4` | 0 | `build-2.log` |
| `ctest -R DeviceOrganiserTest --output-on-failure` (from `build/tests`) | **8** — `FAIL! semicolonPathsRoundTrip ... Actual size: 4, Expected: 2` at `DeviceOrganiserTest.cpp:121` | `test-1.log` |
| `cmake --build build --target DeviceOrganiserTest -j4` (fix applied) | 0 | `build-3.log` |
| `ctest -R DeviceOrganiserTest --output-on-failure` | **0** | `test-2.log` |
| `cmake --build build --target zene -j4` (header changed, full rebuild) | 0 | `build-4.log` |

Procedure 4b (prove the test catches the bug), product files only:

| Command | Exit |
|---|---:|
| `git diff -- src/core/PluginPaths.cpp include/PluginPaths.h > .../logs/fix.patch` | 0 |
| `git apply -R .../logs/fix.patch` | 0 |
| `cmake --build build --target DeviceOrganiserTest -j4` | 0 (`build-5.log`) |
| `ctest -R DeviceOrganiserTest --output-on-failure` | **8** (`test-3.log`) |
| `git apply .../logs/fix.patch` | 0 |
| `cmake --build build --target DeviceOrganiserTest zene -j4` | 0 (`build-6.log`) |
| `ctest -R DeviceOrganiserTest --output-on-failure` | **0** (`test-4.log`) |

Sibling suite: `PluginScanCacheTest` was first run before its binary was
built (`test-5.log` EXIT=8, "Not Run" — not a code failure), then built
(`build-7.log` EXIT=0) and passed (`test-6.log` EXIT=0).

Gates: `python3 .../feature_check.py <worktree>` — EXIT=0, all gates PASS
(`feature-check-1.log`); re-run after this report was added, see Self-check.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES
  with it (exit codes).** Without the fix: `ctest -R DeviceOrganiserTest`
  gave EXIT=8, `Actual (configured(Clap)) size: 4, Expected (bothDirs)
  size: 2` (`test-1.log`, and again in the 4b revert run `test-3.log`
  EXIT=8). With the fix: EXIT=0 (`test-2.log`, `test-4.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.**
  It calls `pluginpaths::setConfigured`/`configured`/`searchDirs` and the
  synchronous control commands directly and compares exact `QStringList`
  values; the only fixture is a `QTemporaryDir` folder created with
  `mkpath` (`DeviceOrganiserTest.cpp:114-117`). No `QTest::qWait`, no
  threads, no injected timestamps needed.
- **The fix is at the cause and complete: every caller and sibling checked.**
  The cause was the `;` join/split pair in `PluginPaths.cpp`; both sides
  now use the JSON array (`:54-78`, `:96-110`). All callers
  (`ControlCommandsPluginPaths.cpp:44-78` incl. undo lambdas,
  `Vst3SubPluginFeatures.cpp:97-99` via `searchDirs`, `Lv2Manager.cpp`)
  go through that pair, and no code reads the raw config keys elsewhere.
  `plugin.paths_get`/`paths_set` schemas and result keys are unchanged.
- **No collateral damage.** Old saved config still loads: a non-JSON value
  is split on `;` exactly as before (`PluginPaths.cpp:72`), covered by
  `legacySeparatedPathsStillLoad`. Empty/unset values still give an empty
  list (`:56-57`; the pre-existing `theFoldersAreSetAndUndone` undo
  assertion still passes). No limit or new check was added; cleaning
  (trim/drop-empty/de-duplicate) is unchanged. Projects are untouched
  (this is config-file state, not project data). Sibling suite
  `PluginScanCacheTest` passes (`test-6.log` EXIT=0). Not verified here:
  a full XML save/reload cycle of a config containing the JSON form —
  reliance is on `ConfigManager`'s existing `QDom` attribute escaping
  (`src/core/ConfigManager.cpp:676-684`), the same way other JSON-in-config
  values are stored (`src/core/AudioIoSetup.cpp:83-87`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: verdict is
  FIXED, and the REAL evidence at base is quoted in the table above
  (`PluginPaths.cpp:64-78` at base).
- **Registration and gates.** No new product or test file, so no
  `fork-sources.txt`/`upstream-modifications.txt` change; the changed
  files were already registered (`tests/fork-sources.txt:2225`, `:1360`).
  `feature_check.py` EXIT=0 with every gate PASS (`feature-check-1.log`,
  re-run as `feature-check-2.log` after this report was written).

## Other findings

- None.
