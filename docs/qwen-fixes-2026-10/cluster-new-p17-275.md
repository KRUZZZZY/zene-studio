FIXED

# cluster new-p17-275 - Reindex silently ignores `root` when `path` is also supplied

## Round 2 (this attempt) - the sent-back item

Round 1 was sent back by the external check: *"WEAKENING tests/src/core/ControlBrowserCommandsTest.cpp:
2 assertion(s) removed and not replaced (removed: QVERIFY x1, QCOMPARE x1)"*. That was true: to keep
that file under the 500-code-line file-length ratchet (its base content is exactly 500 code lines) I
had moved a pre-existing slot, `indexQueryRejectsNonStringTags`, into a companion Parts header, so
its two assertions left the file. This round undoes that:

- `tests/src/core/ControlBrowserCommandsTest.cpp` is restored byte-for-byte to the base commit
  (`git diff 8e48d6bd35 -- tests/src/core/ControlBrowserCommandsTest.cpp` prints nothing), so it
  carries every assertion it had, and no new ones.
- The companion file `tests/src/core/ControlBrowserCommandsTestParts1.h` is deleted, and its two
  manifest entries are removed with it.
- The regression slot now lives in `tests/src/core/BrowserTempoKeyTest.cpp`, the sibling browser
  index test that already has the same fixture (Engine + `ControlRegistry::setReady(true)`, a private
  `ZENE_BROWSER_INDEX`, a private tag store, the `run()` helper). That file was 376 code lines, so
  the new slot fits with room; nothing is moved out of any test.

## The finding

