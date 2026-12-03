FIXED

# cluster gui-1203-session-load-a-chosen-plug-in-onto-the-s-3121c182d6f2 — LADSPA effects are listed as loadable without their host

## What the finding said

`plugin.list` offered every LADSPA effect as loadable, the Selected Track picker offered it,
and `plugin.load` then refused it with *"the LADSPA host plugin 'ladspaeffect' is not in this
build"* (`src/core/ControlDeviceHosted.cpp:84-89`). The reported line was
`src/core/ControlDeviceCatalogue.cpp:79`.

## Verdict: REAL

Before the change, `collectLadspaCategories()` passed a literal `true` as the loadable flag for
every LADSPA effect it found, without ever asking whether this build carries the one module that
instantiates them:

* `src/core/ControlDeviceCatalogue.cpp:82` (before): `addLadspaCategory(manager->getValidEffects(), QStringLiteral("effect"), true, kinds, loadableKeys);`
* `src/core/ControlDeviceHosted.cpp:83-90`: the loader's own answer for the same entry —
  `const QString host = QStringLiteral("ladspaeffect"); ... if (descriptor == nullptr) { *error = ... "the LADSPA host plugin 'ladspaeffect' is not in this build" ... }`.
* `src/core/ControlDeviceHosted.cpp:192-198`: `controlInstantiateDevice()` refuses an entry whose
  `loadable` is false, so the flag is the promise `plugin.load` is supposed to keep.
* The GUI reads that same flag and nothing else: `src/gui/shell/DevicePicker.cpp:82-83` greys and
  disables a non-loadable row, `src/gui/CommandFormFields.cpp:154` offers only `loadable` devices,
  `src/gui/EffectRackView.cpp:263-268` hands the picker's choice to `controlInstantiateDevice()`.

So the catalogue promised a load the loader refuses — exactly the observed sweep failure. The
LADSPA libraries the manager enumerates (`/usr/lib/ladspa/*.so`) are the box's, not the product's,
so a build without the `ladspaeffect` module still lists them.

Reproduced here this session, on the real binary (`logs/live-1..3.log`): with no `ladspaeffect`
module in `build/plugins`, `plugin.list {format: "ladspa"}` listed the eight LADSPA effects as
`loadable=true` — including `amp_stereo` (*Stereo Amplifier*), the device the sweep picked — while
`plugin.load` refused every one of them with the sentence above (the fresh red run of the new
regression test, `logs/test-1.log`, prints the refusal next to the flag).

## The fix

`src/core/ControlDeviceCatalogue.cpp:71-98`: the effects category is loadable only when this build
can instantiate the host module, through the same predicate `plugin.load` uses before it
instantiates (`controlPluginIsInstantiable`, `src/core/ControlDeviceSupport.cpp:196`):

```cpp
//! True when this build can instantiate the one module every LADSPA device is
//! hosted by ('ladspaeffect', ControlDeviceHosted.cpp's ladspaDeviceModule) -
//! the same check plugin.load makes before it instantiates.
bool ladspaHostIsBuilt()
{
	ControlResult ignored;
	return controlPluginIsInstantiable(QStringLiteral("ladspaeffect"), &ignored);
}
...
	const bool effectHostBuilt = ladspaHostIsBuilt();
	addLadspaCategory(manager->getValidEffects(), QStringLiteral("effect"), effectHostBuilt, kinds, loadableKeys);
```

Nothing else changes: the entries stay listed (the fork's rule is `loadable=false`, not hidden),
keep their place and their `dev-<n>` ids, and the other LADSPA kinds (Source/instrument, analysis,
other, invalid effects) were and still are `loadable=false`. The flag is now the loader's own
answer, so it cannot drift again when the host is absent.

No header, no new API, no new control command, no GUI file.

## Regression test

`tests/src/core/ControlHostedDeviceCatalogueTest.cpp` — the file that already owns "a hosted
catalogue entry meets a missing host" (its stand-in plug-in directory deliberately carries no
`ladspaeffect`, so `plugin.load` refuses LADSPA there). Two slots:

* `ladspaEffectsAreListedAsLoadableOnlyWithTheirHost()` — the valid LADSPA effect fixture must be
  discovered first (see below), then for every LADSPA effect entry: the module resolution
  `plugin.load` performs must fail typed (`NotFound`), and the entry must not be loadable; the other
  LADSPA kinds must stay not loadable.
* `pluginListOffersNoLadspaEffectWithoutItsHost()` — the surface the pickers read: every
  `plugin.list {format: "ladspa"}` row carries the catalogue's flag, the fixture's row is there, and
  no effect is offered as loadable.

