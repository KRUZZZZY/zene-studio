FIXED

# Cluster 5221 — Incomplete cache records can become fake plugin descriptors

Finding (Luna patrol, historical `src/core/PluginScanCache.cpp:115`): `recordFromJson`
accepts a `HasDescriptor` record even when descriptor fields are missing or have wrong
types. Those fields silently default, and a record with `subPluginFeatures: false` can be
served as a descriptor with empty names or an invalid type instead of triggering a scan.

## Verdict: REAL (before the fix, in this worktree)

| Evidence | Where |
|---|---|
| `recordFromJson` read every descriptor field with a silently-defaulting accessor: `obj.value("name").toString()`, `toInt()` for version, `obj.value("type").toInt(255)`, `toBool(false)` for `logoHasInlinePixmap`, `toBool(true)` for `subPluginFeatures`, then returned `true` unconditionally | `src/core/PluginScanCache.cpp` at base, `recordFromJson` (pre-fix lines 114-132, shown in the RED run below) |
| A `HasDescriptor` record with `subPluginFeatures:false` and `logoHasInlinePixmap:false` was then servable: the serve check looked only at status and those two flags | `src/core/PluginFactoryScanDetail.h` at base, `cacheRecordServes` (pre-fix lines 82-88) |
| The served descriptor is rebuilt verbatim from the record fields, including `static_cast<Plugin::Type>(record.type)` | `src/core/PluginFactory.cpp:192-220` (`descriptorFromCacheRecord`), called from `appendCacheServedPlugin` (`:427-438`) |
| The writer always writes the full field set for a `HasDescriptor` record, so presence/type validation is exactly the writer's contract and old writer-produced files still load | `src/core/PluginScanCache.cpp:78-100` (`recordToJson`, lines 86-98 in the fixed tree) |

RED proof (test written before the fix): a hand-written cache holding 5 valid records
(complete descriptor, host-shaped descriptor with both flags true, descriptor with empty
description/author/logoName, `not-a-plugin`, `load-failed`) plus 14 malformed
`HasDescriptor` records loaded with `fileCount() == 19` instead of 5 — every malformed
record was accepted. See `test-1.log` below.

## Fix

`src/core/PluginScanCache.cpp`:

- `stringFieldFromJson` / `boolFieldFromJson` / `intFieldFromJson` (`:114-137`): a field
  must be present with the right JSON type; `intFieldFromJson` reuses `wholeNumberFrom`
  (`:104-112`) and additionally requires the `int` range, so fractional (`1.5`) and
  string (`"256"`) versions/types are rejected instead of truncated/defaulted.
- `errorFieldFromJson` (`:141-148`): `error` is written only when non-empty, so absent
  stays valid but a present non-string is rejected.
