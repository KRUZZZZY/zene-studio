FIXED

# new-p16-168 — Relative quarantine paths do not match scanned plugin paths

## Verdict
REAL, fixed.

## Evidence (code as found)
- `src/core/PluginScanCache.cpp` `readQuarantine()` (finding's :224, now :249): a
  quarantine path from disk was checked only for emptiness and appended verbatim.
- `isQuarantined()` / `quarantineReason()` / `addToQuarantine()` /
  `removeFromQuarantine()` (now :358/:368/:378/:386): verbatim `==` comparison
  against the caller's path; `addToQuarantine` stored the caller's spelling.
- The scanner asks with an absolute path: `PluginFactory.cpp:318`
  `isQuarantined(file.absoluteFilePath())`, `PluginFactoryBackgroundScan.cpp:210`,
  `AuComponent.cpp:225`. So a cache holding `"libbad.so"` never matched a
  candidate `"/plugins/libbad.so"` and the plugin was scanned despite being
  quarantined — exactly the finding.
- The control commands that feed the list already require absolute paths
  (`ControlCommandsPluginScanEdit.cpp:164`, `:223`); the gap was the cache layer
  itself (disk load + direct API callers), which is where the fix belongs.

## Fix
`src/core/PluginScanCache.cpp` only (registration already lists the file in
`tests/fork-sources.txt`; no header change, no new file):

- New helper `normalizedQuarantinePath()` (:68):
  `QDir::cleanPath(QFileInfo(path).absoluteFilePath())`. Verified against the Qt
  docs this session: `absoluteFilePath()` makes a relative path absolute;
  `cleanPath()` normalises separators and resolves `.`/`..` while keeping
  symlinks (unlike canonicalisation, so it cannot hide a different file than
  the one the scan saw). An already-clean absolute path — the only spelling
  current writers produce — is unchanged, so existing cache files load exactly
  as before; a relative/dotted entry now matches, and the next `save()` writes
  the normalised spelling, so old files self-heal instead of being rejected.
- `readQuarantine()` (:249) normalises on load and drops a duplicate entry once
  two spellings collapse to one path (first reason wins, as `addToQuarantine`
  already did).
- `isQuarantined()` (:358), `quarantineReason()` (:368),
  `addToQuarantine()` (:378) and `removeFromQuarantine()` (:386) all normalise
  the incoming path (empty stays empty/false, as before), so every caller and
  sibling path is consistent: scan drops, background scan, the
  `plugin.scan_cache_lookup` read (`ControlCommandsPluginScan.cpp:313`), both
  quarantine commands, and the AU records keyed `/AudioUnits/...` (already
  clean-absolute; `AuComponentTest` passes).

No audio-thread, undo or control-command surface changes: the cache is used
only from the GUI-thread scan (`include/PluginScanCache.h:103`), this adds no
control command, and the only behaviour change is that relative/dotted
quarantine spellings now resolve to the path the scan checks.

## Regression test
`tests/src/core/PluginScanCacheTest.cpp` —
`testRelativeQuarantinePathsAreNormalized` (:364): with the CWD pinned to a
temp dir,
1. a relatively added entry is quarantined for the absolute path the scan
   checks, is stored in normalised form, and a dotted spelling of the same
   file does not create a second entry;
2. a hand-written cache file holding `"libbad.so"` loads as quarantined for
   the absolute path, and the next save stores the absolute spelling;
3. a relative lookup and a dotted removal reach the same entry.

Deterministic: no clock, no sleep, no race — the relative spelling resolves
against the pinned CWD.

## Commands (logs in .../runs/new-p16-168.r1/logs)
Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-168`, branch `bugs/qwen-new-p16-168`.

- RED (test before fix): `cmake --build build --target PluginScanCacheTest` → `build-1.log`, EXIT=0;
  `QT_QPA_PLATFORM=offscreen ./tests/PluginScanCacheTest testRelativeQuarantinePathsAreNormalized` (from `build/`) → `test-red-1.log`, EXIT=1
  (`'cache.isQuarantined(absolutePath)' returned FALSE`, test line 380).
- GREEN (with fix): rebuild → `build-2.log`, EXIT=0; same test → `test-green-new-1.log`, EXIT=0;
  whole family from `build/tests`: `ctest -R PluginScanCacheTest --output-on-failure` → `test-green-family-1.log`, EXIT=0 (1 passed);
  `AuComponentTest` (same quarantine API, `/AudioUnits/...` records) → `test-au-2.log`, EXIT=0 (1 passed).
  (`test-au-1.log` EXIT=8 was only "executable not built yet"; built, then passed.)
- 4b proof: `git diff -- src/core/PluginScanCache.cpp > .../logs/fix.patch` EXIT=0;
  `git apply -R .../logs/fix.patch` EXIT=0; rebuild → `build-4b-red.log`, EXIT=0;
  test → `test-4b-red.log`, EXIT=1 (same failure at line 380, proving the test
  catches the bug); `git apply .../logs/fix.patch` EXIT=0; rebuild zene +
  test → `build-4b-green.log`, EXIT=0; test → `test-4b-green.log`, EXIT=0;
  family again → `test-green-family-2.log`, EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → `feature-check-1.log`, EXIT=0 — all 8 checks PASS (`RESULT: PASS`; base
  be86a89e2; 2 changed files).

## Self-check

### ? The regression test FAILS with your product change reverted and PASSES with it (exit codes).
Proven two ways, both logged. First run against the unfixed code:
`QT_QPA_PLATFORM=offscreen ./tests/PluginScanCacheTest testRelativeQuarantinePathsAreNormalized`
(from `build/`) → `test-red-1.log`, EXIT=1
(`'cache.isQuarantined(absolutePath)' returned FALSE`). Step-4b proof after the
fix: `git diff -- src/core/PluginScanCache.cpp > .../logs/fix.patch` EXIT=0;
`git apply -R .../logs/fix.patch` EXIT=0, rebuild EXIT=0, test → `test-4b-red.log`,
EXIT=1 (same failure); `git apply .../logs/fix.patch` EXIT=0, rebuild EXIT=0,
test → `test-4b-green.log`, EXIT=0. Whole family with the fix:
`ctest -R PluginScanCacheTest` → `test-green-family-2.log`, EXIT=0.

### ? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
No clock, sleep or race at all. The test pins the working directory with
`QDir::setCurrent(m_cacheDir->path())` (restored by an RAII guard) and uses
injected spellings — `"libbad.so"`, `"./libbad.so"` — against the injected
absolute path `m_cacheDir->filePath("libbad.so")`. Nothing depends on the
machine's real plugin directories or on time.

### ? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
The cause is the verbatim comparison/storage in `src/core/PluginScanCache.cpp`,
so the fix normalises at every entry point of that class:
`readQuarantine()` (:249, load), `isQuarantined()` (:358),
`quarantineReason()` (:368), `addToQuarantine()` (:378),
`removeFromQuarantine()` (:386) — one helper, `normalizedQuarantinePath()`
(:68). Callers checked: `PluginFactory.cpp:318` (`dropQuarantinedPlugins`),
`PluginFactoryBackgroundScan.cpp:210-214`, `AuComponent.cpp:225` (pseudo-paths
`/AudioUnits/...` are already clean-absolute and unchanged — `AuComponentTest`
passes, `test-au-2.log` EXIT=0), `ControlCommandsPluginScan.cpp:313-316`
(lookup read), `ControlCommandsPluginScanEdit.cpp:164-271` (both quarantine
commands already require absolute paths and now also agree with normalised
entries). The sibling record paths (`store()`/`lookup()`/`record()`) were left
alone deliberately: records are keyed by the scanner's own absolute paths, not
by user input (see `PluginFactoryScanDetail.h:102,131`).

### ? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
No limit or check was added. `QDir::cleanPath(QFileInfo(p).absoluteFilePath())`
is the identity on every already-clean absolute path — the only spelling the
product's writers ever produced (`PluginFactoryScanDetail.h:102,131`,
`AuComponent.cpp:198`) — so existing cache files load and save byte-identically;
verified by the full `PluginScanCacheTest` family passing (`test-green-family-2.log`,
EXIT=0) including the corrupt/oversized/round-trip cases. A hand-written
relative entry now resolves instead of being silently dead, and duplicates
that collapse to one path keep the first reason (the rule `addToQuarantine`
already had). Nothing on the audio thread (scan cache is GUI-thread only,
`include/PluginScanCache.h:103`), no undo surface, no control command added.

### ? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
Not applicable: the verdict is FIXED (real bug). The RED runs above
(`test-red-1.log` and `test-4b-red.log`, both EXIT=1) are the evidence that it
was not already fixed on this branch.
- Test matrix: normal path (existing absolute entries unchanged — full
  `PluginScanCacheTest` + `AuComponentTest` pass), failure (relative/dotted
  spellings, hand-written relative cache entry), reconfiguration (load→save
  rewrites the normalised spelling; duplicate spellings collapse to one
  entry), audio thread (unchanged — scan-thread only), platform (Qt 5/6 and
  Windows APIs used are in both: `QFileInfo::absoluteFilePath`,
  `QDir::cleanPath`).

## Other findings
None.