Neither has a skip.

### Round 2: the fixture, so the regression cannot pass vacuously

Round 1's version iterated whatever LADSPA effects the machine happened to have, so a machine with
none (or `LMMS_EXCLUDE_LADSPA='.*'`) satisfied it without exercising a single entry: on the review's
box that run exited 0 with 0 LADSPA effects. QA supplied the missing input in `0019f3fb8e`
(`catalogue_ladspa_fixture`, built from the existing `tests/src/plugins/PartialInitFailureLadspa.cpp`
— one audio in, one audio out, `LADSPA_PROPERTY_HARD_RT_CAPABLE`, i.e. the shape `Ladspa2LMMS`
classifies as a *valid effect*, `src/core/Ladspa2LMMS.cpp:47-59`), and this round turns it into a
requirement instead of a background detail:

* `initTestCase()` puts the fixture's directory on `LADSPA_PATH` before `Engine::init()`
  (`src/core/LadspaManager.cpp:55-56` appends it to the scan list), so the fixture is scanned on a
  machine with no LADSPA libraries at all.
* `ladspaEffectsAreListedAsLoadableOnlyWithTheirHost()` now asserts `fixtureIsAValidLadspaEffect()`
  **before** any regression assertion - the label must be in the manager's own `getValidEffects()`
  list, the exact category the loadable flag is about - and asserts again that the fixture is one of
  the catalogue's LADSPA effects. `pluginListOffersNoLadspaEffectWithoutItsHost()` requires exactly
  one fixture row in the listing. Both messages say "so this regression would prove nothing" when
  the fixture is missing, so a vacuous run fails instead of passing.
* With the host absent and only the fixture scanned
  (`LMMS_EXCLUDE_LADSPA='/usr/.*'`), the green run reports
  `catalogue: 1 LADSPA effect(s), none loadable without the LADSPA host`, and the red run fails on
  `LADSPA effect 'partial_init_failure' (Partial initialization failure fixture) is listed as
  loadable …` - the fixture alone carries the regression (`test-5.log`, `test-6.log`, `test-7.log`).
