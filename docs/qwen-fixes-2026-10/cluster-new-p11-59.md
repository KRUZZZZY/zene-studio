ALREADY-FIXED

# cluster new-p11-59: host modules listed as ordinary built-in devices

The finding describes `ControlDeviceCatalogue::appendBuiltinDevices()` appending every
effect/instrument descriptor, host containers included, so that `plugin.list` offered a
host row whose `plugin.load` instantiated the host without a sub-plugin key.

On this branch that defect is already gone, and its regression test already exists. I did
not change product code; I proved the existing test catches the defect on this tree.

## Evidence (this session)

- `src/core/ControlDeviceCatalogue.cpp:95` -- the builtin walk now keeps only descriptors
  without sub-plugin features:
  `if (descriptor != nullptr && descriptor->subPluginFeatures == nullptr)` (lines 90-99,
  with the comment naming the exact failure the finding reports).
- `src/core/ControlDeviceCatalogue.cpp:188-202` -- `controlDeviceCatalogue()` appends the
  builtins, then the LADSPA rows, then the host-specific keyed catalogues
  (`controlLv2DeviceEntries` :196, `controlVst3DeviceEntries` :197,
  `controlClapDeviceEntries` :198, `controlAuDeviceEntries` :199,
  `controlVst2DeviceEntries` :200). Host devices are therefore listed by their
  sub-plugin keys, exactly as the finding's `fix:` line asks.
- `plugins/LadspaEffect/LadspaEffect.cpp:99` -- the one host that predates the hosted
  formats also sets `new LadspaSubPluginFeatures( Plugin::Type::Effect )`, so the same
  predicate drops it too. There is no host left in the builtin block.
- `tests/src/core/ControlDeviceCatalogueTestParts1.h:109-127` -- existing regression test
  `ControlDeviceCatalogueTest::builtinCatalogueDoesNotListSubPluginHosts()`: it walks the
  factory's Effect/Instrument descriptors, and for every one with `subPluginFeatures`
  asserts that no `builtin` catalogue entry carries its name.
- The fix is commit `60d2b555f3` ("fix(lv2): refuse missing instrument keys (cluster
  lv2-null-key)"), an ancestor of this branch's HEAD (`git merge-base --is-ancestor
  60d2b555f3 HEAD` -> `ANCESTOR_EXIT=0`). `git log -S 'subPluginFeatures == nullptr'
  --oneline -- src/core/ControlDeviceCatalogue.cpp` returns that commit alone, and
  `git show --stat 60d2b555f3` shows the product hunk plus
  `tests/src/core/ControlDeviceCatalogueTest.cpp | 49 +++++`.
- `docs/m0-blocker-fixes-2026-10-08/lv2-null-key.md` records the same root cause and fix
  ("The generic catalogue omits sub-plugin host containers").

## Red/green proof that the existing test catches this defect

I restored the pre-fix product line locally (the exact line the fix commit replaced,
`if (descriptor != nullptr) { descriptors.append(descriptor); }`), rebuilt, and ran the
test; then re-applied the fix with `git apply -R` and ran it again.

| # | command | log | exit |
|---|---|---|---:|
| 1 | `cmake --build build --target ControlDeviceCatalogueTest -j4` (fixed tree) | `logs/build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^ControlDeviceCatalogueTest$' --output-on-failure` | `logs/test-1.log` | 0 |
| 3 | `git diff -- src/core/ControlDeviceCatalogue.cpp > .../logs/revert.patch` (pre-fix line in the tree) | `logs/revert.patch` | 0 |
| 4 | `cmake --build build --target ControlDeviceCatalogueTest -j4` (pre-fix tree) | `logs/build-2.log` | 0 |
| 5 | `cd build/tests && ctest -R '^ControlDeviceCatalogueTest$' --output-on-failure` | `logs/test-2.log` | **8** |
| 6 | `git apply -R .../logs/revert.patch` (fix restored) | — | 0 |
| 7 | `cmake --build build --target ControlDeviceCatalogueTest -j4` (fixed tree again) | `logs/build-3.log` | 0 |
| 8 | `cd build/tests && ctest -R '^ControlDeviceCatalogueTest$' --output-on-failure` | `logs/test-3.log` | 0 |
| 9 | `git merge-base --is-ancestor 60d2b555f3 HEAD` | — | 0 |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `logs/gates-1.log` | 0 |

The failing line from `test-2.log` (exit 8):

```
FAIL!  : ControlDeviceCatalogueTest::builtinCatalogueDoesNotListSubPluginHosts() 'entry.name != QLatin1String(descriptor->name)' returned FALSE. (host container 'clapeffect' was listed as a plain device)
   Loc: [../../tests/src/core/ControlDeviceCatalogueTestParts1.h(120)]
Totals: 15 passed, 1 failed, 0 skipped, 0 blacklisted, 827ms
```

