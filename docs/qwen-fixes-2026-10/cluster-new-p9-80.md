FIXED

# cluster new-p9-80 — Device IDs can change between listing and loading (round 3)

Real, and fixed at the cause. Round 2 *refused* a moved `dev-<n>` by comparing the resolved entry with a
published snapshot; the reviewer's checkpoint asked for the id itself to be stable. A `dev-<n>` is now the
number the process issued to a device's **identity**, from an append-only table, so a catalogue refresh can
neither re-point an id at another device nor renumber anything. `plugin.load dev-<n>` loads the device the id
was handed out for, or nothing.

## The bug, at the cited lines (before this round)

`controlDeviceCatalogue()` rebuilt the list from the live plug-in directory on every call and every emitter
stamped the **loop position** as the id (`plugin.list` `src/core/ControlCommandsPlugin.cpp:140`, the load
replies `:184` / `:247`, `ControlChainPresetSupport.cpp:529`, the GUI picker/command form), while
`controlDeviceById()` resolved `catalogue.at(n)`. So after an install/uninstall the id a client held named
another device. Round 2 only snapshot-compared at resolve time; ids still moved, a device that merely shifted
position lost its id, and the emitters still counted positions.

## The fix

* **Append-only identity table** (`src/core/ControlDeviceCatalogue.cpp`, `CatalogueState`, `identityKey()`,
  `numberCatalogue()`, `issuedDevice()`): mutex-guarded `issued` (n -> first entry seen) and `numbers`
  (identity key -> n). The identity is `format, name, file, label, uri, className, component, vst2Id` (what the
  round-2 `sameDevice()` compared; display name, kind and `loadable` are *reports about* a device, not
  identity). Two entries of one discovery that share every identity field get an occurrence ordinal so they keep
  two numbers, as they had two positions. Nothing is ever removed or renumbered.
* **`controlDeviceCatalogue()`** numbers every hand-out through the table (`ControlDeviceEntry::number`, new,
  `include/ControlDeviceSupport.h`); an unseen identity appends and takes the next n. A fresh process numbers the
  first catalogue in list order, i.e. exactly the ids earlier builds gave, so scripts/tests that name a `dev-<n>`
  without listing first keep working.
* **`controlDeviceById()`**: malformed id -> `invalid_args`; n the process never issued -> `not_found`; n issued
  to an identity the fresh discovery no longer holds -> `refused` (message names the device); otherwise the
  current entry found **by identity** and `*index` = its stable n. The round-2 published-snapshot code
  (`controlDeviceCataloguePublish`, `idMatchesPublishedCatalogue`) is deleted.
* **Every emitter reads the entry's number, never a loop position:** `plugin.list` / `controlDeviceJson(entry)`
  (signature lost its `index` argument), `plugin.load` / `plugin.replace` / `plugin.organise` replies (they take
  the index `controlDeviceById` returns), `controlChainPresetEntry()` and its message
  (`ControlChainPresetSupport.cpp:380-395`, so `controlApplyChainPreset`'s `device` ids and TrackPresets'
  results), Lua's name lookup (`ScriptDawEdit.cpp:164-179`), and the three GUI emitters that built ids from the
  list position: `src/gui/shell/DevicePicker.cpp` (`Row{entry.number,...}`), `src/gui/CommandFormFields.cpp`,
  `src/gui/ControlCommandsPluginActions.cpp` (`catalogueId`). Undo steps carry the `ControlDeviceEntry` itself
  (`journalEffectLoad`, `ControlStructuralSupport.cpp:769`), not an id, so they were already identity-based;
  `plugin.unload`'s undo note only says "the same dev-<n>".
* **Wording:** `plugin.list`'s description (`ControlCommandsPlugin.cpp:94-`) now says the id is "stable for the
  process" and "a catalogue selector ... a restart numbers the devices afresh" instead of "deterministic for the
  binary"; same in `ControlDeviceSupport.h` and `ControlChainPresetSupport.h`. Command ids/schemas are
  unchanged (`tests/control-commands-snapshot.py` compares ids only); no command was added.
