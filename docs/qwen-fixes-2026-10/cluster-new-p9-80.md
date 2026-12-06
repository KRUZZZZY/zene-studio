FALSE-POSITIVE

# cluster new-p9-80 — "Device IDs can change between listing and loading"

Finding: `src/core/ControlDeviceVst3.cpp:91-92`, `src/core/ControlDeviceClap.cpp:96-98`
— each catalogue query rescans the plug-in directory while `dev-<n>` addresses the current
catalogue index, so an ID a client holds can name a different device after the directory changes.

## Verdict and why

The mechanics the finding describes are what the code does, and I confirmed both halves this
session. They are also the *published contract* of the `dev-<n>` family, not a deviation from it:

* `plugin.list` — the command description a client reads before it ever asks for an ID — says the
  ID is an index and not an identity: "each with a dev-<n> id that is deterministic for the binary.
  dev-<n> is a catalogue index, not a persisted project id"
  (`src/core/ControlCommandsPlugin.cpp:96-97`).
* `control.id_contract` publishes the same classification as data, not prose: the `dev-` family is
  `persistence: "catalogue"`, `document: "not a document identity: build catalogue selector"`, and
  the whole surface reports `index_derived: 1`
  (`src/core/ControlCommandsIdContract.cpp:162-168`, `:174`).
* Resolution is exactly what that says: `controlDeviceById` builds the catalogue afresh and picks
  `catalogue.at(index)` (`src/core/ControlDeviceCatalogue.cpp:204-224`). Nothing anywhere stores a
  `dev-<n>`; it is a selector against the catalogue of the moment.
* Rebuilding is deliberate: the same file states the property it buys — "a VST3 class appears here
  exactly when the browser would offer it, and it disappears when the bundle does"
  (`src/core/ControlDeviceVst3.cpp:37-40`). A cached or frozen catalogue would break that, i.e. a
  "stable ID" fix would change behaviour outside the bug (definition of done 4).
* With the environment unchanged the catalogue is deterministic, which is the guarantee the
  product actually makes and tests: discovery walks `pluginpaths::searchDirs()` in list order and
  every directory through `QDir::entryInfoList` (name-sorted, no `QDir::Unsorted`), recursively
  (`plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:65-84`,
  `plugins/ClapEffect/ClapSubPluginFeatures.cpp:67-87`); built-ins are `std::sort`ed by name
  (`src/core/ControlDeviceCatalogue.cpp:100-105`); LADSPA comes from `getSortedPlugins()`
  (`:127-139`). `tests/src/core/ControlDeviceCatalogueTest.cpp:197-199` states the guarantee
  ("Two calls must agree") and `catalogueOrderIsDeterministic` asserts it
  (`tests/src/core/ControlDeviceCatalogueTestParts1.h`/`Parts2.h`), together with
  `builtinDevicesAreListedWithTheirCatalogueFields`, which asserts the entry at `dev-<n>` is the
  entry `plugin.list` published at `dev-<n>` — listing and loading cannot disagree inside one
  catalogue.
* The hazard cannot reach saved data: `dev-<n>` is never written into a project. The document
  stores the device's own key (`src/core/ControlDeviceCatalogue.cpp:250-253`: "what a saved project
  stores in the plug-in key"), and the stable-ids gate asserts the file carries no catalogue
  selector (`tests/control-stable-ids-slice2.py:4-8`, `:61-65`, `:245-265`).
* A client that does hold an ID across a rescan is not blind: `plugin.load` replies with the device
  it resolved and the module it loaded (`device`, `plugin`, `display_name` —
  `src/core/ControlCommandsPlugin.cpp:184-187` for an effect, `:247-250` for an instrument), so a
  mismatch is observable in the same reply.

The two fixes the finding proposes are both out of scope for a bug fix here:

1. "Keep IDs stable across catalogue refreshes" — this is the opposite of the documented promise
   that an uninstalled plug-in disappears from `plugin.list` (`ControlDeviceVst3.cpp:37-40`) and of
   the fact that the catalogue is derived from the live environment. It would also change what
   `plugin.load` accepts (entries that no longer exist).
2. "Reject stale IDs using a catalogue generation" — no generation exists anywhere in the tree
   (no `catalogueGeneration`/epoch symbol; a session-wide grep for one returns nothing), and the
   surface is stateless request/response: there is no per-client state in which to remember which
   catalogue a client saw. Making it work means a new field on `plugin.list`'s result and a new
   argument on `plugin.load` — a new client-visible handshake, i.e. a feature that moves the
   command surface (and its snapshot canary), which the brief forbids for a bug fix. The existing
   index contract already tells clients to re-list.

So the described behaviour is the intended, published contract; the finding's premise — that the
ID is promised to name one device for the life of a client — is not what the product promises.
Verdict: **FALSE-POSITIVE**. No product code changed.

## What I verified by running it

Two catalogue builds in one process agree, and `plugin.list` and `plugin.load` address the same
entry by index — the catalogue test family passes on this branch (exit 0, below). I did not try to
mutate the plug-in directory at runtime: the brief forbids setting `LMMS_PLUGIN_DIR` (it leaks into
`PluginScanCacheTest`), so the "environment changed" half is established from the code (index
resolution at `ControlDeviceCatalogue.cpp:204-224`; the fresh scan at
`ControlDeviceVst3.cpp:91-92`, `ControlDeviceClap.cpp:96-97`) rather than by driving a directory
change.

