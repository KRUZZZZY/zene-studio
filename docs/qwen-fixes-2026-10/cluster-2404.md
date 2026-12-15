ALREADY-FIXED
# Cluster 2404 — Rescanning leaves plug-in browser rows pointing at freed cached descriptors

Verdict: ALREADY-FIXED on `bugs/qwen-2404` (base `8e48d6bd3`). The ownership this finding asks for
("keep descriptor storage alive while views use it") is in the tree already: the scan retires the
outgoing cache-served store instead of freeing it, and retired stores live as long as the factory
singleton. It landed as `8fd27d5e11 fix(plugins): keep cached descriptors alive after rescans
(cluster 2404)`, which is an ancestor of this branch's HEAD, together with the regression test
`PluginScanCacheTest::testCachedDescriptorSurvivesRescan`. The earlier `SKIPPED-SCOPE` note is
superseded: the fix is present now and was re-proved here.

## What the finding claims

`plugin.rescan` (`PluginFactory::discoverPlugins()`) replaces `m_cachedDescriptors`; rows built by
`PluginBrowser::addPlugins()` keep a `PluginKey` whose `desc` points into the replaced store, so
painting, filtering or dragging a row after a rescan would read freed descriptor memory.

## Evidence in this tree

| Site | What it shows |
|---|---|
| `src/core/PluginFactory.cpp:234` | `discoverPlugins()` moves the outgoing store into `m_retiredCachedDescriptors` **before** line 235 replaces it. Nothing is freed. |
| `include/PluginFactory.h:297-299` | The member and its contract: "Descriptor pointers escape into browser rows, so each retired store stays owned until the factory is destroyed." |
| `src/core/PluginFactory.cpp:59` | `s_instance` is a process-lifetime `std::unique_ptr<PluginFactory>`, so retired stores outlive every row and every instance key. |
| `src/core/PluginFactoryBackgroundScan.cpp:400-401` | The other path into the same replacement (background scan commit) retires the live store the same way before swapping in the staged one. |
| `src/core/PluginFactoryBackgroundScan.cpp:358-368` | The cancel path discards a staging store that was never published ("the live catalogue never moved"), so no holder exists for it. |
| `src/gui/PluginBrowser.cpp:325-331`, `include/PluginBrowser.h:103` | `PluginDescWidget` copies the key by value (`m_pluginKey(_pk)`); the key holds `const Plugin::Descriptor* desc` (`include/Plugin.h:164`) and the row dereferences it at `src/gui/PluginBrowser.cpp:430,441,459` (`m_pluginKey.desc->name`). With the store retained those pointers stay valid. |

Sibling path checked: descriptors of *scanned* (not cache-served) plug-ins point into the loaded
module. `PluginInfo::library` is a `shared_ptr<QLibrary>` (`include/PluginFactory.h:53-58`) and
destroying a `QLibrary` does not unload the module: Qt documents `QLibrary::unload()` as happening
"automatically on application termination" (Qt 6 `qlibrary.html`, symbol `unload`), and no
`->unload()` call exists in this tree (fff `grep` for `->unload()`: 0 exact matches). So the scanned
path cannot free a descriptor either.

## Regression test, re-proved here

`tests/src/core/PluginScanCacheTest.cpp:712 testCachedDescriptorSurvivesRescan` builds a cache-served
descriptor, keeps the pointer a browser row would keep, rescans, and reads the old descriptor's
`displayName` afterwards (`:753`).

- Green on the branch as committed: 3 passed, 0 failed, **0 skipped**.
- Red with the retirement line removed from `discoverPlugins()` (the pre-fix behaviour: the store is
  freed by the assignment that follows): `FAIL! … Actual (QString::fromUtf8(before->displayName)):
  "After rescan" / Expected (first.displayName): "Before rescan"`, `Loc:
  [../../tests/src/core/PluginScanCacheTest.cpp(753)]`, exit 1. The freed entry is reused by the new
  store, which is exactly the stale read the finding describes.
- Restored (`git apply -R`), rebuilt, green again, 0 skipped; the whole `PluginScanCacheTest` family
  1/1 passes.

## Commands run in this session, with exit codes