* **Realtime:** nothing here runs on the audio thread. The mutex guards the table (main thread, Lua worker
  thread, the test thread's injected source) and is never taken in a render path. No TSan locally; the race
  argument is the single mutex around every read/write of `CatalogueState`, and discovery runs outside it.

## Persistence / compatibility

Saved projects never store a `dev-<n>` (a project stores the sub-plugin key), so old projects load as before.
Across a restart the numbering is rebuilt from the first catalogue of the process (the same order as before);
that was always the contract ("not a persisted project id") and is now stated.

## The regression

Five slots in the existing `tests/src/core/ControlDeviceCatalogueTestParts2.h` (declared in
`ControlDeviceCatalogueTest.cpp`), through `plugin.list` / `plugin.load` / `controlDeviceById` /
`controlChainPresetEntry` only (nothing the fix adds), with the deterministic seam
`controlDeviceCatalogueSetSourceForTest()` (no filesystem, clock, sleep or thread):

| slot | change between the listing and the load | asserts |
|---|---|---|
| `idStaysOnItsDeviceWhenTheCatalogueIsReordered` | two devices swap places | both held ids still resolve to their own device; a re-list reports the same ids |
| `idOfAnUninstalledDeviceIsRefusedNotRepointed` | the held device is removed | its id is `refused` (names it), the id of the device that moved up still resolves |
| `idOfAnUninstalledDeviceCannotBeLoadedOntoATrack` | same, through `plugin.load` | refused, chain/instrument unchanged; the other id still loads and the reply names it |
| `deviceInstalledLaterGetsAnIdNoDeviceHad` | a device is added first | new id not among earlier ids; old ids keep their devices; `dev-999999` is `not_found` |
| `presetDeviceReportsTheIdPluginListGave` | two devices swap places | `controlChainPresetEntry` reports the id `plugin.list` gave |

GUI collateral guard in `tests/src/gui/EffectRackAddTest.cpp`
(`pickerIdsNameTheirOwnRowAfterTheCatalogueChanged`): after a device is removed, each device picker row's id
resolves to that row's own device. `tests/src/gui/PluginShortcutsTest.cpp` used the list position as a dev id; it
now uses the entry's number. Screenshot of the driven picker (the test saves `picker.grab()` when
`ZENE_GUI_SHOT_DIR` is set): `logs/shots/picker-after-catalogue-change.png`, sha256
`649ba7d304ea4602424dedc425dafe21f39be3fa9691b922320cbf75593914d4`.

## Commands run, with EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-80.r3/logs`)

```
# GREEN (core + gui product change)
cmake --build build --target zene ControlDeviceCatalogueTest -j4 > build-g1.log                EXIT=0
ctest -R ControlDeviceCatalogue --output-on-failure > test-g1.log                               EXIT=0 (1/1 passed)
cmake --build build --target zene EffectRackAddTest PluginShortcutsTest DevicePanelTest CommandFormTest ClipEffectsDialogTest -j4 > build-h1.log   EXIT=0
ZENE_GUI_SHOT_DIR=.../shots ctest -R "EffectRackAddTest|PluginShortcutsTest|DevicePanelTest|CommandFormTest|ClipEffectsDialogTest" > test-h1.log  EXIT=0 (5/5)

# step 4b - whole product change reverted (fix.patch = git diff of the 9 product files, 492 lines)
git diff -- <9 product files> > fix.patch                    EXIT=0
git apply -R fix.patch                                       EXIT=0
cmake --build build --target ControlDeviceCatalogueTest ScriptEngineTest -j4 > build-r1.log          EXIT=0
ctest -R ControlDeviceCatalogueTest --output-on-failure > test-r1.log   EXIT=8  (16 passed, 5 FAILED - all five new slots:
     "resolvedName(pair.heldId): "" expected ...mda/Ambience", "'!before.contains(addedId)' ... took 'dev-0'",
     "loadedOther.ok FALSE ('dev-16' names ...Bandisto ... and names ... now)", "dev-16 expected dev-15")
git apply fix.patch                                          EXIT=0
cmake --build build --target zene ControlDeviceCatalogueTest ScriptEngineTest -j4 > build-r1g.log    EXIT=0
ctest -R ControlDeviceCatalogueTest --output-on-failure > test-r1g.log  EXIT=0  (passes)

# step 4b for the GUI emitters - only the 3 src/gui files reverted, core fix kept (fix-gui.patch)
git apply -R fix-gui.patch                                   EXIT=0
cmake --build build --target EffectRackAddTest -j4 > build-r2.log                                    EXIT=0
ctest -R EffectRackAddTest --output-on-failure > test-r2.log            EXIT=8  (8 passed, 1 FAILED:
     pickerIdsNameTheirOwnRowAfterTheCatalogueChanged: "the picker's id for row 'BassBooster' does not resolve:
     'dev-0' was issued to 'amplifier' (builtin), which the device catalogue no longer lists")
git apply fix-gui.patch                                      EXIT=0
cmake --build build --target zene EffectRackAddTest -j4 > build-r2g.log                              EXIT=0
ctest -R EffectRackAddTest --output-on-failure > test-r2g.log           EXIT=0

# wider family, final tree (twice)
cmake --build build --target <18 targets> -j4 > build-f1.log                                          EXIT=0
ctest -R "ControlDeviceCatalogue|ControlChainPreset|TrackPresetCommands|ReversibilityUndoDevice|DeviceMovesUndo|UndoHonesty|ScriptDaw|ScriptEngine|ControlDeviceVendor|ControlHostedDeviceCatalogue|ClipEffectsTest|PluginShortcuts|EffectRackAdd|DevicePanel|CommandForm|ClipEffectsDialog" > test-f1.log  EXIT=0 (25/25)
(same command) > test-f2.log                                                                           EXIT=0 (25/25)

python3 .../feature_check.py <worktree> > gates-1.log                                                  EXIT=0  (RESULT: PASS, 8/8)
```

