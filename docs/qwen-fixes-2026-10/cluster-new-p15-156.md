FIXED

Cluster new-p15-156 — vendor-map key collision on embedded newlines.

## Verdict evidence

REAL, confirmed in this session:

- `src/core/PluginVendors.cpp:49` (pre-fix): `QString keyOf(const QString& module, const QString& id) { return module + QLatin1Char('\n') + id; }` — a delimiter join is not injective: `("a","b\nc")` and `("a\nb","c")` both produce `"a\nb\nc"`.
- `src/core/PluginVendors.cpp:43` — the store is `QHash<QString, QString>& vendors()`, so a colliding pair overwrites the same entry; writers at line 56 neither sanitize nor length-prefix module/id (only the vendor value is trimmed).
- `include/PluginVendors.h:44-47` — the public API `remember(module, id, vendor)` / `vendorOf(module, id)` places no restriction on newlines in module or id; module is a filesystem path at the VST3/CLAP writers (`plugins/Vst3Effect/Vst3SubPluginFeatures.cpp:109`, `plugins/ClapEffect/ClapSubPluginFeatures.cpp:114`), and POSIX paths may legally contain `'\n'`.

All siblings were checked (Vst3/Clap/Au/Carla/Vst2 writers; readers in `ControlDeviceCatalogue.cpp:187,191,196`, `MissingDevices.cpp:125`, `EffectChain.cpp:182-183`, `ControlDeviceVst2.cpp:136`). Every writer and reader goes through `remember`/`vendorOf` and thus through `keyOf`, so the single fix point covers all of them with no caller changes. The map is a process-wide in-memory cache deliberately kept out of the saved sub-plug-in identity (`include/PluginVendors.h:39-41`), so changing the internal key encoding needs no saved-project migration.

## Fix

`src/core/PluginVendors.cpp:49-55`: `keyOf` now length-prefixes the module: `QString::number(module.size()) + ':' + module + id`. Parsing is unambiguous (read the decimal length up to `':'`, then that many code units of module, the rest is id), so distinct pairs can never share a key. The mutex guard, vendor trim, and replace-on-relisting semantics are untouched.

## Regression test

`tests/src/core/PluginHostMetadataTest.cpp` — new slot `newlineInModuleOrIdCannotCollideWithAnotherPair` (after the existing `aRememberedVendorIsFoundByModuleAndId` at line 120): remembers `("n156a","b\nc","VendorOne")` then `("n156a\nb","c","VendorTwo")` and requires both lookups to return their own vendor; plus the boundary pair `("n156x\n","y")` vs `("n156x","\ny")`. Deterministic, no timing.

## Commands run (logs in .../runs/new-p15-156.r1/logs/)

- `cmake --build build --target PluginHostMetadataTest -j4` → EXIT=0 (build-1.log)
- `ctest -R PluginHostMetadataTest` from build/tests → EXIT=8 RED: `FAIL! newlineInModuleOrIdCannotCollideWithAnotherPair() Actual vendorOf("n156a","b\nc"): "VendorTwo" Expected: "VendorOne"` (test-1-red.log)
- Fix applied; rebuild → EXIT=0 (build-2.log); `ctest -R PluginHostMetadataTest` → EXIT=0 (test-2-green.log)
- Proof (step 4b): `git diff -- src/core/PluginVendors.cpp > fix.patch && git apply -R fix.patch` → EXIT=0; rebuild → EXIT=0 (build-3-revert.log); `ctest -R PluginHostMetadataTest` → EXIT=8, same FAIL at test line 137 (test-3-reverted.log). `git apply fix.patch` → EXIT=0; rebuild → EXIT=0 (build-4-reapply.log); `ctest -R PluginHostMetadataTest` → EXIT=0 (test-4-green.log).
- `cmake --build build --target zene -j4` → EXIT=0 (build-5-zene.log)
- `cmake --build build --target ControlHostedDeviceCatalogueTest ControlDeviceCatalogueTest -j4` → EXIT=0 (build-6-catalogue.log); `ctest -R "ControlHostedDeviceCatalogueTest|ControlDeviceCatalogueTest"` → EXIT=0, 2/2 passed (test-5-catalogue.log)
- `python3 .../feature_check.py <worktree>` → EXIT=0, all 9 gates PASS (feature-check.log). Registration: `src/core/PluginVendors.cpp` and the test file were already listed in `tests/fork-sources.txt` (lines 2236 and 3050); no list change needed.

## Self-check

submit_check.py (submit-check-1.log): all five gates PASS, RESULT: PASS - submit. The five ASK items, answered with evidence:

1. Test FAILS without the fix and PASSES with it: reverting only `src/core/PluginVendors.cpp` via fix.patch and rebuilding made `ctest -R PluginHostMetadataTest` exit 8 with `Actual vendorOf("n156a","b\nc"): "VendorTwo" Expected: "VendorOne"` (test-3-reverted.log); reapplying made it exit 0 (test-4-green.log). First RED before any fix also exit 8 (test-1-red.log).
2. Deterministic: the slot drives `remember`/`vendorOf` with literal strings containing `'\n'` in the module and/or id and compares the returned vendors; no sleeps, no timestamps, no threads. Totals show 0 skipped.
3. Fix at the cause, siblings consistent: `keyOf` at `PluginVendors.cpp:49-55` is the single key construction used by both `remember` (line 61) and `vendorOf` (line 67); every writer (Vst3SubPluginFeatures.cpp:109, ClapSubPluginFeatures.cpp:114, AuSubPluginFeatures.cpp:62, CarlaVst2SubPluginFeatures.h:60, ControlDeviceVst2.cpp:92) and reader (ControlDeviceCatalogue.cpp:187,191,196, MissingDevices.cpp:125, EffectChain.cpp:182-183, ControlDeviceVst2.cpp:136) goes through these two functions, so no caller changed. The catalogue family was rebuilt and re-run green (test-5-catalogue.log).
4. No collateral damage: the key is internal to a process-wide cache explicitly kept out of saved identity (`PluginVendors.h:39-41`), so old projects and saved data are unaffected — nothing persisted changes. No limit or new check was added; no caller is rejected. Mutex, trim, and replace-on-relisting semantics unchanged (asserted by the pre-existing slot, still passing).
5. Not applicable: verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE — the pre-fix delimiter join at `PluginVendors.cpp:49` and the RED exit-8 runs above are the evidence.
- REAL vs already-fixed: pre-fix code at `PluginVendors.cpp:49` was the exact reported delimiter join, and the RED run above reproduces the collision on this branch, so it was neither fixed nor a false positive.
- Test catches the bug: proven by the revert/reapply cycle (EXIT 8 without the product change, EXIT 0 with it).
- Collateral: key encoding is internal to a process-wide cache (`PluginVendors.h:39`); no saved data, project format, or public API changes. No new allocations/locks on any audio path — `remember` remains lister-only (`PluginVendors.h:42`) and the fix only changes the string built inside the existing lock.
- No control commands added; no undo path touched.

## Other findings

- PC: An earlier `ctest --test-dir build/tests` invocation was refused by the bunny guard (run ctest from `build/tests`); the reverted-state run was repeated from `build/tests` and is the one recorded above. Skipped-test check: the new slot has no QSKIP/QEXPECT_FAIL and the ctest totals show 0 skipped.