- `descriptorStringsFromJson` (`:157-173`): for `HasDescriptor`, `name`, `displayName`,
  `description`, `author`, `supportedFileTypes` and `logoName` must all be present
  strings; `name` and `displayName` must additionally be non-empty (they are the
  descriptor's identity). Empty `description`/`author`/`supportedFileTypes`/`logoName`
  stay valid — a descriptor can truthfully carry none of those (a null
  `supportedFileTypes` in a live descriptor is recorded as `""`).
- `descriptorScalarsFromJson` (`:182-190`): `version` and `type` must be whole `int`s;
  `type` must be a concrete `Plugin::Type` (`Instrument`..`Other`, `include/Plugin.h:78-89`).
  `Undefined` (255) is the "no type known" sentinel (`include/PluginScanCache.h:76`) and
  every other out-of-range value cannot be classified, so both are rejected.
  `logoHasInlinePixmap` and `subPluginFeatures` must be present bools: a missing
  `logoHasInlinePixmap` previously defaulted to `false`, which can wrongly make an
  inline-logo descriptor look rebuildable.
- `recordFromJson` (`:196-205`): non-descriptor statuses keep the old acceptance rule
  (descriptor fields are not written for them and are not required); a
  `HasDescriptor` record must pass both descriptor helpers. A dropped record is the
  safe direction — `PluginScanCache::lookup()` misses, so the scan loads the file
  (`planForCandidate`, `src/core/PluginFactoryScanDetail.h:194-199` at base).

Sibling, kept consistent — `src/core/PluginFactoryScanDetail.h:86-95`
(`cacheRecordServes`, shared by the synchronous scan in `PluginFactory.cpp` and the
background scan in `PluginFactoryBackgroundScan.cpp` through the one header): the same
rule is applied at serve time — empty `name`/`displayName` or a non-concrete `type`
takes the loading path even for a record that reached the cache without passing through
the JSON reader. No other caller builds a servable record from unvalidated data:
`recordFromDescriptor` (`:106-120`) fills fields from a live loaded descriptor, and the
AU records in `src/core/AuComponent.cpp:108-128` carry `hasSubPluginFeatures = true`
(never served) with concrete `Instrument`/`Effect` types for supported components.

### Compatibility (old data loads exactly as before)

- Every record the previous writer produced passes: `recordToJson` writes all ten
  descriptor fields with the JSON types now required, `version: 0` stays valid (whole
  int), and empty non-identity strings stay valid. Neighbour tests that seed records
  through `store()`+`save()` still pass (`AuComponentTest` AU records,
  `MissingDevicesRound2Test`'s seeded descriptor with default version 0,
  `testCacheRoundTrip`).
- Negative records (`not-a-plugin` / `load-failed`) are unaffected: no descriptor field
  is required of them, including the hand-written one in
  `testOversizedCacheDegradesToFullScan`.
- A plugin whose live descriptor truthfully has an empty name/displayName or type
  `Undefined` is now loaded on every scan instead of being served hidden under an
  empty name / no type. Discovery stays correct (it is found through the loading
  path); only the cache shortcut is lost for that pathological shape.

### Realtime / undo / commands

None touched. `PluginScanCache` runs only on the plugin-scan (GUI) thread
(`include/PluginScanCache.h:103-105`); the change adds no allocation, lock, wait or log
to any audio path, no undo step, and no control command.

## Regression test

`tests/src/core/PluginScanCacheTest.cpp`, new slot
`testIncompleteDescriptorRecordsAreDropped` (plus the `validDescriptorJson` helper in
the private section). It writes a raw cache JSON with 5 valid records and 14 malformed
`HasDescriptor` records (all descriptor fields missing with
`subPluginFeatures:false`; empty name; empty displayName; numeric name; string,
255, 999 and -1 types; fractional and string versions; missing and string
`subPluginFeatures`; missing `logoHasInlinePixmap`; numeric `supportedFileTypes`),
asserts exactly the 5 valid records survive and every malformed path has no record,
and — on hosts that can load plugin modules, the same condition the sibling slots in
this file use — seeds the missing-fields shape against the real
`libtripleoscillator.so` fingerprint and asserts the factory scans it
(`scanned == 1`, `servedFromCache == 0`) and discovers it as "TripleOscillator".
No sleeps, no wall-clock dependence (fingerprints are computed from the fixture file),
and no new skip: the factory half runs here (`module copied: true` in `test-1.log`);
on a Windows test host it logs the file's existing UNEXERCISED warning pattern, where
the module cannot load at all.

## Commands and EXIT codes

All build/test output is in `/home/kruzzzzy/.config/kads/zene/state/runs/5221.r1/logs/`.
ctest was run from `build/tests`. Logs never piped.

| # | Command | EXIT |
|---|---|---|
| 1 | `cmake --build build --target PluginScanCacheTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` (RED build, test only) | 0 |
| 2 | `ctest -R PluginScanCacheTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (RED) | 8 — `testIncompleteDescriptorRecordsAreDropped`: `cache.fileCount()` actual 19, expected 5; all other 21 slots passed |
| 3 | `cmake --build build --target PluginScanCacheTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` (GREEN build) | 0 |
| 4 | `ctest -R PluginScanCacheTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` | 0 |
| 5 | `git diff -- src/core/PluginScanCache.cpp src/core/PluginFactoryScanDetail.h > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` | 0 |
| 6 | `cmake --build build --target PluginScanCacheTest -j4 > .../logs/build-3-revert.log 2>&1; echo EXIT=$?` | 0 |
| 7 | `ctest -R PluginScanCacheTest --output-on-failure > .../logs/test-3-reverted.log 2>&1; echo EXIT=$?` (fix reverted, test must fail) | 8 |
| 8 | `git apply .../logs/fix.patch; echo EXIT=$?` | 0 |
| 9 | `cmake --build build --target PluginScanCacheTest zene -j4 > .../logs/build-4-reapplied.log 2>&1; echo EXIT=$?` (header change: every target including `PluginFactoryScanDetail.h` is in the `zene` library; `zene` rebuilt too) | 0 |
| 10 | `ctest -R PluginScanCacheTest --output-on-failure > .../logs/test-4-reapplied.log 2>&1; echo EXIT=$?` (fix reapplied, test must pass) | 0 |
| 11 | `ctest -R "AuComponentTest\|MissingDevicesRound2Test\|PluginScanCacheTest" --output-on-failure > .../logs/test-5-family.log 2>&1; echo EXIT=$?` | 8 — first run only: `AuComponentTest` and `MissingDevicesRound2Test` reported "Not Run / Unable to find executable" because those targets had never been built in this tree; `PluginScanCacheTest` passed |
| 12 | `cmake --build build --target AuComponentTest MissingDevicesRound2Test -j4 > .../logs/build-5-neighbours.log 2>&1; echo EXIT=$?` | 0 |
| 13 | `ctest -R "AuComponentTest\|MissingDevicesRound2Test\|PluginScanCacheTest" --output-on-failure > .../logs/test-6-family.log 2>&1; echo EXIT=$?` | 0 — 3/3 passed |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` | 0 — table: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item), file-length PASS (no new item); RESULT: PASS |