* The review's own control now does what it should: `LMMS_EXCLUDE_LADSPA='.*' ctest -R
  ControlHostedDeviceCatalogueTest` fails (`test-9.log`, exit 8) with
  `the valid LADSPA effect fixture 'partial_init_failure' (…/libcatalogue_ladspa_fixture.so) was not
  discovered, so this regression would prove nothing`, where round 1 exited 0.

## Commands and exit codes (round 1 in `…gui-1203-….r1/logs`, round 2 in `…gui-1203-….r2/logs`)

| # | command | exit |
|---|---------|------|
| 1 | `cmake --build build --target ControlHostedDeviceCatalogueTest -j4` (`build-1.log`) | 0 |
| 2 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-1.log`) — RED, both new slots fail | 8 |
| 3 | `cmake --build build --target zene ControlHostedDeviceCatalogueTest -j4` (`build-2.log`) | 0 |
| 4 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-2.log`) — GREEN | 0 |
| 5 | `build/tests/ControlHostedDeviceCatalogueTest ladspaEffectsAreListedAsLoadableOnlyWithTheirHost pluginListOffersNoLadspaEffectWithoutItsHost` (`test-3.log`) — 4 passed, 0 failed, 0 skipped | 0 |
| 6 | `git diff -- src/core/ControlDeviceCatalogue.cpp > .../logs/fix.patch` (`fix.patch`, 39 lines) | 0 |
| 7 | `git apply -R .../logs/fix.patch` | 0 |
| 8 | `cmake --build build --target zene ControlHostedDeviceCatalogueTest -j4` (`build-3.log`) | 0 |
| 9 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-4.log`) — must fail, and does: `'!entry.loadable' returned FALSE (LADSPA effect 'amp_mono' …)`; 2 failed | 8 |
| 10 | `git apply .../logs/fix.patch` | 0 |
| 11 | `cmake --build build --target zene ControlHostedDeviceCatalogueTest -j4` (`build-4.log`) | 0 |
| 12 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-5.log`) — must pass, and does | 0 |
| 13 | `cmake --build build --target ControlDeviceCatalogueTest -j4` (`build-5.log`) | 0 |
| 14 | `cd build/tests && ctest -R Catalogue --output-on-failure` (`test-6.log`) — 2/2 pass | 0 |
| 15 | `cd build/tests && ctest -R Lv2InstrumentKeyRegressionTest --output-on-failure` (`test-7.log`) | 0 |
| 16 | `build/tests/ControlDeviceCatalogueTest` (`test-8.log`) — 16 passed, 0 failed, 0 skipped | 0 |
| 17 | `cmake --build build --target ladspaeffect -j4` (`build-6.log`) — the host module, for the live check below | 0 |
| 18 | `QT_QPA_PLATFORM=offscreen python3 logs/live-ladspa-list.py build/zene` with no host module (`live-2.log`) — 8 effects, every `loadable=False` | 0 |
| 19 | same driver after #17 (`live-3.log`) — every effect `loadable=True`; `plugin.load dev-9 on trk-9 -> ok=True {'plugin': 'ladspaeffect', 'id': 'fx-10', 'index': 0}` | 0 |
| 20 | `cd build/tests && ctest -R Catalogue --output-on-failure` after #17 (`test-9.log`) — 2/2 pass | 0 |
| 21 | `build/tests/ControlHostedDeviceCatalogueTest ladspaEffectsAreListedAsLoadableOnlyWithTheirHost` after #17 (`test-10.log`) — 3 passed | 0 |
| 22 | `python3 .../qwen/feature_check.py <worktree>` (`feature-check-1.log`) — `RESULT: PASS` | 0 |

Steps 6-12 are the required red/green proof that the test catches the bug: with only the product
hunk reversed (`git apply -R`, exit 0) the rebuilt test fails (exit 8); with it re-applied
(exit 0) and rebuilt it passes (exit 0).

Step 19 is the no-collateral-damage proof on the running product: with the host module present the
catalogue is exactly what it was before the fix (every LADSPA effect loadable), and the sweep's own
user story now completes — the listed *Stereo Amplifier* (`dev-9`) loads into the selected track's
chain as `fx-10` through `ladspaeffect`.

The first live attempt (`live-1.log`, exit 1) is a scratch-driver mistake, not a product result: the
driver sent a string request id, the server answered `request 'id' must be an integer` with `id:-1`,
and the harness discarded that reply. The driver now sends an integer id.

### Round 2 runs (logs in `…gui-1203-….r2/logs`; the round-1 logs above are in `…r1/logs`)

The round-2 patch is taken from the branch base, because the product fix is already committed:
`git diff 8e48d6bd35 -- src/core/ControlDeviceCatalogue.cpp > …/r2/logs/fix.patch` (39 lines).

| # | command | exit |
|---|---------|------|
| 23 | `cmake --build build --target ControlHostedDeviceCatalogueTest -j4` (`build-1.log`) — QA's fixture builds and links | 0 |
| 24 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-1.log`) — 2/2 pass, fixture found (9 effects) | 0 |
| 25 | `build/tests/ControlHostedDeviceCatalogueTest <both slots>` (`test-2.log`) — `catalogue: 9 LADSPA effect(s)` | 0 |
| 26 | `cmake --build build --target ControlHostedDeviceCatalogueTest -j4` with the strengthened test (`build-2.log`) | 0 |
| 27 | `cd build/tests && ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-3.log`) — GREEN | 0 |
| 28 | `cd build/tests && LMMS_EXCLUDE_LADSPA='/usr/.*' ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-4.log`) — GREEN with the fixture as the only LADSPA library | 0 |
| 29 | `cd build/tests && LMMS_EXCLUDE_LADSPA='/usr/.*' ./ControlHostedDeviceCatalogueTest <both slots>` (`test-5.log`) — `catalogue: 1 LADSPA effect(s), none loadable without the LADSPA host` | 0 |
| 30 | `git diff 8e48d6bd35 -- src/core/ControlDeviceCatalogue.cpp > …/r2/logs/fix.patch` (`fix.patch`) | 0 |
| 31 | `git apply -R …/r2/logs/fix.patch` — the product hunk, and only it, reversed | 0 |
| 32 | `cmake --build build --target ControlHostedDeviceCatalogueTest -j4` (`build-3.log`) | 0 |
| 33 | `cd build/tests && LMMS_EXCLUDE_LADSPA='/usr/.*' ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-6.log`) — **RED**: `LADSPA effect 'partial_init_failure' (Partial initialization failure fixture) is listed as loadable …`; 2 failed | 8 |
| 34 | `cd build/tests && LMMS_EXCLUDE_LADSPA='/usr/.*' ./ControlHostedDeviceCatalogueTest <both slots>` (`test-7.log`) — same two failures, 8 passed / 2 failed | 2 |
| 35 | `git apply …/r2/logs/fix.patch` — fix restored | 0 |
| 36 | `cmake --build build --target zene ControlHostedDeviceCatalogueTest -j4` (`build-4.log`) | 0 |
| 37 | `cd build/tests && LMMS_EXCLUDE_LADSPA='/usr/.*' ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-8.log`) — GREEN | 0 |
| 38 | `cd build/tests && LMMS_EXCLUDE_LADSPA='.*' ctest -R ControlHostedDeviceCatalogueTest --output-on-failure` (`test-9.log`) — the review's control: **fails** with `the valid LADSPA effect fixture 'partial_init_failure' (…) was not discovered, so this regression would prove nothing`; 0% passed | 8 |
| 39 | `cd build/tests && ctest -R Catalogue --output-on-failure` (`test-10.log`) — 2/2 pass | 0 |
| 40 | `python3 .../qwen/feature_check.py <worktree>` (`feature-check-1.log`) — `RESULT: PASS`, every gate PASS | 0 |