`test-3.log` after restoring the fix: `1/1 Test #84: ControlDeviceCatalogueTest ... Passed`,
`100% tests passed out of 1`, exit 0. That run is 15 cases, i.e. the whole
`ControlDeviceCatalogueTest` family, including the hosted-device cases
(`vst3ClassesListAndLoadThroughTheSurface`, `clapInstrumentListsAndLoadsThroughTheSurface`,
`hostedEffectsListAndLoadThroughTheSurface`, `hostedVendorsAreTheFactoriesOwn`) and
`lv2InstrumentRefusesMissingOrInvalidKeys`.

`AGENTS.md` provenance: no product file was edited; `git status --short` is empty and
`git diff --stat` empty after step 6, so the tree is byte-identical to HEAD `34b5e30a2`.

## Test matrix

| path | expectation | evidence |
|---|---|---|
| normal listing | no `builtin` row named after a host descriptor | red/green above (`clapeffect` present pre-fix, gone with the fix) |
| host devices still offered | keyed devices remain listed under their own format | `lv2EntriesCarryTheirUri` (36 LV2 rows), VST3/CLAP hosted-load cases, all PASS in `test-3.log` |
| failure path | a host selected keyless is impossible from the catalogue; the LV2 host still refuses a null/keyless key as defence in depth | `lv2InstrumentRefusesMissingOrInvalidKeys` PASS |
| exhaustion | not applicable: a finite descriptor list, no pool or quota | — |
| reconfiguration | the filter is re-evaluated on every `controlDeviceCatalogue()` call, so a rescan that adds a host adds only its keys | `catalogueOrderIsDeterministic` PASS (two consecutive calls agree) |
| audio thread | not involved: the catalogue is built on the request thread by `plugin.list`; the diff adds no audio-path code | no product diff at all |
| platforms | the predicate reads only `Plugin::Descriptor::subPluginFeatures` (public field, Qt 5 and Qt 6 alike); the macOS AU host is keyed through `ControlDeviceAu.cpp:60` | Linux build only here; macOS AU path not compiled on this box (unverified here) |

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (pre-fix line, `git apply -R` of `logs/revert.patch`): `logs/test-2.log`, `TEST_EXIT=8`,
   `builtinCatalogueDoesNotListSubPluginHosts` failed on `clapeffect`. Restored:
   `logs/test-3.log`, `TEST_EXIT=0`, 15/15 cases. Baseline before the experiment:
   `logs/test-1.log`, exit 0. The regression test predates this job (commit `60d2b555f3`);
   I added none because it already covers this defect and I proved it is not vacuous.
2. **Deterministic.** No timing, sleeps or races: the test compares the in-process
   `controlDeviceCatalogue()` result against the same process's
   `PluginFactory::descriptors()` right after `Engine::init(true)`; no wall clock, no
   threads, no environment-dependent ordering (the catalogue sorts by name).
3. **Fix at the cause and complete.** The only product caller of
   `getPluginFactory()->descriptors()` for listing is
   `src/core/ControlDeviceCatalogue.cpp:89`; the only other descriptor walk is
   `src/core/ControlDeviceAu.cpp:51`, which lists keys. `controlDeviceById`
   (`src/core/ControlDeviceCatalogue.cpp:204`) is the only lookup, so `plugin.load` cannot
   reach a host except through a keyed entry. Every host declares sub-plugin features
   (LADSPA: `plugins/LadspaEffect/LadspaEffect.cpp:99`; LV2/VST3/CLAP/AU/VST2 through their
   own descriptors, used at `ControlDeviceLv2/Vst3/Clap/Au/Vst2*.cpp`), so none slips into
   the builtin block.
4. **No collateral damage.** No product file changed in this job; the tree after the
   experiment is identical to HEAD (`git status --short` empty, `git diff --stat` empty).
   Saved projects and `plugin.load` keys are untouched; no new limit or check was added.
5. **ALREADY-FIXED evidence.** `src/core/ControlDeviceCatalogue.cpp:95` (product code),
   `src/core/ControlDeviceCatalogue.cpp:188-202` (keyed host catalogues), commit
   `60d2b555f3` as an ancestor of HEAD (exit 0), and
   `tests/src/core/ControlDeviceCatalogueTestParts1.h:109` (existing regression test),
   with the red/green runs above.

## Other findings

- Pre-existing `QSKIP`s in the LV2 halves of `ControlDeviceCatalogueTestParts1.h` mean
  those cases are not exercised on a build without LV2; not added or changed here.
- The finding's line reference (`src/core/ControlDeviceCatalogue.cpp:77`) is historical;
  the predicate now sits at line 95 of the same function.
