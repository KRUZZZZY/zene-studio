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

* `ladspaEffectsAreListedAsLoadableOnlyWithTheirHost()` — for every LADSPA effect entry: the
  module resolution `plugin.load` performs must fail typed (`NotFound`), and the entry must not be
  loadable; the other LADSPA kinds must stay not loadable.
* `pluginListOffersNoLadspaEffectWithoutItsHost()` — the surface the pickers read: every
  `plugin.list {format: "ladspa"}` row carries the catalogue's flag and no effect is offered as
  loadable.

Neither has a skip. On this box the fake-host process finds the eight system LADSPA effects, so
the case is not vacuous: `logs/test-3.log` prints
`catalogue: 8 LADSPA effect(s), none loadable without the LADSPA host`.

## Commands and exit codes (all logs in the run's log folder)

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

## Test matrix

* Normal path (host present): every LADSPA effect stays loadable and `plugin.load` succeeds —
  proven live at step 19, and the catalogue tests still pass with the host module built
  (steps 20-21).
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
report "no new item in your files"; `RESULT: PASS`, exit 0 (`feature-check-1.log`).

## Self-check

Answers to `submit_check.py`'s ASK items, with the evidence for each:

* **Decision with evidence** — REAL, and the evidence is code plus a live reproduction:
  `src/core/ControlDeviceCatalogue.cpp:82` (before the fix, literal `true`),
  `src/core/ControlDeviceHosted.cpp:83-90` (the refusal), `logs/live-2.log` (the live product
  lists all eight LADSPA effects as loadable without the host), `logs/test-1.log` (the same
  contradiction inside the test).
* **Deterministic regression test, red then green** — `tests/src/core/ControlHostedDeviceCatalogueTest.cpp`
  slots `ladspaEffectsAreListedAsLoadableOnlyWithTheirHost` and
  `pluginListOffersNoLadspaEffectWithoutItsHost`; no sleeps, no wall clock, no race: the host's
  absence is a property of the stand-in plug-in directory the fixture scans, and the oracle is the
  product's own `controlDeviceModule()`. Red at `logs/test-1.log` (exit 8) and
  `logs/test-4.log` (exit 8, product hunk reversed); green at `logs/test-2.log`, `logs/test-5.log`,
  `logs/test-10.log` (exit 0).
* **Fix at the cause, callers and siblings consistent** — one producer of the flag, changed; the
  other four LADSPA kinds and the other hosted formats keep their rule (see "Callers and siblings
  checked").
* **No collateral damage** — old projects and saved data are untouched (no save/load code changed);
  with the host present the flag is `true` exactly as before, proven live at step 19 and by the
  passing catalogue family (steps 14, 16, 20).
* **Realtime / undo / commands** — no process or render path touched; no undo step changed; no
  control command added.
* **Registration and gates** — `feature_check.py` RESULT: PASS (exit 0); no new files, so the
  registration lists stand.

## Other findings

* `ControlDeviceCatalogueTest::initTestCase()` sets `LMMS_PLUGIN_DIR` in-process. It works here
  (build/tests ran green), but the brief warns that this environment variable leaks into
  `PluginScanCacheTest`; I did not touch it (pre-existing, other test).
* In this build tree no plug-in modules were built at all, so `zene` starts with a catalogue of
  built-ins only until `cmake --build build` builds the modules. Not a defect, but it is what made
  this finding reproducible (and it is why `ladspaeffect` had to be built for the live green check).