## Test matrix

* **Normal path** — reorder keeps ids (`idStaysOnItsDeviceWhenTheCatalogueIsReordered`); the first catalogue of a
  process numbers in list order (everything that names a `dev-<n>` unlisted still passes: the 25-test family).
* **Failure path** — uninstalled device: `refused`, nothing instantiated (`...RefusedNotRepointed`,
  `...CannotBeLoadedOntoATrack`); id never issued: `not_found` (`deviceInstalledLater...`); malformed id:
  `invalid_args` (unchanged).
* **Exhaustion** — the table only grows by one entry per distinct device identity ever listed in the process.
* **Reconfiguration** — add / remove / reorder are the three injected catalogue changes; the real discovery path
  is unchanged (`discoverCatalogue()`).
* **Audio thread** — nothing added there (see above). **Platforms** — std C++20 and Qt only.

## Self-check

* **The regression test fails without the fix and passes with it.** Whole product change reverted:
  `test-r1.log` EXIT=8, all five new slots fail; re-applied: `test-r1g.log` EXIT=0. The test calls only API that
  exists on the round-2 branch (`controlDeviceById`, `controlChainPresetEntry`, the round-2 seam), so the red run
  builds and fails on its behaviour assertions. The GUI emitters have their own red/green (r2 EXIT=8 / r2g EXIT=0).
* **Deterministic.** Injected catalogue source, synchronous calls, no clock/sleep/thread/filesystem; the pair is
  chosen from the catalogue itself. The GUI test sets no timer.
* **Complete / siblings.** Every `dev-<n>` emitter and resolver was walked: `plugin.list`, `plugin.load`,
  `plugin.replace` (TrackPresets), `plugin.organise`, rack layers (`ControlCommandsRackLayers.cpp:165`, resolver
  only), chain presets, Lua, the effect rack (`EffectRackView.cpp:263`, resolver only), device picker, command
  form, the GUI plugin actions, `ControlCommandsDeviceTools.cpp:224` (resolves the console by identity),
  `ControlCommandsIdContract.cpp:124` (only counts entries).
* **No collateral damage.** Saved data unaffected; a fresh process's ids unchanged; command ids and schemas
  unchanged. The 25-test family passes twice.
* **Sibling commands in the command file I changed** (`src/gui/ControlCommandsPluginActions.cpp`:
  `shortcuts.bind_plugin`, `shortcuts.export`, `shortcuts.import`, `shortcuts.list`, `shortcuts.preset_apply`,
  `shortcuts.preset_list`, `shortcuts.reset`, `shortcuts.set`). Only two entry points there touch a `dev-<n>`:
  `catalogueId()` (behind `plugin.selected_load`) now answers the entry's stable number, and
  `shortcuts.bind_plugin` resolves the id through `controlDeviceById` (so a stale id is `refused`) and then stores
  the device's stable *key* (`pluginorganiser::keyOf`), never an id - `PluginShortcutsTest` asserts "a binding must
  not name the catalogue position" (`PluginShortcutsTest.cpp:361`) and passed in both family runs. The other six
  commands take shortcut ids / key strings and never read the catalogue, so they are not affected.
* **Round-2 point "the false-positive claim was wrong"** — accepted; verdict stays FIXED.

## Other findings

* `ScriptEngineTest` (`testInstrumentParameterReadWrite`, `ScriptEngineTest.cpp:645`) FAILED once, in the first
  group run (`test-g2.log`, "dummy" instead of "TripleOscillator", i.e. the `tripleoscillator` module did not load),
  before the later builds; it passed alone with the whole change reverted (`test-r1-script.log`), with it
  (`test-r1g-script.log`) and in both final family runs. I did not establish the cause (most likely a plug-in
  module not yet built at that moment); it does not touch the catalogue.
* The committed `tools/mcp-zene-control/zene_control/commands_snapshot.json` and `docs/CAPABILITIES-0.3.0.md` still
  quote the old plugin.list description ("deterministic for the binary"). The snapshot is regenerated from a live
  instance (`snapshot_commands.py`), not hand-edited; a follow-up regeneration will carry the new wording. Its
  canary compares command ids only, which did not change.
* In this minimal build `plugin.list` reports LADSPA valid effects `loadable: true` while `plugin.load` refuses them
  with `not_found` (the `ladspaeffect` module is not built). Pre-existing, untouched.
* Unverified here: Windows/macOS builds, the `au` / `vst2` catalogue paths (identity fields are included but no
  fixture exists in this build).

Delegation: Haiku ran every build and ctest (green runs, the two revert/re-apply experiments, the final 25-test
family twice) and reported exit codes and failing lines, which I checked against the logs; I designed and wrote
the fix and the tests, and wrote this report.