Steps 30-38 are the round-2 red/green proof, run with the system LADSPA libraries excluded so that
only the fixture can carry the result: the same command fails on
`partial_init_failure` with the product hunk reversed (exit 8) and passes with it applied (exit 0).
Step 38 is the exact control the review used to show the round-1 test proved nothing; it now fails,
because a process with no LADSPA effect to look at no longer satisfies the test.

## Test matrix

* Normal path (host present): every LADSPA effect stays loadable and `plugin.load` succeeds —
  proven live at step 19, and the catalogue tests still pass with the host module built
  (steps 20-21).
* Non-vacuity (round 2): the fixture is discovered in every run — `r2/test-2.log` lists 9 LADSPA
  effects on this box (the fixture plus the eight installed ones), `r2/test-5.log` lists exactly 1
  when the system libraries are excluded, and both slots assert the fixture's presence before any
  regression claim (`r2/test-9.log` fails with "would prove nothing" when it is excluded).
* Failure path (host absent — the bug): LADSPA effects are `loadable=false` and the loader refuses
  them typed; the listing agrees with the catalogue (steps 2, 4, 5).
* Exhaustion/reconfiguration: the LADSPA block is unchanged in size and order, so `dev-<n>` ids do
  not move — `ControlDeviceCatalogueTest::builtinBlockIsNotRenumberedByHostedFormats` and
  `catalogueOrderIsDeterministic` pass (steps 14, 16), and the live listing shows the same ten
  entries (`dev-9` = `amp_stereo`) with the host and without it (steps 18, 19).
* Audio thread: the flag is computed while the catalogue is built (control/UI thread, on
  `plugin.list`/picker demand). No process or render code changed; nothing new allocates, locks,
  waits or logs per period.
* Platform: only existing APIs (`controlPluginIsInstantiable`, `PluginFactory`), no Qt-6-only
  call, no platform conditional — builds wherever the file already builds (this box: RelWithDebInfo,
  Qt 6, Linux; the code path is `#ifdef`-free).

## Callers and siblings checked

* `collectLadspaCategories()` is the only producer of LADSPA `loadable` flags; the five sibling
  categories are unchanged (instruments/tools/others/invalid were already false).
* The other formats do not have this bug: their entries are produced *by* their host's own key list
  (`controlLv2DeviceEntries`, `controlVst3DeviceEntries`, `controlClapDeviceEntries`,
  `controlVst2DeviceEntries`, `controlAuDeviceEntries`), so no host means no entry, not a false
  promise.
* `controlDeviceJson()` publishes the flag unchanged, so `plugin.list` and the pickers
  (`DevicePicker`, `CommandFormFields`, `EffectRackView`, `plugin.list {loadable_only}`) all follow.

## Undo, commands, registration

No command, undo step or save format changes; no control command was added (ControlCommandsSnapshot
untouched). No new file, so `tests/fork-sources.txt` already covers both changed files
(`src/core/ControlDeviceCatalogue.cpp` line 2016, `tests/src/core/ControlHostedDeviceCatalogueTest.cpp`
line 2872).

## Gates

