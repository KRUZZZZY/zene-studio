FIXED

# new-p10-299: cached `LoadFailed` records outlive the repair of their cause

Round 2. Round 1 reported NEEDS-CONTEXT and was sent back for adding no test. This round takes the finding's own
first remedy ("do not reuse cached load failures on rescan") and changes the old contract on purpose.

## Verdict: REAL
* `PluginScanCache::lookup()` accepts a record on path + size + mtime only (docs/PLUGIN-SCAN-CACHE.md:109-111).
* `PluginFactory::scanOnePlugin()` stores every failed `QLibrary::load()` as `LoadFailed`
  (src/core/PluginFactory.cpp:365-373).
* `planForCandidate()` (src/core/PluginFactoryScanDetail.h) returned `ScanPlan::Skip` for every non-`HasDescriptor`
  record, so an unchanged file with a remembered load failure was never loaded again, in both scan paths:
  `planPluginScan` (called at PluginFactory.cpp:252) and the background run (PluginFactoryBackgroundScan.cpp:227, :321).
  Installing the missing dependency changes neither size nor mtime, so the failure was replayed.

## Fix (src/core, product code)
* `planForCandidate()`: a `LoadFailed` record plans `ScanPlan::Load` (PluginFactoryScanDetail.h). Skip now means
  `not-a-plugin` only. Serve and the not-a-plugin skip are unchanged.
* Consequences kept consistent: `planPluginScan` lost its dead `errors` parameter and the branch that copied a cached
  load error (both callers updated: PluginFactory.cpp:252, PluginFactoryBackgroundScan.cpp:227). The retried load
  writes `m_errors` itself in `scanOnePlugin()` (PluginFactory.cpp:371), so `errorString()` still explains the failure.
  The background run's Skip branch no longer reports `load-failed` (PluginFactoryBackgroundScan.cpp:329-333); a retried
  failure is reported by the Load branch as before. The `scan_cache_list` note (ControlCommandsPluginScan.cpp:258-263)
  and docs/PLUGIN-SCAN-CACHE.md step 4 now say the same.
* Cost accepted: one failing dlopen per unloadable file per scan. A load that hangs is the quarantine list's job.
* Old cache files with `load-failed` records still load (JSON format unchanged); those records are just retried.
* No audio-thread code, no control command added (the note text is a result string, not a command schema; the commands
  snapshot at tools/mcp-zene-control/.../commands_snapshot.json is unchanged), no race: scanning is as single-threaded as before.

## Tests (tests/src/core/PluginScanCacheTest.cpp)
* New `testUnchangedLoadFailureIsNotReplayedFromTheCache`: a non-library `libnotaplugin.so` is scanned (record stored), the
  file is left untouched, a second factory rescans it: `negativeFromCache == 0`, `scanned >= 1`, error text still present.
  No sleeps or timestamps: it relies on an unchanged file keeping its fingerprint. No skip.
* Existing `testKnownBadFileIsNotLoadedAgain` asserted the old contract (`scanned == 0`, `negativeFromCache == 1` for the
  bad file). It is renamed `testFailedLoadIsRetriedOnRescan` and its second-scan assertions changed to the new contract
  (`scanned == 1`, `negativeFromCache == 0`). This is a deliberate contract change, not a weakening: the rest of it is kept,
  including the error-text check and the changed-file rescan. Its pre-existing QSKIPs are untouched.
* Not covered: actually installing a dependency and watching the plugin load (needs a fixture library with a missing
  DT_NEEDED); the test shows the load is attempted again, which is the cause.

## Commands and results
RED = product files reverted (`git diff -- <4 src files> > fix.patch && git apply -R fix.patch`), tests kept:
```
cmake --build build --target PluginScanCacheTest -j4          EXIT=0   (build-red.log)
cd build/tests && ctest -R PluginScanCacheTest --output-on-failure   EXIT=8   (test-red.log)
  FAIL! testFailedLoadIsRetriedOnRescan  Actual (second.scanStats().scanned): 0  Expected 1   (PluginScanCacheTest.cpp:831)
  FAIL! testUnchangedLoadFailureIsNotReplayedFromTheCache  Actual negativeFromCache: 1  Expected 0  (:875)
  Totals: 20 passed, 2 failed, 0 skipped
```
GREEN = `git apply fix.patch`:
```
cmake --build build --target zene PluginScanCacheTest -j4     EXIT=0   (build-green.log)
cd build/tests && ctest -R PluginScanCache --output-on-failure  EXIT=0   (test-green.log)   1/1 Passed
cd build/tests && ctest -R "ControlPluginScan|AudioPluginTest|PluginScanCache"   EXIT=8   (test-family.log)
  AudioPluginTest "Not Run": its binary was not built; ControlPluginScanCommands, ControlPluginScanBackground, PluginScanCacheTest Passed
cmake --build build --target AudioPluginTest -j4              EXIT=0   (build-audioplugin.log)
cd build/tests && ctest -R AudioPluginTest                    EXIT=0   (test-audioplugin.log)  Passed
python3 .../feature_check.py <worktree>                       EXIT=0   (gates.log)  all PASS incl. complexity, file-length
```

## Self-check
* Red/green: red EXIT=8 (two named failures on behaviour assertions, helper APIs all exist on the base), green EXIT=0, above.
* Deterministic: no timing, sleeps or races; the file is unchanged on disk between scans and the assertions are scan counters.
* Complete: both callers of `planForCandidate` and both of `planPluginScan` checked and updated; the `scan_cache_list` note and
  docs updated; ControlPluginScanCommands/ControlPluginScanBackground still pass.
* No collateral damage: saved cache files read as before; `not-a-plugin` and `has-descriptor` handling unchanged; the only
  behaviour change is the retried load of a remembered load failure.
* Not ALREADY-FIXED/FALSE-POSITIVE.

## Other findings
* Not run: the python control harness beyond the two ctest wrappers above.

Delegation: none. Haiku was unavailable (usage limit); DeepSeek was not used because builds and edits were small and I ran them directly.
