FIXED

# cluster new-p9-80 — Device IDs can change between listing and loading

Real, and fixed. A `dev-<n>` id that was handed out and then re-pointed at another
device by a catalogue refresh is now refused (typed `refused`) by every consumer,
instead of loading the device that took its place.

## The bug, at the cited lines

The catalogue is rebuilt on every query from the live plug-in directory
(`discoverCatalogue()`, `src/core/ControlDeviceCatalogue.cpp:287-311`, joined by
`controlVst3DeviceEntries`/`controlClapDeviceEntries`/… at `:305-309`), and an id
is resolved as `catalogue.at(index)` (`src/core/ControlDeviceCatalogue.cpp:328-355`).
`plugin.load` hands the client's string to that resolver (`src/core/ControlCommandsPlugin.cpp:312`),
`plugin.list` stamps the current index as the id (`:130`, `:145`), so after a refresh
`dev-11` can name a different class and `plugin.load` silently built that other device.
I reproduced exactly that before changing anything: with the regression in place and
the fix reverted, `plugin.load dev-11` (the id of `…/mda/Ambience`) **succeeded** and
loaded `…/mda/Bandisto` — see `test-9-red.log` and the RED step below.

## The fix

* **Record what is handed out.** `controlDeviceCatalogue()` (the one function every
  id producer calls: `plugin.list`, the device picker, the command form, preset and
  script lookups) now records the catalogue it returns
  (`src/core/ControlDeviceCatalogue.cpp:315-326`, `controlDeviceCataloguePublish` at `:356-361`,
  state at `:56-104`). The resolver uses the private `discoverCatalogue()` instead, so
  a load can never publish away the mismatch it is checking for.
