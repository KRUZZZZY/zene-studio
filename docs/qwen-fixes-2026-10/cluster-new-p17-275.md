FIXED

# cluster new-p17-275 - Reindex silently ignores `root` when `path` is also supplied

## The finding

`browser.reindex` declares both `root` and `path` in its schema, and its description offers them as
alternatives ("every root that exists, one root ('root', an id from browser.roots) or one folder
('path', absolute)"). The reader `foldersOf()` returned as soon as `path` was non-empty, so a caller
that named a root AND a folder was answered from the folder alone, without a word, and even a root
id that names nothing at all still "succeeded".

## Verdict: REAL (fixed in this commit)

Pre-fix code on this branch (base `8e48d6bd3`):

- `src/core/ControlCommandsBrowserIndex.cpp:59-70` (before): `foldersOf()` read `path`, and when it
  was non-empty it validated it and `return true;` - the `root` was only read after that branch
  (`:69` old), so it was never consulted when a path was given.
- `src/core/ControlCommandsBrowserIndex.cpp:101` (before: `:95`): `reindex()` validates nothing else;
  the first thing it does is `foldersOf(args, &dirs, &error)`, so the pair went straight to a scan of
  the folder.
- `src/core/ControlCommandsBrowserIndex.cpp:235-238`: both keys are optional strings in the schema
  (`root`, `path`, `features`, `wait`), and none is required - both are legal arguments.

Reproduced before the change (RED run, `logs/test-1-red.log`): the new slot sent
`{path: <test temp dir>, root: "samples", help…}` plus `wait: true`, and the command **succeeded**:

```
FAIL!  : ControlBrowserCommandsTest::reindexRefusesTwoFolderSelectors() Compared values are not the same
   Actual   (both.ok): 1
   Expected (false)  : 0
   Loc: [../../tests/src/core/ControlBrowserCommandsTest.cpp(579)]
```

`both.ok == 1` is the bug: a successful scan that silently dropped the root the caller named.

## The fix

`src/core/ControlCommandsBrowserIndex.cpp:59-73` (one check, at the cause):

- `root` is read before the early return, and a request that names BOTH selectors is refused with
  `ControlErrorKind::InvalidArgs` and a message naming both keys
  (`"'path' and 'root' both name a folder: give one selector, or neither to scan every root that exists"`).
  The check runs before either selector is resolved, so a refused request scans nothing, validates
  neither folder nor root, and leaves the index exactly as it was.
- Everything else is unchanged: `path` alone scans that folder (validated as before), `root` alone
  scans that root (unknown id still `NotFound`), neither scans every existing root. The schema and
  the command description are untouched, so the `ControlCommandsSnapshot` canary does not move and
  no control command was added.

## Siblings and callers checked

- `foldersOf()` has exactly one caller, `reindex()` (`src/core/ControlCommandsBrowserIndex.cpp:101`).
- The GUI calls `browser.reindex` with `features` only (`src/gui/BrowserSearchView.cpp:281`, `:293`);
  no GUI path can name both selectors, so the new refusal cannot fire on a user action.
- Every existing test call to `browser.reindex` uses `path` alone (`LibraryBrowserTest.cpp:362,372`,
  `ControlBrowserCommandsTest.cpp:499,562`, `LibraryMenusTest.cpp:758`), and passes unchanged
  (`logs/test-12-family-final.log`).
- The sibling command that takes both selectors is `browser.query`. It reads them with a different
  reader (`readQueryPath()` / `readQueryRoot()`, `src/core/ControlBrowserSupport.cpp:133-175`) and
  its precedence is defined in that reader's contract - "the optional directory a query walks
  instead of the roots" (`:121-127`) - and implemented in `directoriesFor()`
  (`src/core/BrowserCatalog.cpp:405-424`: "the explicit path when it has one, else the roots the
  query names"). It is a different command with a defined precedence, and it is also the reader
  behind `browser.collection_save` / `browser.collection_run`, whose stored queries are data: making
  it refuse the pair would re-interpret saved collections. It is left as it is and listed under
  Other findings, together with the fact that its precedence is only in the code, not in the
  caller-facing result.
- The GUI never sends both selectors to `browser.query` either (`BrowserSearchView::queryArgs()`,
  `src/gui/BrowserSearchView.cpp:354-377`, inserts `root` only, never `path`).

## Test matrix (step 3)

| Path | Case | Cover |
|---|---|---|
| normal | `path` alone, `wait: true` | still scans: `ok`, `entries > 0` (control in the new slot; older slots unchanged) |
| failure | `path` + `root` | typed `InvalidArgs`, message names both keys |
| failure | `path` + a root id that names nothing | `InvalidArgs` (the pair is refused without resolving the root; `NotFound` would mean the reader had looked it up) |
| failure | refused request leaves no trace | `entries`, `built_ms` unchanged and `running: false` |
| unchanged | `root` alone with an unknown id | still `NotFound` |
| exhaustion | none added: the pair check is constant work; `BrowserIndex::MaxEntries` / `MaxAnalysed` and their bounds are untouched | |
| reconfiguration | the test already points `ZENE_BROWSER_INDEX` at its own file in `initTestCase` (`ControlBrowserCommandsTest.cpp:114-116`); no shared store or config is written | |
| audio thread | the handler runs on the control/UI thread; no audio-path file is touched and nothing is added to any render path | |
| platform | `QFileInfo`/`QDir` only, paths are absolute on every platform; no POSIX-only assumption (the fixture directory is `QTemporaryDir`) | |

## Regression test

`tests/src/core/ControlBrowserCommandsTestParts1.h`, slot
`ControlBrowserCommandsTest::reindexRefusesTwoFolderSelectors` (declared at
`tests/src/core/ControlBrowserCommandsTest.cpp:563`, included at `:673`):

- both selectors -> `ok == false`, `InvalidArgs`, message contains "root" and "path";
- a bogus root id beside a valid path -> `InvalidArgs` (proves the root is not "ignored next to the
  path");
- `entries`, `built_ms` and `running` read through `browser.index_status` before and after the two
  refusals are identical - nothing was scanned;
- `path` alone still scans (`entries > 0`), and `root` alone with a bogus id is still `NotFound` -
  the refusal is the pair's, not the command's.

Deterministic: no clock, sleep, thread or poll. `wait: true` scans synchronously, and the evidence
is the index's own reported status compared before and after.

The slot lives in a new companion file because the slot pushed
`tests/src/core/ControlBrowserCommandsTest.cpp` over the file-length ratchet (528 code lines,
`logs/gates-1.log`; then 502 after moving the slot alone, `logs/gates-2.log`). The repo's Parts
pattern - declarations in the test class, definitions in a companion header included at its end -
brings it back under the limit with margin; the small pre-existing index slot
`indexQueryRejectsNonStringTags` moved with it (same library-index command family). The new file is
registered in `tests/fork-sources.txt:806`.

## Commands and exit codes

Every command ran inside the worktree; test commands from `build/tests`.
`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-275.r1/logs`.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ControlBrowserCommandsTest -j4` (RED build) | 0 | `build-1.log` |
| 2 | `ctest -R '^ControlBrowserCommandsTest$' --output-on-failure` (RED) | **8** - `reindexRefusesTwoFolderSelectors` fails on `both.ok: 1` | `test-1-red.log` |
| 3 | `cmake --build build --target ControlBrowserCommandsTest -j4` (after the fix) | 0 | `build-2.log` |
| 4 | `ctest -R '^ControlBrowserCommandsTest$' --output-on-failure` (GREEN) | 0 - 15 passed | `test-2-green.log` |
| 5 | `git diff -- src/core/ControlCommandsBrowserIndex.cpp > <logs>/fix.patch` | 0 (`DIFF_EXIT=0`) | `proof-4b-final.log` |
| 6 | `git apply -R <logs>/fix.patch` | 0 (`APPLY_REVERSE_EXIT=0`) | `proof-4b-final.log` |
| 7 | `cmake --build build --target ControlBrowserCommandsTest -j4` (reverted) | 0 | `build-8-red-final.log` |
| 8 | `ctest -R '^ControlBrowserCommandsTest$' --output-on-failure` (reverted) | **8** - `FAIL!` at `ControlBrowserCommandsTestParts1.h(41)`, `both.ok: 1` | `test-10-red-final.log` |
| 9 | `git apply <logs>/fix.patch` | 0 (`APPLY_FORWARD_EXIT=0`) | `proof-4b-final.log` |
| 10 | `cmake --build build --target zene ControlBrowserCommandsTest -j4` (restored) | 0 - `zene` relinked (binary 10:23:54, object 10:23:48) | `build-9-green-final.log` |
| 11 | `ctest -R '^ControlBrowserCommandsTest$' --output-on-failure` (restored) | 0 | `test-11-green-final.log` |
| 12 | `ctest -R '^(ControlBrowserCommandsTest\|BrowserTempoKeyTest\|BrowserCatalogTest\|BrowserCollectionStoreWriteTest\|LibraryBrowserTest\|LibraryMenusTest)$' --output-on-failure` | 0 - 6/6 passed | `test-12-family-final.log` |
| 13 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - every gate PASS (table below) | `gates-3.log` |

Steps 5-11 were run twice: once with the slot inline (`proof-4b.log`, `build-4-reverted.log`,
`test-6-red-reverted.log` EXIT 8, `build-5-restored.log`, `test-7-green-restored.log` EXIT 0) and
again after the Parts split, so the recorded proof matches the final files. In the reverted run of
step 8 the slot fails at the first assertion (`both.ok` was 1), not at a build error: the test
compiles against both versions.

## Gate table

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - exit 0 (`logs/gates-3.log`):

```
feature-check kads-new-p17-275 (base 8e48d6bd3, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Files

- `src/core/ControlCommandsBrowserIndex.cpp` (the fix)
- `tests/src/core/ControlBrowserCommandsTest.cpp` (declaration + include of the companion)
- `tests/src/core/ControlBrowserCommandsTestParts1.h` (new: the regression slot and the moved index slot)
- `tests/fork-sources.txt` (registers the new test file)
- `docs/qwen-fixes-2026-10/cluster-new-p17-275.md` (this report)

## Other findings (not fixed here)

1. `BrowserCatalogQueryTest` fails in this environment on two slots
   (`theQueryMatchesNameTagAndMetadata`: tag matched 0 vs 1; `categoryNarrowsTheQueryAndEmptyMeansAny`:
   `store.setCategory(...)` returned FALSE). The tag store is the real user store, and the writes do
   not persist here. It fails identically with the product change reverted
   (`logs/test-6-red-reverted.log`) and with it applied (`logs/test-4-family.log`), so it is
   unrelated to this cluster and was not touched.
2. `browser.query` (and therefore `browser.collection_save` / `browser.collection_run`) still prefers
   `path` silently when both selectors are present (`src/core/ControlBrowserSupport.cpp:133-175`,
   `src/core/BrowserCatalog.cpp:405-424`). Its precedence is defined in the walker, not in the
   caller-facing reply, so it is the same class of surprise as this finding, but a separate command
   and separate data (stored collections). Out of this cluster's scope; recorded for a follow-up.
3. The `Browser|Library` ctest family also lists tests whose binaries are not built in this build
   tree (`BrowserIndexStoreWriteTest`, `BrowserPreviewWindowTest`, `LibraryProjectsTest`,
   `SessionLibrarySaveTest`, ...). They report `Not Run`, not `Failed`; the six that exercise
   `browser.reindex` were built and run (step 12).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R <logs>/fix.patch`, `APPLY_REVERSE_EXIT=0`), rebuilt (`build-8-red-final.log`
  EXIT 0), `ctest -R '^ControlBrowserCommandsTest$'` -> **EXIT 8**, the slot fails with
  `Actual (both.ok): 1 / Expected (false): 0` at `ControlBrowserCommandsTestParts1.h(41)`
  (`logs/test-10-red-final.log`). Restored (`git apply <logs>/fix.patch`,
  `APPLY_FORWARD_EXIT=0`), rebuilt (`build-9-green-final.log` EXIT 0), the same ctest ->
  **EXIT 0** (`logs/test-11-green-final.log`).
- **The test is deterministic; no wall-clock, sleep or race.** It sends `wait: true`, which scans
  synchronously in the calling thread, and compares `browser.index_status`'s `entries`, `built_ms`
  and `running` before and after the refused calls. No timestamps are injected because none are
  compared; no thread, poll or timer is involved. It passed on every run of the fixed binary.
- **The fix is at the cause and complete; every caller and sibling checked.** `foldersOf()` has one
  caller (`reindex()` at `ControlCommandsBrowserIndex.cpp:101`), and no internal caller sends both
  selectors. The only sibling that takes both selectors is `browser.query`, whose `path`-instead-of-
  roots precedence is defined in `readQueryPath()` (`ControlBrowserSupport.cpp:121-160`) and
  `directoriesFor()` (`BrowserCatalog.cpp:405-424`); it is a different command, its stored
  collections are data, and it is left unchanged (Other findings #2). The other 28 `browser.*`
  commands take a file path, a name or no folder at all (`browser.query` alone is the selector
  sibling); none routes into `foldersOf()`.
- **No collateral damage.** The schema and description are untouched (both selectors remain legal;
  only the illegal pair is refused), so `commands_snapshot.json` does not move, and no saved project,
  index or collection changes: the index file format is untouched. `path` alone, `root` alone,
  neither, `features` and `wait` behave exactly as before. The one refusal added cannot hit a caller
  that legitimately passes both, because no legitimate caller does (GUI `queryArgs()` sends `root`
  only; every test and GUI `reindex` call sends `path` only).
- **ALREADY-FIXED / FALSE-POSITIVE does not apply.** The verdict is FIXED; the pre-fix code is quoted
  above (`ControlCommandsBrowserIndex.cpp:59-70` before) and the RED run is the reproduction.
- **Audio thread.** Nothing added runs on it: the change is in a control-command argument reader on
  the control thread. No allocation, lock, wait, I/O or signal was added to any render path, and no
  audio-path file is in the diff.
- **Undo, commands.** `browser.reindex` is `NotMutating` in the reversibility table
  (`src/core/ControlReversibilityTableW3Library.cpp:68`); a refused request records no transaction
  and no undo step, and no command was added or reclassified.
- **Old projects and saved data.** No project, journal, index or store format changed; the flex
  fixture index file still loads (`ControlBrowserCommandsTest` exercises the same
  `ZENE_BROWSER_INDEX` seam). Collections are untouched.
- **Completeness of the acceptance criterion.** The agent path is driven through the real registry
  (`ControlRegistry::invoke`), the same one the control socket uses, in the existing browser test
  binary; the edge case tried is the *bogus root id beside a valid path* (which used to succeed)
  and the *no-scan* assertion.
- **Portability (Qt 5.15 / MSVC / macOS).** No Qt-6-only API, no `QStringView`/`midRef`, no
  `windows.h` macro names, no `std::filesystem`; only `QFileInfo`, `QDir`, `QJsonObject`,
  `QStringLiteral` and `QVERIFY`, all already used in this file.