Siblings checked (all resolve `dev-<n>` through the one function, so the semantics are uniform and
none needs a change): `plugin.load` (`src/core/ControlCommandsPlugin.cpp:312`),
`plugin.organise` (`src/core/ControlCommandsPluginOrganise.cpp:69`), rack layer create
(`src/core/ControlCommandsRackLayers.cpp:165`), track-preset place
(`src/core/ControlCommandsTrackPresets.cpp:126`), the Lua `dev-<n>` reference
(`src/core/ScriptDawEdit.cpp:169`), the GUI plugin actions
(`src/gui/ControlCommandsPluginActions.cpp:157`) and the effect rack's device load
(`src/gui/EffectRackView.cpp:263`). Every one of them asks the catalogue of the moment.

## Commands run, with EXIT codes

```
cmake --build /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-80/build \
  --target ControlDeviceCatalogueTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?
  -> EXIT=0   (log ends: "Linking CXX executable ControlDeviceCatalogueTest", "Built target ...")

cd .../build/tests && ctest -R "^ControlDeviceCatalogueTest$" --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?
  -> EXIT=0   ("1/1 Test #87: ControlDeviceCatalogueTest ....... Passed 1.25 sec", "100% tests passed out of 1")

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-80 > .../logs/gates-1.log 2>&1; echo EXIT=$?
  -> EXIT=0   (RESULT: PASS; 8/8 gates PASS, complexity and file-length "no new item in your files")

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py \
  /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-80 new-p9-80 > .../logs/submit-1.log 2>&1; echo EXIT=$?
  -> EXIT=0   (RESULT: PASS - submit; no FAIL, and the same command re-run after the final commit
              passes too — both runs are in the log folder)
```

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-80.r1/logs`. The proof manifest is
`.../logs/proof.json`: three `code-reference` artifacts and the logs named above.

The very first `ctest` attempt (before I built the target) reported `***Not Run` with ctest exit 8
("Could not find executable .../build/tests/ControlDeviceCatalogueTest"); that run's log was
overwritten by the successful run above, so it is reported here from the session output only.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Not applicable in the usual sense: there is no product change, so there is nothing to revert —
  the closure is claim-only, and the check records it as such ("claim-only closure: independent QA
  must verify its cited code/contract"). What backs the claim is the existing regression the
  contract names: `ControlDeviceCatalogueTest` (which includes `catalogueOrderIsDeterministic` and
  `builtinDevicesAreListedWithTheirCatalogueFields`) passes on this branch, ctest exit 0, log
  `test-1.log`. I did not add a test, because the behaviour under test is the documented one and a
  test asserting "an index names another device after the directory changes" would assert the
  finding's premise, not a defect.
* **The test is deterministic: no wall-clock timing, sleeps or races.** `catalogueOrderIsDeterministic`
  builds `controlDeviceCatalogue()` twice in one process and compares size, name, format and kind;
  the seam is the catalogue function itself, a pure function of the loaded plugin descriptors, the
  fixed `pluginpaths::searchDirs()` list and the file system — no clock, no sleep, no thread.
  `builtinDevicesAreListedWithTheirCatalogueFields` compares `plugin.list`'s JSON against
  `controlDeviceById` for each built-in, also in-process and synchronous.
* **The fix is at the cause and complete: every caller and sibling checked.** No fix was made. The
  completeness check that matters for this verdict is that every consumer of a `dev-<n>` resolves
  it the same way; the eight call sites are listed above and all go through `controlDeviceById`
  (`src/core/ControlDeviceCatalogue.cpp:204`), the single resolution path, and the two readers that
  walk the list directly (`src/core/ControlCommandsDeviceTools.cpp:224`,
  `src/core/ControlChainPresetSupport.cpp:380`) match on the device's own identity, not on the
  index — consistent with the contract.
* **No collateral damage.** `git diff 8e48d6bd35..HEAD --stat` is this report only; no product
  file, no test and no gate was touched, so old projects and saved data load exactly as before.
  Nothing new runs on the audio thread, and no undo step or control command was added.
* **The code or contract that shows FALSE-POSITIVE.** `src/core/ControlCommandsPlugin.cpp:96-97`
  (published: "dev-<n> is a catalogue index, not a persisted project id"),
  `src/core/ControlCommandsIdContract.cpp:162-168` and `:174` (published: `dev-` is
  `persistence: "catalogue"`, `document: "not a document identity: build catalogue selector"`,
  `index_derived: 1`), and `src/core/ControlDeviceCatalogue.cpp:204-224` (resolution by index into
  the catalogue of the moment).

## Other findings

* Each catalogue query re-runs the VST3/CLAP directory walk, which opens every module to read its
  factory (`plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:94-118`,
  `plugins/ClapEffect/ClapSubPluginFeatures.cpp:89-115`). That is a cost on every `plugin.list` /
  `plugin.load`, not a correctness defect, and caching it would change the "disappears when the
  bundle does" property. Not changed here.
* `tests/src/core/ControlDeviceCatalogueTest.cpp:197-198` words the guarantee as "for the life of
  the binary", while the test compares two calls in one environment. The wording overstates what
  the test can see once the plug-in directory changes. Not changed here: the brief forbids editing
  an existing test outside a test-fix job.
