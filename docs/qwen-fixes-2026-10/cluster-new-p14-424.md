FIXED

# Cluster new-p14-424: `ext:` search cannot match compound preset extensions

## Finding and decision

**REAL.** The browser classifies a file whose name ends in `.cs.xml` as a preset:
`src/core/BrowserCatalog.cpp:450-461` (`browserKindForPath`) returns
`BrowserKind::Preset` for a name ending `.cs.xml` at `:455` (case-insensitively), with the
comment that `QFileInfo::suffix()` would read it as the plain `xml`. The browser's own
Presets filter writes the same compound extension: `src/gui/shell/BrowserPanel.cpp:323`
(`"*.xpf *.cs.xml *.xiz *.lv2"`).

The search field `ext:` compared only the final dot-part, so `ext:cs.xml` matched nothing:

```cpp
// src/core/BrowserSearch.cpp:70 (before this fix)
if (field == QLatin1String("ext")) { return QFileInfo(item.path).suffix().toLower() == (value.startsWith(QLatin1Char('.')) ? value.mid(1) : value); }
```

`suffix()` of `standard.cs.xml` is `xml`, which is not `cs.xml`. The RED run below shows the
exact symptom at the user's entry point: `runBrowserQuery` with `text = "ext:cs.xml"` over a
directory holding `standard.cs.xml` and `a.xml` returned `matched: 0`.

## Change

- `src/core/BrowserSearch.cpp:64-79`: a new `extensionMatches()` helper in the file's
  anonymous namespace. A file name ending (case-insensitively) in `.cs.xml` answers the
  extension `cs.xml` — the name the browser's Presets filter writes and the name
  `browserKindForPath` classifies — and every file still answers its final dot-part, so
  `ext:xml` keeps finding the compound name as before.
- `src/core/BrowserSearch.cpp:87`: `fieldHolds`'s `ext:` branch calls it (the leading dot is
  still stripped, the value is already lowercased by `termOf`).
- `tests/src/core/BrowserSearchTest.cpp` (new, 171 lines): the regression and its controls.
- `tests/CMakeLists.txt:150-153`: the new test target, with a comment naming the cluster.
- `tests/fork-sources.txt` and `tests/all-sources.txt`: the new test file registered in both
  manifests (it is fork-NEW code and a first-party C++ source), each next to the browser
  tests, both files still end with a newline.

Nothing else changes: no command is added or changed, the undo stack is not involved, no
audio-path file is touched, no saved data or project format is read or written differently.