## Self-check

- Tester proves the bug, not the fix's absence: RED with the test alone gave EXIT 8
  (`test-1.log`, fileCount 19 vs 5) and the revert/reapply cycle gave EXIT 8 without
  the product change (`test-3-reverted.log`) and EXIT 0 with it
  (`test-4-reapplied.log`). No `QSKIP`/`QEXPECT_FAIL`/skip of any kind was added; the
  factory half is asserted on this host (module copied and loadable), not skipped.
- Deterministic: no wall-clock timing, sleeps or races. The injected values are the
  hand-written JSON records themselves (fixed `size`/`mtime` for the unit half) and,
  for the factory half, the fixture file's own `QFileInfo` size/mtime read at seed
  time; outcomes are counted from `PluginScanCache`/`PluginFactory` scan stats.
- Cause fixed, siblings checked: the JSON reader (`PluginScanCache.cpp:196-205`) and
  the serve decision shared by both scan paths
  (`PluginFactoryScanDetail.h:86-95`, included by `PluginFactory.cpp` and
  `PluginFactoryBackgroundScan.cpp`) now apply the same name/type rule;
  `descriptorFromCacheRecord` and `recordFromDescriptor` were read and need no change.
- No collateral damage: writer-produced records (including version 0 and empty
  description/author/supported/logoName) still load; negative records unchanged;
  `AuComponentTest`, `MissingDevicesRound2Test` and the whole `PluginScanCacheTest`
  family pass (`test-6-family.log`, EXIT 0). `zene` itself rebuilt clean (EXIT 0,
  `build-4-reapplied.log`).
- Realtime/undo/commands: scan-cache code is GUI-thread only
  (`include/PluginScanCache.h:103-105`); no control command added or changed, no undo
  surface touched.
- Registration: no new product file. Both changed product files are already listed in
  `tests/fork-sources.txt` (`src/core/PluginFactoryScanDetail.h`,
  `src/core/PluginScanCache.cpp`); the test file was already registered. The
  registration gates pass (`feature-check-1.log`, EXIT 0: fork-sources,
  all-sources-reproduce, complexity and file-length all PASS).
- `git status` clean at commit time; this report is committed with the fix naming
  cluster 5221.
- ALREADY-FIXED / FALSE-POSITIVE item: not applicable — the verdict is FIXED on a
  REAL bug reproduced at base (`test-1.log`: 14 malformed records accepted,
  fileCount 19 vs 5), so no already-fixed contract evidence is claimed.

## Other findings

None.