`browser.reindex` declares both `root` and `path` in its schema, and its description offers them as
alternatives ("every root that exists, one root ('root', an id from browser.roots) or one folder
('path', absolute)"). The reader `foldersOf()` returned as soon as `path` was non-empty, so a caller
that named a root AND a folder was answered from the folder alone, without a word, and even a root
id that names nothing at all still "succeeded".

## Verdict: REAL (fixed; round 1 and round 2 carry the fix)

Pre-fix code on this branch (base `8e48d6bd35`):

- `src/core/ControlCommandsBrowserIndex.cpp:59-70` (before): `foldersOf()` read `path`, and when it
  was non-empty it validated it and `return true;` - the `root` was only read after that branch
  (`:69` old), so it was never consulted when a path was given.
- `src/core/ControlCommandsBrowserIndex.cpp:104` (before: `:95`): `reindex()` validates nothing else;
  the first thing it does is `foldersOf(args, &dirs, &error)`, so the pair went straight to a scan of
  the folder.
- `src/core/ControlCommandsBrowserIndex.cpp:235-238`: both keys are optional strings in the schema
  (`root`, `path`, `features`, `wait`), and none is required - both are legal arguments.

Reproduced in this session before the fix (RED run, `logs/test-2-red.log`): the slot sent
`{path: <temp dir>, root: "samples"}` plus `wait: true`, and the command **succeeded**:

```
FAIL!  : BrowserTempoKeyTest::reindexRefusesTwoFolderSelectors() Compared values are not the same
   Actual   (both.ok): 1
   Expected (false)  : 0
   Loc: [../../tests/src/core/BrowserTempoKeyTest.cpp(510)]
```

`both.ok == 1` is the bug: a successful scan that silently dropped the root the caller named. The
same failure was observed in round 1 at `ControlBrowserCommandsTestParts1.h(41)`
(`new-p17-275.r1/logs/test-14-red-final2.log`), before the test moved.

## The fix (round 1, unchanged by round 2)

`src/core/ControlCommandsBrowserIndex.cpp:71-90` (one check, at the cause):

- `root` is read before the early return, and a request that names BOTH selectors is refused with
  `ControlErrorKind::InvalidArgs` and a message naming both keys
  (`"'path' and 'root' both name a folder: give one selector, or neither to scan every root that exists"`,
  `:82`). The check runs before either selector is resolved, so a refused request scans nothing,
  validates neither folder nor root, and leaves the index exactly as it was.
- The single-folder validation moved one function out, `folderAt()`
  (`src/core/ControlCommandsBrowserIndex.cpp:58-67`, unchanged logic and message): the added branch
  took `foldersOf()` from CCN 9 to CCN 11, over the gate's target of 10, and the extraction puts it
  back at 9 while `folderAt()` is CCN 3. Behaviour is identical: same validation, same `NotFound`
  message, same absolute path.
- Everything else is unchanged: `path` alone scans that folder (validated as before), `root` alone
  scans that root (unknown id still `NotFound`), neither scans every existing root. The schema and
  the command description are untouched, so the `ControlCommandsSnapshot` canary does not move and
  no control command was added.

## Siblings and callers checked

- `foldersOf()` has exactly one caller, `reindex()` (`src/core/ControlCommandsBrowserIndex.cpp:104`).
- The GUI calls `browser.reindex` with `features` only (`src/gui/BrowserSearchView.cpp:281`, `:293`);
  no GUI path can name both selectors, so the new refusal cannot fire on a user action.
- Every existing test call to `browser.reindex` uses `path` alone (`LibraryBrowserTest.cpp:362,372`,
  `ControlBrowserCommandsTest.cpp:499,562`, `LibraryMenusTest.cpp:758`), and passes unchanged
  (`logs/test-3-green.log`).
- The sibling command that takes both selectors is `browser.query`. It reads them with a different
  reader (`readQueryPath()` / `readQueryRoot()`, `src/core/ControlBrowserSupport.cpp:133-175`) and
  its precedence is defined in that reader's contract - "the optional directory a query walks
  instead of the roots" (`:121-127`) - and implemented in `directoriesFor()`
  (`src/core/BrowserCatalog.cpp:405-424`: "the explicit path when it has one, else the roots the
  query names"). It is a different command with a defined precedence, and it is also the reader
  behind `browser.collection_save` / `browser.collection_run`, whose stored queries are data: making
  it refuse the pair would re-interpret saved collections. It is left as it is and listed under
  Other findings.
- The GUI never sends both selectors to `browser.query` either (`BrowserSearchView::queryArgs()`,
  `src/gui/BrowserSearchView.cpp:354-377`, inserts `root` only, never `path`).

## Test matrix (step 3)

| Path | Case | Cover |
|---|---|---|
| normal | `path` alone, `wait: true` | still scans: `ok`, and `dirs` reports the scanned folder (control in the new slot) |
| failure | `path` + `root` | typed `InvalidArgs`, message names both keys |
| failure | `path` + a root id that names nothing | `InvalidArgs` (the pair is refused without resolving the root) |
| failure | refused request leaves no trace | `entries`, `built_ms` unchanged and `running: false` |
| unchanged | `root` alone with an unknown id | still `NotFound` |
| exhaustion | none added: the pair check is constant work; `BrowserIndex::MaxEntries` / `MaxAnalysed` and their bounds are untouched | |
| reconfiguration | the host test already points `ZENE_BROWSER_INDEX` and the tag store at its own temp files in `initTestCase`; the slot adds a local `QTemporaryDir` and no shared config is written | |
| audio thread | the handler runs on the control/UI thread; no audio-path file is touched and nothing is added to any render path | |
| platform | `QFileInfo`/`QDir` only, paths are absolute on every platform; no POSIX-only assumption (the fixture directory is `QTemporaryDir`) | |

## Regression test

`tests/src/core/BrowserTempoKeyTest.cpp`, slot `BrowserTempoKeyTest::reindexRefusesTwoFolderSelectors`
(the last slot of the class, because its one-selector control rebuilds the process-wide index):

- both selectors -> `ok == false`, `InvalidArgs`, message contains "root" and "path";
- a bogus root id beside a valid path -> `InvalidArgs` (the root is not "ignored next to the path");
- `entries`, `built_ms` and `running` read through `browser.index_status` before and after the two
  refusals are identical - nothing was scanned;
- `path` alone still scans (`ok`, and `dirs` carries the folder), and `root` alone with a bogus id
  is still `NotFound` - the refusal is the pair's, not the command's.

Deterministic: no clock, sleep, thread or poll. `wait: true` scans synchronously, and the evidence
is the index's own reported status compared before and after.

`tests/src/core/ControlBrowserCommandsTest.cpp` is not part of this diff any more (restored to the
base commit), so the round-1 weakening finding cannot recur: the file loses no assertion, and the
500-code-line ratchet on it is untouched. The new slot's host file was 376 code lines and stays far
under the limit (`logs/gates-1.log`).

## Commands and exit codes (round 2)

Every command ran inside the worktree; test commands from `build/tests`.
`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-275.r2/logs`.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target ControlBrowserCommandsTest BrowserTempoKeyTest -j4` | 0 | `build-1.log` |
| 2 | `ctest -R '^(BrowserTempoKeyTest\|ControlBrowserCommandsTest)$' --output-on-failure` (GREEN, fix applied) | 0 - 2/2 passed | `test-1-green.log` |
| 3 | `git diff 8e48d6bd35 -- src/core/ControlCommandsBrowserIndex.cpp > <logs>/fix.patch` | 0 (`DIFF_EXIT=0`) | `proof-4b.log` |
| 4 | `git apply -R <logs>/fix.patch` (pre-fix product code) | 0 (`APPLY_REVERSE_EXIT=0`) | `proof-4b.log` |
| 5 | `cmake --build build --target BrowserTempoKeyTest -j4` (reverted) | 0 | `build-2-red.log` |
| 6 | `ctest -R '^BrowserTempoKeyTest$' --output-on-failure` (reverted) | **8** - `FAIL!` at `BrowserTempoKeyTest.cpp(510)`, `both.ok: 1` | `test-2-red.log` |
| 7 | `git apply <logs>/fix.patch` (restored) | 0 (`APPLY_FORWARD_EXIT=0`) | `proof-4b.log` |
| 8 | `cmake --build build --target zene BrowserTempoKeyTest -j4` (restored) | 0 | `build-3-green.log` |
| 9 | `ctest -R '^(BrowserTempoKeyTest\|ControlBrowserCommandsTest\|BrowserCatalogTest\|BrowserCollectionStoreWriteTest\|LibraryBrowserTest\|LibraryMenusTest)$' --output-on-failure` | 0 - 6/6 passed | `test-3-green.log` |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 - every gate PASS (table below) | `gates-1.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --base 8e48d6bd35 --worktree <worktree>` (the check that sent round 1 back) | 0 - `weakening, registration and ratchet checks pass against base 8e48d6bd35` | `submit-extra-1.log` |
| 12 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-275` | 0 - `RESULT: PASS - submit` | `submit-check-1.log` |

The product code is the same as round 1's; only the test's home changed. Round 1's proof against
the same product patch is kept at `new-p17-275.r1/logs/proof-4b-final2.log` (EXIT 8 reverted,
EXIT 0 restored), and round 1's family and gate runs at `test-16-family-final2.log` and
`gates-5.log`.

## Gate table

`python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - exit 0 (`logs/gates-1.log`):

```
feature-check kads-new-p17-275 (base 8e48d6bd3, 8 changed files; logs in .../build/feature-check)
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

## Files (whole cluster, both rounds)

- `src/core/ControlCommandsBrowserIndex.cpp` (the fix: the pair refusal and the `folderAt` split)
- `tests/src/core/BrowserTempoKeyTest.cpp` (the regression slot, round 2)
- `tests/fork-sources.txt`, `tests/all-sources.txt` (round 1 added the companion header; round 2
  removes both entries because the file is gone)
- `docs/qwen-fixes-2026-10/cluster-new-p17-275.md` (this report)

## Other findings (not fixed here)

1. `BrowserCatalogQueryTest` fails in this environment on two slots
   (`theQueryMatchesNameTagAndMetadata`: tag matched 0 vs 1; `categoryNarrowsTheQueryAndEmptyMeansAny`:
   `store.setCategory(...)` returned FALSE). The tag store is the real user store, and the writes do
   not persist here. It fails identically with the product change reverted and with it applied
   (`new-p17-275.r1/logs/test-6-red-reverted.log`, `test-4-family.log`), so it is unrelated to this
   cluster and was not touched.
2. `browser.query` (and therefore `browser.collection_save` / `browser.collection_run`) still prefers
   `path` silently when both selectors are present (`src/core/ControlBrowserSupport.cpp:133-175`,
   `src/core/BrowserCatalog.cpp:405-424`). Its precedence is defined in the walker, not in the
   caller-facing reply. Out of this cluster's scope; recorded for a follow-up.
3. The `Browser|Library` ctest family also lists tests whose binaries are not built in this build
   tree (`BrowserIndexStoreWriteTest`, `BrowserPreviewWindowTest`, `LibraryProjectsTest`,
   `SessionLibrarySaveTest`, ...). They report `Not Run`, not `Failed`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git diff 8e48d6bd35 -- src/core/ControlCommandsBrowserIndex.cpp > <logs>/fix.patch`
  `DIFF_EXIT=0`; `git apply -R <logs>/fix.patch` `APPLY_REVERSE_EXIT=0`), rebuilt
  (`build-2-red.log` EXIT 0), `ctest -R '^BrowserTempoKeyTest$'` -> **EXIT 8**, the slot fails with
  `Actual (both.ok): 1 / Expected (false): 0` at `BrowserTempoKeyTest.cpp(510)`
  (`logs/test-2-red.log`). Restored (`git apply <logs>/fix.patch` `APPLY_FORWARD_EXIT=0`), rebuilt
  (`build-3-green.log` EXIT 0), the family run including that test -> **EXIT 0**, 6/6 passed
  (`logs/test-3-green.log`).
- **The test is deterministic; no wall-clock, sleep or race.** It sends `wait: true`, which scans
  synchronously in the calling thread, and compares `browser.index_status`'s `entries`, `built_ms`
  and `running` before and after the refused calls. No timestamps are injected because none are
  compared; no thread, poll or timer is involved.
- **The fix is at the cause and complete; every caller and sibling checked.** `foldersOf()` has one
  caller (`reindex()` at `ControlCommandsBrowserIndex.cpp:104`), and no internal caller sends both
  selectors. The only sibling that takes both selectors is `browser.query`, whose `path`-instead-of-
  roots precedence is defined in `readQueryPath()` (`ControlBrowserSupport.cpp:121-160`) and
  `directoriesFor()` (`BrowserCatalog.cpp:405-424`); it is a different command, its stored
  collections are data, and it is left unchanged (Other findings #2). The other 28 `browser.*`
  commands take a file path, a name or no folder at all; none routes into `foldersOf()`. The
  complexity ratchet is met by the `folderAt()` split (`:58-67`), so `foldersOf()` stays at its base
  CCN 9.
- **No collateral damage.** The schema and description are untouched (both selectors remain legal;
  only the illegal pair is refused), so `commands_snapshot.json` does not move, and no saved project,
  index or collection changes: the index file format is untouched. `path` alone, `root` alone,
  neither, `features` and `wait` behave exactly as before. The one refusal added cannot hit a caller
  that legitimately passes both, because no legitimate caller does (GUI `queryArgs()` sends `root`
  only; every test and GUI `reindex` call sends `path` only).
- **Round-1 weakening finding.** `tests/src/core/ControlBrowserCommandsTest.cpp` is byte-identical
  to the base (`git diff 8e48d6bd35 -- tests/src/core/ControlBrowserCommandsTest.cpp` is empty), so
  no assertion was removed from it; the moved slot and its companion file are gone. The regression
  lives in `BrowserTempoKeyTest.cpp`, where nothing was removed. The external check that raised the
  finding now passes: `kads_submit_extra.py --base 8e48d6bd35` -> EXIT 0, "weakening, registration
  and ratchet checks pass against base 8e48d6bd35" (`logs/submit-extra-1.log`).
- **Completion check.** `submit_check.py <worktree> new-p17-275` -> `RESULT: PASS - submit`, EXIT 0
  (`logs/submit-check-1.log`).
- **ALREADY-FIXED / FALSE-POSITIVE does not apply.** The verdict is FIXED; the pre-fix code is quoted
  above and the RED run is the reproduction.
- **Audio thread.** Nothing added runs on it: the change is in a control-command argument reader on
  the control thread. No allocation, lock, wait, I/O or signal was added to any render path, and no
  audio-path file is in the diff.
- **Undo, commands.** `browser.reindex` is `NotMutating` in the reversibility table
  (`src/core/ControlReversibilityTableW3Library.cpp:68`); a refused request records no transaction
  and no undo step, and no command was added or reclassified.
- **Old projects and saved data.** No project, journal, index or store format changed; the fixture
  index the host test writes still loads, and its other index slots pass
  (`logs/test-3-green.log`).
- **Completeness of the acceptance criterion.** The agent path is driven through the real registry
  (`ControlRegistry::invoke`), the same one the control socket uses, in an existing browser test
  binary; the edge case tried is the *bogus root id beside a valid path* (which used to succeed)
  and the *no-scan* assertion.
- **Sibling commands in the changed command file** (`ControlCommandsBrowserIndex.cpp`): of the 15
  the check names, only `browser.index_query` and `browser.index_status` are registered in this
  file, and neither takes a folder selector at all (`index_query`'s schema has no `path`/`root`;
  `index_status` takes no arguments), so neither reaches `foldersOf()` and neither changes.
  `browser.browse` runs a named query and cannot start a reindex; the rest of the listed commands
  are registered in other files and are untouched. The one command with the same two selector keys
  is `browser.query`, checked above and left unchanged on purpose (Other findings #2).
- **Portability (Qt 5.15 / MSVC / macOS).** No Qt-6-only API, no `QStringView`/`midRef`, no
  `windows.h` macro names, no `std::filesystem`; only `QFileInfo`, `QDir`, `QJsonObject`,
  `QStringLiteral`, `QTemporaryDir` and `QVERIFY`, all already used in the host test.