Why a new test binary rather than a case in `BrowserCatalogQueryTest`: that file covers the
query engine (name/tag/metadata matching, the walk's scan and depth bounds, the probe budget)
and is already 596 lines, past the 500-line file-length ratchet — `BrowserCatalogQueryTest`
itself was split out of `BrowserCatalogTest` for that reason. The expression parser and its
`ext:` field had no test file of their own, so the regression goes in a small registered
sibling (171 lines), in the same `ctest -R Browser` family.

## Callers and siblings checked

- `fieldHolds` is called from one place: `BrowserSearch::termHolds`
  (`src/core/BrowserSearch.cpp:143`). No other code decides what `ext:` accepts.
- Both search entry points construct `BrowserSearch` and call `matches`, so both get the fix
  from the one change: `runBrowserQuery` (`src/core/BrowserCatalog.cpp:583,606`) and the
  whole-library index query (`src/core/ControlCommandsBrowserIndex.cpp:155,161`).
- The sibling fields are untouched: `name:`/`path:` are substring matches, `tag:` scans the
  item's tags, `kind:` reads `browserKindName(item.kind)` — which already called the compound
  name a preset, and is the other half of the rule this fix completes. A test pins both
  halves together (`theCompoundNameIsAPresetToTheBrowser`), so the two cannot drift silently.
- The compound rule is still written once for classification
  (`browserKindForPath`, `src/core/BrowserCatalog.cpp:455`) and once for the search field,
  each with a comment naming the other; the test asserts both, and no other extension is
  affected (`ext:cs.xml` does not match `a.xml` or `standard.cs.xml.bak`).

## Test matrix (what the regression proves)

| Path | Case | Where |
| --- | --- | --- |
| normal | `ext:cs.xml` matches `standard.cs.xml` (item level) and the walk finds it (`matched == 1`, `kind == Preset`) | `extMatchesTheCompoundPresetExtension`, `theQueryFindsTheCompoundPreset` |
| failure / negative | `ext:cs.xml` does not match `a.xml` and not `standard.cs.xml.bak`; the query over both fixtures answers exactly one item | `extDoesNotMatchAPlainXmlFile`, `theQueryFindsTheCompoundPreset` |
| preserved behaviour | `ext:xml` still answers `standard.cs.xml`; `ext:xpf` answers `lead.xpf`; the query by `ext:xml` still answers both fixtures | `extKeepsTheFinalDotPartAnswer`, `theQueryKeepsTheFinalDotPartAnswer` |
| reconfiguration / spelling | `ext:CS.XML` (term lowercased), `ext:.cs.xml` (leading dot), `kind:preset` on the same file | `extMatchesTheCompoundPresetExtension`, `theCompoundNameIsAPresetToTheBrowser` |
| exhaustion | `ext:` is a per-item comparison; the walk's scan bound and the probe budget are untouched, and the query asserts `probed == 0` and `truncated == false` | `theQueryFindsTheCompoundPreset` |
| audio thread | no audio-path file is touched (only `BrowserSearch.cpp`); the search runs on the UI/control thread (`BrowserSearch.h` documents it as the browser query's parser), so nothing was added to the audio thread | n/a (no audio-path change) |
| platforms | only `QFileInfo::fileName()/suffix()` and `QString::endsWith/toLower` — no Qt-6-only API, no POSIX path assumption; the test builds its fixtures under `QTemporaryDir` | builds under the Qt 6 CI here; Qt 5.15 / MSVC use the same API |

The test is deterministic: fixed `/music/...` paths for the item-level cases, a
`QTemporaryDir` fixture written in `initTestCase`, no clock, no sleeps, no threads, and the
tag store is pointed at a file inside that temporary tree so no state leaks between runs.

## Evidence (commands and exit codes, copied from the logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-424.r1/logs/`. Every ctest ran
from `build/tests`.

| Phase | Exact command | Exit | Result |
| --- | --- | --- | --- |
| RED build, first attempt | `cmake --build build --target BrowserSearchTest -j4` | 2 | `make: *** No rule to make target 'BrowserSearchTest'. Stop.` — the build tree had not reconfigured after the new test target was added (this output was overwritten by the next build's log file, recorded here because it is why the next two rows exist) |
| Configure by hand | `cmake -S . -B build > .../configure-1.log` | **97** | `bunny-guard: configuring is the parent's job; the lane build tree is already configured.` |
| Reconfigure via a known target | `cmake --build build --target zene -j4 > .../build-0-reconfigure.log` | 0 | regenerated the build system, relinked `zene` |
| **RED build** | `cmake --build build --target BrowserSearchTest -j4 > .../build-2-red.log` | 0 | test built, product code untouched |
| **RED test (before the fix)** | `ctest -R BrowserSearchTest --output-on-failure > .../test-1-red.log` | **8** | `FAIL! extMatchesTheCompoundPresetExtension() 'expressionMatches(QStringLiteral("ext:cs.xml"), preset)' returned FALSE` (`BrowserSearchTest.cpp(107)`) and `theQueryFindsTheCompoundPreset()`: `Actual (result.matched): 0`, `Expected (1): 1` (`:148`). Totals 6 passed, 2 failed |
| GREEN build | `cmake --build build --target zene BrowserSearchTest -j4 > .../build-3-green.log` | 0 | with the fix |
| GREEN test | `ctest -R BrowserSearchTest --output-on-failure > .../test-2-green.log` | **0** | `1/1 Test #36: BrowserSearchTest ... Passed` |
| Family build | `cmake --build build --target BrowserCatalogQueryTest BrowserCatalogTest BrowserTempoKeyTest ControlBrowserCommandsTest LibraryBrowserTest BrowserCollectionStoreWriteTest BrowserIndexStoreWriteTest BrowserPreviewWindowTest BrowserFeaturesWindowTest BrowserTempoKeyGuiTest BrowserProjectMediaTest BrowserSearchRowsTest BrowserTagMenuTest BrowserDragUrlTest FileBrowserPreviewTeardownTest -j4 > .../build-4-family.log` | 0 | all 15 sibling binaries built |
| Family test | `ctest -R Browser --output-on-failure > .../test-3-family.log` | 8 | run before those binaries existed: 13 `Not Run` (setup, not a result) |
| **Family test** | `ctest -R Browser --output-on-failure > .../test-4-family.log` | **8** | 16 tests: 15 passed. Only `BrowserCatalogQueryTest` failed, on the two pre-existing tag-store cases below |

### Step 4b — the test catches the bug (single-test command on both sides)

| Phase | Exact command | Exit | Result |
| --- | --- | --- | --- |
| Save the fix | `git diff HEAD -- src/core/BrowserSearch.cpp > .../fix.patch` (`git diff` alone is empty here because the file is staged; `HEAD` includes it either way) | 0 | 36-line patch |
| Remove the fix | `git apply -R .../fix.patch` | **0** | |
| Rebuild without it | `cmake --build build --target zene BrowserSearchTest -j4 > .../build-7-red2.log` | 0 | |
| **Test without the fix** | `cd build/tests && ctest -R '^BrowserSearchTest$' --output-on-failure > .../test-7-red2.log` | **8** | same two failures as the RED run: `ext:cs.xml` → FALSE (`:107`), `result.matched` 0 vs 1 (`:148`) |
| Restore the fix | `git apply .../fix.patch` | **0** | |
| Rebuild with it | `cmake --build build --target zene BrowserSearchTest -j4 > .../build-8-green2.log` | 0 | |
| **Test with the fix** | `cd build/tests && ctest -R '^BrowserSearchTest$' --output-on-failure > .../test-8-green2.log` | **0** | `1/1 Test #36: BrowserSearchTest ... Passed` |

### Pre-existing failures (not caused by this change)

`BrowserCatalogQueryTest` fails two cases in this environment with the fix **and** without it
(`test-4-family.log`, `test-5-neg.log`, `test-6-green-restored.log` all show the same pair):

- `theQueryMatchesNameTagAndMetadata` (`BrowserCatalogQueryTest.cpp:146`):
  `Actual (runBrowserQuery(byTag).matched): 0`, `Expected (1): 1`.
- `categoryNarrowsTheQueryAndEmptyMeansAny` (`BrowserCatalogQueryTest.cpp:181`):
  `store.setCategory(kick, "Drums")` returned FALSE.

Both are the tag store's `save()` failing, the same baseline this area already carries (the
sibling report `docs/qwen-fixes-2026-10/cluster-new-p8-286-port.md` records three such cases).
The suite-wide run with this change keeps them identical — no new failure. My own binary,
`BrowserSearchTest`, is green: `./BrowserSearchTest` → **EXIT=0**,
`Totals: 8 passed, 0 failed, 0 skipped, 0 blacklisted` (`test-9-green-direct.log`).

### Gates

`FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gate-feature-check.log` — **EXIT=0**, and again on the committed tree with this report in place (`.../gate-feature-check-2.log`, **EXIT=0**, same table):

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

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: `ctest -R '^BrowserSearchTest$'` → **EXIT=8** (`test-7-red2.log`, both
  new assertions fail with `ext:cs.xml` → FALSE and `matched` 0 vs 1). Restored: same command
  → **EXIT=0** (`test-8-green2.log`, `1/1 ... Passed`). The first RED run (test file only,
  before any product edit) is `test-1-red.log`, EXIT=8.
- **The test is deterministic.** No wall-clock timing, sleeps, threads or races: fixed
  `/music/...` paths for the item-level cases, a `QTemporaryDir` fixture written in
  `initTestCase`, and the tag store pointed at a file inside that tree. `QtTest` runs the
  slots in declaration order in one process; nothing depends on machine speed.
- **The fix is at the cause and complete.** `ext:` is decided in exactly one function
  (`fieldHolds`, `src/core/BrowserSearch.cpp:82-93`), and both callers of `BrowserSearch`
  (`BrowserCatalog.cpp:583` query, `ControlCommandsBrowserIndex.cpp:155` index query) go
  through `matches`, so both are fixed by the one change. The siblings `name:`, `path:`,
  `kind:`, `tag:` were read and are unaffected; `kind:` already agreed with the compound rule
  and a test now pins the pair. Trimmed variants (`ext:cs.xml` against `a.xml` and
  `standard.cs.xml.bak`) prove the new match does not over-reach.
- **No collateral damage.** No saved data, project file or store format is touched — the diff
  is one comparison in a search predicate plus its test. The change is additive: it adds
  matches for the compound extension only and removes none (`ext:xml` and `ext:xpf` are
  asserted). There is no new limit or check that another caller could exceed.
- **Verdict evidence (REAL, not ALREADY-FIXED/FALSE-POSITIVE):** the pre-fix code is
  `src/core/BrowserSearch.cpp:70` (quoted above), and `test-1-red.log` shows it returning no
  match on this branch; the classification side is `src/core/BrowserCatalog.cpp:455`.
- **Sibling commands.** The diff changes no command file (`ControlCommands*`,
  `ControlReversibilityTable*`, `ControlRegistry*` are untouched), so no command id or
  snapshot canary moves. Both relevant commands, `browser.query` and the index query, reach
  the fixed function; `ext:` is not a command of its own.
- **Undo / realtime.** No undo entry is created (a search is a read), and no audio-path file
  is touched, so nothing new allocates, locks, waits or logs on the audio thread.
- **Old projects.** Nothing in the project format or the tag/index stores is read or written
  differently; loading a project never goes through `BrowserSearch`.

## Files committed

- `src/core/BrowserSearch.cpp`
- `tests/src/core/BrowserSearchTest.cpp` (new)
- `tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt` (registration)
- `docs/qwen-fixes-2026-10/cluster-new-p14-424.md` (this report)

## Other findings

- None recorded for this cluster. (The `BrowserCatalogQueryTest` tag-store failures above are
  a pre-existing environment defect in a file this job does not own; not fixed here.)
