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
absolute-path lookup (`:220`, cached=true for a real module) exercises the
same handler on the valid path.

### Round-2 note: why round 1's proof did not fit

Round 1's submission was rejected on proof fit, not on the fix: the green
run exited 8 because this build tree contained no built plugin modules
(`build/plugins/` held per-plugin CMake subdirectories but no `.so` files),
so the instance scanned 0 candidate files and two unrelated
`plugin.rescan`-transaction checks failed — identically on the unmodified
baseline — masking the clean pass of the new check. Round 2 builds the
`amplifier` plugin target (`build-amplifier-1.log` EXIT=0, producing
`build/plugins/libamplifier.so`), so the test scans a real module and the
full test passes with the fix: `test-green-1.log` / `test-green-2.log`
EXIT=0. The 4b proof below is therefore clean in both directions (the
patch file is taken against the base commit `48f5457fdc`, since the fix is
already committed on this branch).

## Commands and exit codes (this session)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-46.r2/logs/`.

```
cmake --build build --target amplifier -j4    # build-amplifier-1.log EXIT=0 (provides libamplifier.so)
ctest -R '^ControlPluginScanCommands$'        # test-green-1.log      EXIT=0 (with the fix, full pass)

git diff 48f5457fdc..HEAD -- src/core/ControlCommandsPluginScan.cpp > fix.patch   # EXIT=0
git apply -R logs/fix.patch                   # EXIT=0
cmake --build build --target zene -j4         # build-red-1.log       EXIT=0
ctest -R '^ControlPluginScanCommands$'        # test-red-1.log        EXIT=8 (ONLY failure: the new relative-path check, {})
git apply logs/fix.patch                      # EXIT=0
cmake --build build --target zene -j4         # build-green-2.log     EXIT=0
ctest -R '^ControlPluginScanCommands$'        # test-green-2.log      EXIT=0

ctest -R 'PluginScan|ControlPluginScan'       # test-family-1.log     EXIT=0 (whole family, with the fix)
python3 .../feature_check.py <worktree>       # feature-check-1.log   EXIT=0 — all PASS
  fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  no-tautology / doc-figures / complexity (no new item) / file-length (no new item)
```

## Test matrix

| path | what drives it | result |
| --- | --- | --- |
| normal | absolute path never scanned → `cached:false, record:null`; absolute real module → `cached:true` | existing checks at `tests/control-plugin-scan-commands.py:202-206,220`; pass with the fix (`test-green-2.log` EXIT=0) |
| failure (the bug) | relative path `plugins/effect.so` | requires `invalid_args`; FAILED without fix (`{}`), passes with fix |
| empty path | `{"path": ""}` | `invalid_args`, unchanged (existing check `:207-209`) |
| reconfiguration | sibling quarantine verbs already reject relative paths | untouched; guard now identical (`ControlCommandsPluginScanEdit.cpp:164,223`) |
| audio thread | handler runs on the model thread inside a command; no audio/process code touched | by inspection of the product diff (1 file) |
| platform | `QFileInfo::isAbsolute()` only, already used by siblings; no new Qt API | builds as logged above |

## Self-check

- **CRITICAL — regression-test proof.** Clean both ways: with the product
  fix reverted (`git apply -R fix.patch`, rebuild EXIT=0), the test fails
  with exactly one failure — the new relative-path check (`{}` instead of
  `invalid_args`) — `test-red-1.log` EXIT=8. With the fix re-applied
  (rebuild EXIT=0), the full test passes: `test-green-1.log` and
  `test-green-2.log` EXIT=0. (Round 1's green run exited 8 solely because
  the build tree had no plugin modules; round 2 builds `amplifier` first —
  see the round-2 note above.)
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
  FIXED; the bug reproduced on this tree before the fix (`test-red-1.log`
  EXIT=8, the relative-path check failing with `{}`).
- **Registration.** No new files; both changed files already registered.
  `feature_check.py` EXIT=0 (all PASS, `feature-check-1.log`).

## Other findings

- Round 1 observed (and round 2 confirmed as environmental, not a product
  defect): with no built plugin `.so` files in the build tree,
  `ControlPluginScanCommands` failed two rescan-transaction checks and
  `ControlPluginScanBackground` failed its amplifier-vendor check. After
  building the `amplifier` target, the whole `PluginScan|ControlPluginScan`
  family passes (`test-family-1.log` EXIT=0). The build tree state is
  environmental; nothing in the product changed for it.
- `PluginScanCacheTest` / `PluginScanWorkerTest` binaries were absent from
  the fresh build tree in round 1 (`Not Run`); in round 2 the family run
  includes them and passes (`test-family-1.log` EXIT=0).
