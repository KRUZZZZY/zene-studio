NEEDS-CONTEXT

# new-p10-299: cached `LoadFailed` records outlive the fix of their cause

## What is true (read this session, no build or test was run)
* The behaviour in the finding exists. `PluginScanCache::lookup()` accepts a record on path + size + mtime only
  (docs/PLUGIN-SCAN-CACHE.md:109-111). `PluginFactory::scanOnePlugin()` stores every failed `QLibrary::load()`
  as `LoadFailed` (src/core/PluginFactory.cpp:365-373). `planForCandidate()` returns `ScanPlan::Skip` for any
  record that is not `HasDescriptor` (src/core/PluginFactoryScanDetail.h:194-197). Both scan paths use it:
  the synchronous `planPluginScan` (PluginFactoryScanDetail.h:213-229) and the background run
  (src/core/PluginFactoryBackgroundScan.cpp:320-334). A dependency installed later changes neither the
  plugin file's size nor its mtime, so the failure is replayed and the plugin stays unavailable.

## Why I did not change it
Every fix the finding offers reverses a documented, tested contract, so it is a product decision:
* "Do not reuse cached load failures" removes the negative cache for `load-failed`. Reusing it is deliberate:
  src/core/ControlCommandsPluginScan.cpp:260 ("'not-a-plugin' and 'load-failed' records are kept on purpose so a
  scan does not repeat a load that already failed"), docs/PLUGIN-SCAN-CACHE.md:130-132 (planning pass "skipped
  (remembered as not-a-plugin / load-failed)"), `ScanStats::negativeFromCache` (include/PluginFactory.h:76).
* Existing test `testKnownBadFileIsNotLoadedAgain` (tests/src/core/PluginScanCacheTest.cpp:799-848) asserts that
  a rescan does not load the failed file (`scanned == 0`, `negativeFromCache == 1`, lines 829-831) and that the
  remembered error text is still served (833). Any fix that retries failures makes those assertions false.
  Editing an assertion of an existing test to match a new contract is not something I may do alone.
* "Include the failure conditions in invalidation" is not implementable from the record: the same `LoadFailed`
  status covers "not a shared object" (the test's text file) and "missing dependency", the only discriminator
  is the platform-specific `QLibrary::errorString()` text, and the dependency's state is not part of the
  fingerprint. The design choice is one of: (a) always retry `LoadFailed` (costs one failing dlopen per bad
  file per scan; hung loads are already handled by the quarantine list); (b) retry only when the error text
  names a missing dependency (fragile per platform); (c) a user-visible "rescan, ignore negative cache" action.
  Option (c) would likely need a new control command or parameter, which a bug fix must not add.

## Decision needed
Which of (a), (b), (c) is wanted, and permission to update `testKnownBadFileIsNotLoadedAgain` plus
docs/PLUGIN-SCAN-CACHE.md and the ControlCommandsPluginScan.cpp:260 note accordingly. With (a), the fix is
one line in `planForCandidate()` (`LoadFailed` -> `ScanPlan::Load`), and the test change is: second scan
`scanned == 1`, `negativeFromCache == 0`.

## Self-check
* Verdict backed by: code reads cited above (file:line), all made this session. No build/test/gate was run, so
  no EXIT codes are claimed. No product or test file was changed; no proof manifest is written (not required for
  NEEDS-CONTEXT).
* Unverified: that a missing dependency really yields `LoadFailed` with an unchanged fingerprint on this
  box was not reproduced, only derived from the code.

Delegation: none. Haiku was unavailable; there were no builds or runs to delegate, and DeepSeek was not used because the work was reading and a decision.
