FIXED

# new-p8-46 — Relative scan-cache lookup paths return misleading misses

Verdict: **FIXED** (the bug is real on this branch and the fix is in this pass).

## The finding, checked against this tree

`src/core/ControlCommandsPluginScan.cpp:290-298` (before the fix) —
`handleScanCacheLookup` read `path` and rejected only the empty string:

```cpp
const QString path = args.value(QStringLiteral("path")).toString();
if (path.isEmpty())
```

Its own error text already said the path must be "absolute, exactly the path
the scan saw". A relative input (`plugins/effect.so`) was then fed to three
different semantics in `appendLookupFields` (`:271-284`):

- `cache.record(path)` — exact-string lookup (`PluginScanCache.cpp:325`,
  `m_files.constFind(path)`, no normalization);
- `cache.lookup(file)` — keys on `file.absoluteFilePath()`
  (`PluginScanCache.cpp:296-298`);
- `file.exists()` — resolves a relative path against the process CWD.

plus `cache->isQuarantined(path)` (`:313`), an exact-string compare
(`PluginScanCache.cpp:346-353`). Records store absolute paths
(`include/PluginScanCache.h:62`, `filePath; //!< absolute path`) and the
scanner matches quarantine via `isQuarantined(file.absoluteFilePath())`
(`src/core/PluginFactory.cpp:318`), so a relative input can never be a
correct cache key as passed: it returns `cached:false`, `file_exists:false`,
`record:null` — a misleading miss indistinguishable from "never scanned" —
instead of `invalid_args`.

The sibling handlers already enforce the contract this handler's text
promised: `handleQuarantineAdd`
(`src/core/ControlCommandsPluginScanEdit.cpp:164`) and
`handleQuarantineRemove` (`:223`) both reject
`path.isEmpty() || !QFileInfo(path).isAbsolute()` with `InvalidArgs`.

## The fix

