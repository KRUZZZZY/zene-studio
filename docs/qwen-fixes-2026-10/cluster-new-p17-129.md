FALSE-POSITIVE

# cluster new-p17-129 - Cached descriptors turn a missing display name into an empty one

Unit `new-p17-129`, branch `bugs/qwen-new-p17-129`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-129`, base `005dcb2171`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-129.r1/logs`. No product code changed: this is a claim-only
closure, so there is no fix to guard with a new regression test (see "Why there is no new test").

Finding under test: *"A null `displayName` becomes an empty `std::string`, and the cached descriptor then stores a
non-null pointer to its empty string. Consumers that fall back to `name` only when `displayName` is null can show a
blank plug-in label."* (confidence: low)

## The mechanism is real; the claimed consequence is not

The mechanical half is true and I confirmed it by reading the code. `PluginFactory::fromUtf8OrEmpty()` keeps a null
pointer as a null `QString` (`src/core/PluginFactoryScanDetail.h:68-71`, used at `:107`), but the rebuild pushes
`record.displayName.toStdString()` (`src/core/PluginFactory.cpp:198`) and assigns `entry->strings[1].c_str()`
(`src/core/PluginFactory.cpp:205`). A `std::string` is never null, so a record whose display name was missing comes back
as a non-null pointer to `""`.

The harm claimed for it needs a consumer that treats null and `""` differently, and there is none in this tree:

- No null test on a descriptor display name exists: `displayName.isNull` has 0 matches in `src/`, `include/` and
  `tests/`; `displayName == nullptr` 0 matches; `displayName ?` (ternary) 0 matches; `if (desc->displayName)` 0 matches
  (searches run this session, output in `logs/001-search-evidence.txt`).
- The only null check that exists points the other way: `tests/src/wasm/WasmSandboxTest.cpp:892-894` asserts that a
  *well-formed* descriptor has non-null `displayName`, `description` and `author`. A null display name is a malformed
  descriptor, not a shape to preserve.
- Every consumer handles both shapes the same way, so the cached scan cannot show a label the live scan does not:
  - `src/gui/PluginBrowser.cpp:83` (`QString::fromUtf8(key.desc->displayName)`) and `:312` (`addRoot(desc->displayName)`):
    a null `QString` and `""` both render an empty label;
  - `src/core/Plugin.cpp:100-109` (`Plugin::displayName()`) returns the descriptor pointer as a `QString`: blank for
    both shapes;
  - `src/gui/shell/DevicePicker.cpp:75` prints `entry.displayName` verbatim: blank for both shapes;
  - `src/core/ControlCommandsPlugin.cpp:248-250` falls back to the plugin *name* on `entry.displayName.isEmpty()`, so
    both shapes get the name, not a blank;
  - the JSON surfaces cannot differ either: `src/core/ControlCommandsPluginScan.cpp:110` writes `record.displayName`
    and `src/core/DeviceCatalogue`'s `controlDeviceJson()` writes `entry.displayName`; both are the empty string.
- Keeping the rebuilt pointer non-null is what stops a malformed descriptor from crashing the browser.
  `src/gui/PluginBrowser.cpp:279` sorts the instrument descriptors with
  `qstricmp(d1->displayName, d2->displayName)` - a raw-pointer walk. A plugin that leaves `displayName` null crashes
  there on the **live** scan; the cached `""` sorts fine. The suggested "preserve nullness" fix would move that crash
  into the cache path, where today it cannot happen.
- The sibling field whose nullness *is* semantic already preserves it, so the code is consistent where it matters:
  `supportedFileTypes` is rebuilt as `nullptr` when empty (`src/core/PluginFactory.cpp:208`), the loaded path tests the
  pointer (`:404`), and `addSupportedFileTypes()` registers nothing when the `QString` is null (`:339`). Passing `""`
  there instead would register an empty extension key, which is exactly why that one field is special-cased.
- The intended contract for a rebuilt descriptor is *string-valued* equality, and the project asserts it today:
  `tests/src/core/PluginScanCacheTest.cpp:160-170` builds `name|displayName|author|version|type` fingerprints and
  compares a cold scan with a cached one at `:600` and `:877`. That comparison is value-based by construction.

The cache JSON keeps the same value view: `PluginScanCache::recordToJson()` writes `displayName` as a string
(`src/core/PluginScanCache.cpp:87`) and `recordFromJson()` reads it back (`:122`), so `nullptr` and `""` are one value
on disk either way.

Verdict: the reported *blank label on the cached scan* does not exist - the label is blank live and cached alike (and
the live path additionally crashes the browser sort), no consumer distinguishes the two shapes, and the normalized
non-null pointer is the shape the rest of the product requires.