`feature_check.py`: `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures` PASS (exit 0 each); `complexity` and `file-length`
report "no new item in your files"; `RESULT: PASS`, exit 0 (`feature-check-1.log`). Re-run after the
report's self-check section was written: `feature-check-2.log`, exit 0, `RESULT: PASS`.
Round 2 (QA's fixture plus the strengthened test): `r2/feature-check-1.log`, every gate PASS,
`RESULT: PASS`, exit 0.
`submit_check.py`: `RESULT: PASS - submit`, exit 0 (`submit-check-1.log`, re-run in
`submit-check-2.log`, exit 0; round 2 in `r2/submit-check-1.log`).

## Self-check

`submit_check.py` printed `RESULT: PASS - submit` (exit 0, `logs/submit-check-1.log`) and asked for
five answers. Each is answered here with the evidence from this session.

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
   Round 2, with the system LADSPA libraries excluded so only the fixture is scanned
   (`LMMS_EXCLUDE_LADSPA='/usr/.*'`): reverted with `git apply -R .../r2/logs/fix.patch` (exit 0),
   rebuilt (`r2/build-3.log`, exit 0), `ctest -R ControlHostedDeviceCatalogueTest` → `r2/test-6.log`,
   **exit 8**, `FAIL! : …::ladspaEffectsAreListedAsLoadableOnlyWithTheirHost() '!entry.loadable'
   returned FALSE. (LADSPA effect 'partial_init_failure' (Partial initialization failure fixture) is
   listed as loadable although this build has no ladspaeffect host: plugin.load refuses it)`, plus
   `pluginListOffersNoLadspaEffectWithoutItsHost`; the direct binary is `r2/test-7.log`, **exit 2**
   (8 passed, 2 failed). Re-applied with `git apply .../r2/logs/fix.patch` (exit 0), rebuilt
   (`r2/build-4.log`, exit 0), the same command → `r2/test-8.log`, **exit 0**. Round 1's equivalent
   runs (before the fixture) are `test-4.log`, exit 8, and `test-5.log`, exit 0.
2. **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses).** Two fixed, build-time inputs, no timing: `initTestCase()` points
   `LMMS_PLUGIN_DIR` at `LMMS_FAKE_HOSTS_DIR` (the stand-ins `clapeffect`, `vst3effect`,
   `vst3instrument`, deliberately no `ladspaeffect`) and `LADSPA_PATH` at the directory of the module
   CMake builds into `CATALOGUE_LADSPA_FIXTURE_PATH`, so the LADSPA world is the fixture whatever the
   machine has installed; the test asserts the fixture reached
   `Engine::getLADSPAManager()->getValidEffects()` before it asserts anything about the flag. The
   comparisons are two values computed in the same process (the catalogue's `loadable` flag and the
   product's own `controlDeviceModule()` answer) and then the `plugin.list` JSON for the same
   entries; nothing sleeps, polls, waits on a thread or reads a clock.
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent.** The single producer of the flag changed (`collectLadspaCategories`,
   `src/core/ControlDeviceCatalogue.cpp:92-97`); its five sibling categories are untouched; the other
   hosted formats keep their rule (their entries are produced by their own host's key list). Every
   caller of the flag was read: `controlDeviceJson()` publishes it unchanged,
   `controlInstantiateDevice()` (`src/core/ControlDeviceHosted.cpp:192`) is the only consumer that
   gates on it, and its seven callers (`ControlCommandsPlugin.cpp:165`,
   `ControlCommandsDeviceTools.cpp:264`, `ControlChainPresetSupport.cpp:480`,
   `ControlCommandsTrackPresets.cpp:131`, `ControlCommandsW3Engine.cpp:142`,
   `ControlStructuralSupport.cpp:784`, `ScriptDawEdit.cpp:230`) keep their behaviour: in a build
   without the host they already ended in `ladspaDeviceModule()`'s typed refusal, which now happens
   one step earlier; in a build with the host the flag is `true` as before.
4. **No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it.** Nothing persisted changed: a
   saved project stores the device's plugin key (`ladspaeffect` + LADSPA file/label) and project
   loading instantiates it through `Plugin`/`EffectChain`, never through this flag, so old documents
   load exactly as they did and the flag is not written anywhere. The clause I added is a conjunction
   with the existing rule for LADSPA *effects* only; LADSPA Source/instrument, analysis, "other" and
   invalid entries keep `loadable=false`, and every other format is untouched — the live check with
   the host module built (`live-3.log`) shows the same ten entries and the same loadable values as
   before the fix, plus a working `plugin.load dev-9 -> fx-10`.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it.** Not applicable: the verdict is FIXED. (The pre-fix code that made it
   real is `src/core/ControlDeviceCatalogue.cpp:82` before this commit — `addLadspaCategory(...,
   true, ...)` — against `src/core/ControlDeviceHosted.cpp:83-90`.)

## Other findings

* `ControlDeviceCatalogueTest::initTestCase()` sets `LMMS_PLUGIN_DIR` in-process. It works here
  (build/tests ran green), but the brief warns that this environment variable leaks into
  `PluginScanCacheTest`; I did not touch it (pre-existing, other test).
* In this build tree no plug-in modules were built at all, so `zene` starts with a catalogue of
  built-ins only until `cmake --build build` builds the modules. Not a defect, but it is what made
  this finding reproducible (and it is why `ladspaeffect` had to be built for the live green check).