`src/core/ControlCommandsPluginScan.cpp:293` — the lookup handler now uses
the identical guard, before any cache or file access, and its message names
the offending value (matching the siblings' "Got '%2'" shape):

```cpp
if (path.isEmpty() || !QFileInfo(path).isAbsolute())
{
    return ControlResult::failure(ControlErrorKind::InvalidArgs,
        QStringLiteral("plugin.scan_cache_lookup needs 'path': the path of a plugin file, as the cache "
            "stores it (absolute, exactly the path the scan saw). Got '%1'").arg(path));
}
```

`QFileInfo` was already included (`:57`). The fix is at the handler boundary,
not inside `PluginScanCache::record`/`isQuarantined`/`lookup`: those APIs are
shared by the scanner (`PluginFactory`), which already passes
`absoluteFilePath()` keys, so changing their semantics would risk breaking
scan/quarantine matching. Normalizing via `absoluteFilePath()` in the
handler was rejected for the same reason the scout gave: it would silently
accept CWD-relative input, contradicting the sibling quarantine verbs.
`appendLookupFields` has exactly one caller (`:309`), now guarded; every
other caller of `record`/`lookup`/`isQuarantined` already passes absolute
paths. No command id, description or schema changed, so the
ControlCommandsSnapshot canary is untouched; the handler is read-only, so
there is no undo/journal/project-compatibility impact. The crashbot scenario
(`tools/crashbot/scenarios/plugin-scan-cache-0001.json:29`) already passes an
absolute path and is unaffected.

## Regression test

`tests/control-plugin-scan-commands.py:210-213`, inside `check_lookup`,
next to the existing empty-path `invalid_args` check:

```python
relative = session.typed_error("plugin.scan_cache_lookup", {"path": "plugins/effect.so"})
problems.require(relative.get("kind") == "invalid_args",
                 "a relative path is invalid_args, not a misleading miss "
                 "(cached:false/file_exists:false against the CWD): %r" % (relative,))
```

Deterministic: a single synchronous socket round-trip against the real
binary; no sleeps, timers, timestamps or races. The existing positive
absolute-path lookup (`:220`, cached=true for a real module) is a
conditional half of this test — see the environment note below.

### Environmental caveat (pre-existing, not this change)

`ControlPluginScanCommands` also fails two unrelated checks on this tree,
with and without this fix, because the build tree contains no built plugin
modules: `build/plugins/` holds per-plugin CMake subdirectories but no
`.so` files, so the instance scans 0 candidate files,
`check_rescan_hides_and_restores` is SKIPPED, and
`check_transactions_and_rescan_undo` cannot find the `plugin.rescan`
irreversible transaction. Evidence: baseline run (test change reverted,
no product change) `test-baseline-1.log` EXIT=8 with exactly those two
failures; with the regression test and no product fix, `test-red-1.log`
EXIT=8 with those two plus the new relative-path failure; with the fix,
`test-green-1.log` / `test-green-proof-1.log` EXIT=8 with only the two
pre-existing failures. The relative-path check itself is unaffected by the
missing plugins — it needs no plugin files. I did not build the plugin
modules; that is outside this bug's scope (see Other findings).

## Commands and exit codes (this session)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-46.r1/logs/`.

```
ctest -R '^ControlPluginScanCommands$'   # test added, no product fix
  test-red-1.log      EXIT=8   (new relative-path check FAILED with {} — ok:true miss, as predicted)
git checkout -- tests/control-plugin-scan-commands.py   # EXIT=0 (baseline isolation)
ctest -R '^ControlPluginScanCommands$'   # baseline
  test-baseline-1.log EXIT=8   (only the 2 pre-existing rescan-transaction failures)
cmake --build build --target zene -j4   # build-green-1.log   EXIT=0
ctest -R '^ControlPluginScanCommands$'   # test-green-1.log    EXIT=8 (only the 2 pre-existing failures)
```

4b — the test must catch the bug:

```
git diff -- src/core/ControlCommandsPluginScan.cpp > logs/fix.patch   # EXIT=0
git apply -R logs/fix.patch                                            # EXIT=0
cmake --build build --target zene -j4                                  # build-red-proof-1.log   EXIT=0
ctest -R '^ControlPluginScanCommands$'                                 # test-red-proof-1.log    EXIT=8 (3 failures incl. relative-path)
git apply logs/fix.patch                                               # EXIT=0
cmake --build build --target zene -j4                                  # build-green-proof-1.log EXIT=0
ctest -R '^ControlPluginScanCommands$'                                 # test-green-proof-1.log  EXIT=8 (2 pre-existing failures only)
```

Family (with the fix; the two C++ unit tests were not built in this tree,
so they were built and run separately):

```
ctest -R 'PluginScan|ControlPluginScan'           # test-family-1.log EXIT=8 (2 Not Run: binaries missing; ControlPluginScanCommands + ControlPluginScanBackground fail on pre-existing environment issues)
cmake --build build --target PluginScanCacheTest PluginScanWorkerTest -j4   # build-unit-1.log EXIT=0
ctest -R 'PluginScanCacheTest|PluginScanWorkerTest'                          # test-unit-1.log  EXIT=0
```

Gates:

```
python3 .../feature_check.py <worktree>   # feature-check-1.log EXIT=0 — all PASS
  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  no-tautology / doc-figures / complexity (no new item) / file-length (no new item)
```

## Test matrix

| path | what drives it | result |
| --- | --- | --- |
| normal | absolute path never scanned → `cached:false, record:null`; absolute real module → `cached:true` (conditional, see caveat) | existing checks at `tests/control-plugin-scan-commands.py:202-206,220`; pass in every run |
| failure (the bug) | relative path `plugins/effect.so` | requires `invalid_args`; FAILED without fix (`{}`), passes with fix |
| empty path | `{"path": ""}` | `invalid_args`, unchanged (existing check `:207-209`) |
| reconfiguration | sibling quarantine verbs already reject relative paths | untouched; guard now identical (`ControlCommandsPluginScanEdit.cpp:164,223`) |
| audio thread | handler runs on the model thread inside a command; no audio/process code touched | by inspection of `git diff` (2 files) |
| platform | `QFileInfo::isAbsolute()` only, already used by siblings; no new Qt API | builds as logged above |

## Self-check

- **CRITICAL — regression-test proof.** The new check FAILS without the
  product fix and passes with it, on the *same* check: `test-red-1.log`
  (EXIT=8, relative check failed with `{}`) and `test-red-proof-1.log`
  (EXIT=8, same failure after `git apply -R` of `fix.patch`) vs
  `test-green-1.log` / `test-green-proof-1.log` (EXIT=8 overall **only**
  because of the two pre-existing environment failures; the relative-path
  check no longer appears in the failure list). The overall test exit is
  non-zero in both states due to the missing-plugin environment issue
  documented above — the relative-path check's own pass/fail is what flips.
- **Deterministic.** One synchronous socket call; no sleeps, timers,
  timestamps or races.
- **Cause and completeness.** The cause was the handler accepting a path
  shape its own contract forbids. The guard now matches both siblings
  exactly (`path.isEmpty() || !QFileInfo(path).isAbsolute()`, `InvalidArgs`,
  message naming the value). `appendLookupFields` has one caller; no other
  path into `record`/`lookup`/`isQuarantined` changes. `PluginScanCache`
  itself is untouched.
- **No collateral damage.** Absolute paths behave exactly as before
  (existing never-scanned and positive-lookup checks pass in every run);
  nothing is persisted, so old projects and cache files load as before; a
  relative path was never a valid cache key, so no legitimate caller is
  rejected. No command added; no id/schema/description changed.
- **Realtime / undo.** Read-only handler; no audio-thread code, no
  allocation/lock/logging added on any hot path; no transaction recorded,
  undo unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable.** Verdict is
  FIXED; the bug reproduced on this tree before the fix
  (`test-red-1.log`, `test-red-proof-1.log`).
- **Registration.** No new files; both changed files already registered.
  `feature_check.py` EXIT=0 (all PASS, `feature-check-1.log`).

## Other findings

- `ControlPluginScanCommands`' two pre-existing failures and
  `ControlPluginScanBackground`'s failure ("the built-in amplifier's vendor
  must be 'Zene Studio': []", `test-family-1.log`) trace to this build tree
  having no built plugin `.so` files under `build/plugins/`. Outside this
  bug; not fixed here.
- `PluginScanCacheTest` / `PluginScanWorkerTest` binaries were absent from
  this build tree (`Not Run` in `test-family-1.log`); built on demand and
  passing (`test-unit-1.log` EXIT=0).