## What I ran (this session, with exit codes)

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `ctest -N -R PluginScanCache` from `build/tests` (test #211 exists) | - | 0 |
| 2 | `ctest -R PluginScanCacheTest --output-on-failure` from `build/tests`, before the binary was built | `002-ctest-PluginScanCacheTest.log` | **8** (`Not Run`; recorded so the sequence is honest) |
| 3 | `cmake --build build --target PluginScanCacheTest -j4` | `003-build-PluginScanCacheTest.log` | 0 |
| 4 | `ctest -R PluginScanCacheTest --output-on-failure` from `build/tests` | `005-ctest-PluginScanCacheTest.log` | 0 (`1/1 Test Passed 4.04 sec`) |
| 5 | `./PluginScanCacheTest` from `build/tests` (per-slot output) | `006-PluginScanCacheTest-verbose.log` | 0 (`Totals: 21 passed, 0 failed, 0 skipped`) |
| 6 | `python3 .../qwen/feature_check.py <worktree>` | `004-feature-check.log` | 0 (8/8 rows PASS) |
| 7 | fff searches behind the "no consumer distinguishes" claim | `001-search-evidence.txt` | - |
| 8 | `python3 .../qwen/submit_check.py <worktree> new-p17-129` | `007-submit-check.log` | 0 (`RESULT: PASS - submit`, no FAIL row) |

Slot 5 includes the two fidelity cases that compare a cached scan with a cold one:
`PluginScanCacheTest::testRealPluginIsScannedThenServedFromCache` and
`PluginScanCacheTest::testCacheDisabledBehavesLikeAColdCache`, both `PASS`, none skipped. So today's cached descriptors
already satisfy the project's own cold-vs-cached equality check.

No `zene` rebuild was needed: no product file under `src/`, `include/` or `plugins/` was touched.

## Why there is no new test

There is no product change, so there is nothing for a RED/GREEN pair to guard (`git diff -- src include plugins` is
empty). A test that pinned the finding's suggested shape - "a cache-served record with a missing display name must
rebuild `displayName == nullptr`" - would lock in the null pointer that `src/gui/PluginBrowser.cpp:279` dereferences,
i.e. it would encode a crash, not a user-visible behaviour. The behaviour that matters (cached descriptor strings equal
the live plugin's) is already covered by `PluginScanCacheTest` slots 4 and 5 above.

## Self-check

Asked (non-feature list), answered with evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Not applicable:
   the verdict is FALSE-POSITIVE and no product file changed (`git diff -- src include plugins` empty; the branch's only
   commit adds this report). There is no reverted product hunk to run. What I did run on the affected area: the existing
   `PluginScanCacheTest` binary, built from this tree, `Totals: 21 passed, 0 failed, 0 skipped`, EXIT 0
   (`005-ctest-PluginScanCacheTest.log`, `006-PluginScanCacheTest-verbose.log`).
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** Nothing new was added, so nothing new can be
   flaky. The runs above are the existing suite; the fidelity comparison it performs is value-based
   (`tests/src/core/PluginScanCacheTest.cpp:600`, `:877`) and takes no timing input.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** Nothing was
   changed. For completeness of the verdict I did walk the caller chain: `descriptorFromCacheRecord()`
   (`src/core/PluginFactory.cpp:192-217`) is reached only from `appendCacheServedPlugin()` (`:427-437`) on the
   cache-serve plan, and its siblings (`description`, `author`) are in the same string list and have the same
   null-insensitive consumers; the one sibling with a null-sensitive consumer, `supportedFileTypes`, is already handled
   explicitly (`:208`, `:339`, `:404`). No command file was touched, so the sibling-command question does not arise.
4. **"No collateral damage: old projects and saved data still load as before."** Nothing changed, so nothing can shift.
   The cache file format, its version (`PluginScanCache::s_formatVersion`) and the JSON keys are untouched, and the
   `PluginScanCacheTest` cache round-trip / corrupt-cache / oversized-cache slots all PASS in slot 5.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."**
   Given above: `src/core/PluginFactory.cpp:198,205` (mechanism), `src/gui/PluginBrowser.cpp:83,279,312`,
   `src/core/Plugin.cpp:100-109`, `src/gui/shell/DevicePicker.cpp:75`, `src/core/ControlCommandsPlugin.cpp:248-250`
   (no consumer distinguishes null from `""`), `tests/src/wasm/WasmSandboxTest.cpp:892-894` (a well-formed descriptor
   must be non-null), `src/core/PluginFactory.cpp:208,339,404` (the one null-sensitive sibling is already preserved),
   `tests/src/core/PluginScanCacheTest.cpp:160-170,600,877` (the intended contract is string equality, asserted today).

## Other findings

- `src/gui/PluginBrowser.cpp:279` sorts instrument descriptors with `qstricmp(d1->displayName, d2->displayName)` on the
  raw descriptor pointers. A third-party plugin that leaves `displayName` null crashes the instrument browser on the
  first, live scan. That is a separate hazard (a null-dereference in the browser, not a cache defect) and is not fixed
  here.