* **Refuse a moved id.** `controlDeviceById()` compares the entry it resolves with the
  entry recorded at that index and, when they name different devices, fails with
  `refused` ("'dev-11' names 'X' (lv2) … and names 'Y' (lv2) now: the catalogue
  changed since that listing - call plugin.list again and load the id it returns"):
  `:350`, refusal at `:117-147`, identity compare at `:106-115`, published lookup at `:95-104`.
  An index beyond the recorded catalogue is refused the same way; a device that is
  simply gone keeps the existing typed `not_found` (`:338-344`).
* **No record, no check.** Before anything hands a catalogue out, an id resolves exactly
  as it did (a Lua script's own `dev-<n>` reference, a unit test). Where a listing did
  happen, the id is checked.
* Declarations: `include/ControlDeviceSupport.h:114-130` (publish + test seam).
* Registry: all eight `dev-<n>` consumers go through `controlDeviceById` and inherit the
  refusal — `plugin.load` (`src/core/ControlCommandsPlugin.cpp:312`), `plugin.organise`
  (`ControlCommandsPluginOrganise.cpp:69`), rack layers (`ControlCommandsRackLayers.cpp:165`),
  track presets (`ControlCommandsTrackPresets.cpp:126`), Lua (`ScriptDawEdit.cpp:169`),
  GUI plugin actions (`src/gui/ControlCommandsPluginActions.cpp:157`), effect rack
  (`src/gui/EffectRackView.cpp:263`), plus the tests. No command, schema, description or
  snapshot changed.

## The regression

Three slots in the existing catalogue test (`tests/src/core/ControlDeviceCatalogueTestParts2.h:268`,
`:297`, `:329`; declared at `ControlDeviceCatalogueTest.cpp:252`, `:257`, `:262`), driven through
`ControlRegistry::invoke` like any client:

| slot | drives | asserts |
|---|---|---|
| `staleIdIsRefusedAfterTheCatalogueChanges` | lists, swaps the two catalogue entries the id named, resolves the id the client holds | refused, `refused` kind, message names both devices |
| `staleIdCannotBeLoadedOntoATrack` | the same, then `plugin.load` with the held id on a track | not ok, `refused`, and the target is unchanged (chain size, instrument) |
| `unchangedIdsStillResolveAfterTheCatalogueChanges` | swaps devices *after* the held one, then resolves and loads `dev-0` | still resolves, `plugin.load` still succeeds |

The seam is `controlDeviceCatalogueSetSourceForTest()` (`include/ControlDeviceSupport.h:129-130`,
`ControlDeviceCatalogue.cpp:363-367`): the test injects the catalogue instead of the build's
discovery, so "the plug-in directory changed" is one list swap. No filesystem, no clock,
no sleep, no thread; the pair is chosen from the catalogue's own loadable devices of one
kind and format (an LV2 pair in this build, so the wrong-load half really instantiates:
`qInfo` in the log names `…/mda/Ambience` and `…/mda/Bandisto`). Cleanup is an RAII
guard, so a failed check cannot leave the injected catalogue behind.

## Commands run, with EXIT codes (all in `.../new-p9-80.r2/logs`)

```
cmake --build build --target ControlDeviceCatalogueTest zene -j4 > logs/build-8.log 2>&1
  -> BUILD_EXIT=0
./build/tests/ControlDeviceCatalogueTest staleIdIsRefusedAfterTheCatalogueChanges \
    staleIdCannotBeLoadedOntoATrack unchangedIdsStillResolveAfterTheCatalogueChanges > logs/test-7-green.log
  -> TEST_EXIT=0   ("Totals: 5 passed, 0 failed, 0 skipped")
ctest -R "^ControlDeviceCatalogueTest$" --output-on-failure (from build/tests) > logs/test-8-family.log
  -> CTEST_EXIT=0  ("1/1 Test #87 ... Passed", "100% tests passed")

# step 4b — prove the test catches the bug
git diff -- src/core/ControlDeviceCatalogue.cpp > logs/fix.patch
  -> PATCH_EXIT=0
git apply -R logs/fix.patch
  -> REVERT_EXIT=0
cmake --build build --target ControlDeviceCatalogueTest -j4 > logs/build-9-red.log
  -> RED_BUILD_EXIT=0
./build/tests/ControlDeviceCatalogueTest <the three slots> > logs/test-9-red.log
  -> RED_TEST_EXIT=2   ("Totals: 3 passed, 2 failed"; "plugin.load loaded
                        'http://drobilla.net/plugins/mda/Bandisto', the device that took the id of
                        'http://drobilla.net/plugins/mda/Ambience'")
git apply logs/fix.patch
  -> REAPPLY_EXIT=0
cmake --build build --target ControlDeviceCatalogueTest -j4 > logs/build-10-green.log
  -> GREEN_BUILD_EXIT=0
./build/tests/ControlDeviceCatalogueTest <the three slots> > logs/test-10-green.log
  -> GREEN_TEST_EXIT=0   ("Totals: 5 passed, 0 failed")

# neighbours that resolve or load dev-<n> ids
cmake --build build --target ControlDeviceVendorTest ControlHostedDeviceCatalogueTest \
    ClipEffectsTest ScriptDawBindingTest -j4 > logs/build-11-neighbours.log
  -> BUILD_EXIT=0
ctest -R "ControlDeviceVendorTest|ControlHostedDeviceCatalogueTest|ClipEffectsTest|ScriptDawBindingTest" \
    --output-on-failure (from build/tests) > logs/test-11-neighbours.log
  -> CTEST_EXIT=0   ("100% tests passed out of 4")

python3 .../feature_check.py <worktree> > logs/gates-1.log
  -> GATES_EXIT=0   (RESULT: PASS, 8/8 gates; complexity and file-length "no new item in your files")
```

An earlier RED run at the test-seam-only commit (`test-4-red-seam-only.log`, "Totals: 3 passed,
2 failed") is superseded by the 4b run above, which reverts the product diff from the committed
tree (`fix.patch`) rather than a hand-edited state.

## Test matrix

* **Normal path** — list, resolve, load `dev-0` after an unrelated refresh: resolves and loads
  (`unchangedIdsStillResolveAfterTheCatalogueChanges`).
* **Failure path** — the held id re-pointed: refused with `refused` and a message naming both
  devices (`staleIdIsRefusedAfterTheCatalogueChanges`); the command path refuses before it
  instantiates and the target is untouched (`staleIdCannotBeLoadedOntoATrack`).
* **Exhaustion / bounds** — malformed id: `invalid_args`; index past the current catalogue:
  `not_found`; index inside the current catalogue but past the recorded one: refused
  (`idMatchesPublishedCatalogue`, `:95-147`); a device that is gone never resolves to its
  successor.
* **Reconfiguration** — the refresh is the injected catalogue swap; the real discovery path is
  unchanged (`discoverCatalogue()` is the previous body of `controlDeviceCatalogue()`), and the
  earlier round's `catalogueOrderIsDeterministic` / `builtinDevicesAreListedWithTheirCatalogueFields`
  still pass in the family run.
* **Audio thread** — nothing added runs there. The catalogue is built and compared on the main
  thread (`ControlServer` is `QSocketNotifier`-driven) and on the Lua worker
  (`ScriptEngine.cpp:313-315`); the `std::mutex` guards a `QList` copy for those two threads and is
  never taken on a render path.
* **Platforms** — standard C++20 + Qt only (`std::mutex`, `std::lock_guard`, `QList`), no Qt-6-only
  API, no POSIX path assumption, no filesystem in the regression; the seam works when a build has
  no VST3/CLAP/LV2 fixture (this build's minimal 7-plugin catalogue is exactly that case).

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `RED_TEST_EXIT=2` (`test-9-red.log`: 2 failed, and the load really produced the wrong device)
  after `git apply -R logs/fix.patch` (`REVERT_EXIT=0`) and a rebuild; `GREEN_TEST_EXIT=0`
  (`test-10-green.log`: 5 passed, 0 failed) after `git apply logs/fix.patch` (`REAPPLY_EXIT=0`).
* **The test is deterministic.** The seam is `controlDeviceCatalogueSetSourceForTest()`, an
  injected catalogue source; "the directory changed" is one `QList` swap in the test, and the
  assertions are synchronous `ControlRegistry::invoke`/`controlDeviceById` calls. No clock, no
  sleep, no thread, no filesystem, no network; the swapped pair is chosen from the catalogue
  itself (`pairOfLoadableDevices`), not from the machine's plug-ins.
* **The fix is at the cause and complete.** The record is taken at the single hand-out point
  (`controlDeviceCatalogue()`), and the refusal at the single resolution point (`controlDeviceById()`),
  so all eight consumers are consistent: `plugin.load`, `plugin.organise`, rack layers, track
  presets, Lua (`ScriptDawEdit`), the GUI plugin actions, the effect rack, and the tests. Deriving
  an id from a catalogue and using it straight away (the picker, the command form, the
  name-to-id GUI resolver) cannot be refused, because that derivation hands the catalogue out
  first — checked by walking those call sites with fff.
* **No collateral damage.** The ids, their order, `plugin.list`'s shape, every schema, description
  and the commands snapshot are untouched; saved projects never store a `dev-<n>`
  (`src/core/ControlDeviceCatalogue.cpp:250-253`), so old projects load exactly as before. The
  refusal only fires for an id whose device moved since a catalogue was handed out; the
  "unchanged id" slot and the four neighbour families (vendor, hosted catalogue, clip effects,
  script DAW) prove legitimate ids still resolve and load. `ControlDeviceCatalogueTest` 1/1 and
  the neighbour set 4/4 pass.
* **The code/contract that shows it is a real bug (and what was false in round 1's claim).**
  Round 1 argued the index semantics were the published contract; the reviewer is right that a
  published description does not make a silent wrong load safe. The resolution is index-based
  (`src/core/ControlDeviceCatalogue.cpp:328-355`) and `plugin.load` reaches it with a client string
  (`src/core/ControlCommandsPlugin.cpp:312`); the RED run shows the wrong device loaded because of
  exactly that. The fix keeps the index semantics (so nothing else changes) and makes a moved id
  detectable and refused.
* **Siblings in the command files I changed** — I changed no command file: `plugin.list`,
  `plugin.load`, `plugin.organise` and the rest keep their ids, schemas and descriptions; the
  behaviour change is in the shared resolver they all call, so they are consistent by construction.

## Other findings

* In this minimal build (7 plug-in modules: clap/vst3/lv2 hosts, patman) `plugin.list` reports the
  LADSPA valid effects as `loadable: true` while `plugin.load` refuses them with `not_found`
  ("the ladspaeffect module is not in this build") — the LADSPA manager has the effects but the
  host module is not built. Pre-existing, unrelated to the stale-id path; not touched here.
* The round-1 report's FALSE-POSITIVE verdict is withdrawn; it is replaced by this file.