| Command | Log | Exit |
|---|---|---|
| `cmake --build build --target PluginScanCacheTest -j4` | `build-1.log` | 0 |
| `cd build/tests && ctest -R '^PluginScanCacheTest$' --output-on-failure` | `test-1.log` | 0 (1/1 passed) |
| `cd build/tests && ./PluginScanCacheTest testCachedDescriptorSurvivesRescan` | `test-2-single.log` | 0 (3 passed, 0 skipped) |
| `git diff -- src/core/PluginFactory.cpp > logs/mutation-no-retirement.patch` | `mutation-no-retirement.patch` | 0 |
| `cmake --build build --target PluginScanCacheTest -j4` (with the retirement line removed) | `build-2-red.log` | 0 |
| `cd build/tests && ./PluginScanCacheTest testCachedDescriptorSurvivesRescan` (without the fix) | `test-3-red.log` | **1** |
| `git apply -R logs/mutation-no-retirement.patch` | — | 0 |
| `cmake --build build --target PluginScanCacheTest -j4` (restored) | `build-3-green.log` | 0 |
| `cd build/tests && ./PluginScanCacheTest testCachedDescriptorSurvivesRescan` (restored) | `test-4-green.log` | 0 |
| `cd build/tests && ctest -R '^PluginScanCacheTest$' --output-on-failure` (restored) | `test-5-family-green.log` | 0 |
| `git merge-base --is-ancestor 8fd27d5e11 HEAD` | — | 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | 0 |

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/2404.r1/logs`.

Gates (unpiped exit 0):

```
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

1. **The regression test fails with the fix reverted and passes with it.** Red: retirement line
   removed, rebuild `build-2-red.log` exit 0, run `test-3-red.log` **exit 1** (`PluginScanCacheTest.cpp(753)`,
   actual "After rescan" vs expected "Before rescan"). Green: `git apply -R` exit 0, rebuild
   `build-3-green.log` exit 0, run `test-4-green.log` **exit 0**, 0 skipped. This session makes no
   product change: the fix is `8fd27d5e11`, already on the branch.
2. **Deterministic.** The test injects everything it needs: a fixed `PluginScanRecord` written to a
   temporary cache file, `LMMS_PLUGIN_SCAN_CACHE` set to it, a local `PluginFactory` and a direct
   `discoverPlugins()` call. No sleeps, timers, threads or wall-clock values; the red run failed for
   the same reason on both the single-test run and the mutation rebuild.
3. **At the cause and complete.** The cause is the free of the store in `discoverPlugins()`; both
   call sites that replace the store retire it (`src/core/PluginFactory.cpp:234`,
   `src/core/PluginFactoryBackgroundScan.cpp:400`), the cancel path keeps an unpublished store
   (`:358-368`), and the scanned-plugin sibling path keeps its module loaded (Qt `QLibrary::unload`
   only on termination; no `unload()` in the tree). Store lifetime is the factory singleton's, which
   outlives every row and every instance key.
4. **No collateral damage.** No product file, no cache-record format, no project file and no command
   changed in this session (`git status --porcelain` empty before the report commit). The cache still
   serves the same descriptors; nothing new is written to saved data. No new limit or check was added.
5. **ALREADY-FIXED evidence.** `include/PluginFactory.h:297-299` (contract and member),
   `src/core/PluginFactory.cpp:234` (retirement before the reset at `:235`),
   `src/core/PluginFactoryBackgroundScan.cpp:400-401` (same on the background commit), ancestry of
   `8fd27d5e11` (`git merge-base --is-ancestor … HEAD` exit 0), and the existing regression test run
   red/green in this session (item 1).

## Other findings

- The browser is still not rebuilt by a rescan, so a row for a plug-in whose file disappeared keeps
  showing it until the browser is reopened. That is stale display, not a freed-descriptor read: the
  retired store keeps the data alive. Not changed here (outside the finding's fix).
- Retired stores are never freed before the factory is destroyed, so each rescan retains one store's
  strings and logo loader. Documented as a known limit in `docs/050-features/Q050-157.md`; reference
  counting across every holder of a raw descriptor pointer would be a separate unit.
