FIXED

# cluster new-p17-246: the query test writes tags to the default user store

Verdict: REAL, fixed in the test fixture. Branch `bugs/qwen-new-p17-246`, base `8e48d6bd35`. `$W` is the worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-246`; `$L` is the log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-246.r1/logs`. The only changed source file is `tests/src/core/BrowserCatalogQueryTest.cpp` (this report is the second file in the commit); no product code, schema, saved data or control command changes.

## (a) The finding (verbatim)

> BUG 14: The query test writes tags to the default user store
>   where: `tests/src/core/BrowserCatalogQueryTest.cpp:142`
>   what: The test calls `BrowserTagStore::add()` before redirecting the store with `openAt()`. Its cleanup changes the store path only after the test cases have already added tags.
>   when: Run this test with the normal user configuration. The fixture tags can be persisted in the user’s `browser-tags.json`, leaving entries for temporary paths.
>   fix: Point the store at a file inside the temporary directory during test setup, before any query or tag operation.

Line 142 is still the `add()` call in the unfixed file; the line numbers below are from this session.

## (b) Why it is real

1. `BrowserTagStore::storePath()` (`src/core/BrowserTagStore.cpp:150-153`) returns `m_path` when it is set, and `browserTagStorePath()` otherwise. `save()` (`src/core/BrowserTagStore.cpp:200-238`) writes that path with `QSaveFile`, and every mutation (`add` at `:286`, `remove` at `:317`, `setCategory` at `:364`, `clearCategory` at `:394`) calls `save()` and rolls back when it fails.
2. `browserTagStorePath()` (`src/core/BrowserCatalog.cpp:563-568`) is `<ConfigManager::workingDir()>/browser-tags.json` - the user's own library.
3. In the unfixed test, `initTestCase` (`BrowserCatalogQueryTest.cpp:80-93` in the committed file) wrote the fixture tree but never redirected the store. The first case called `BrowserTagStore::instance().add(m_wave, QStringLiteral("favourite"))` at `:142`, and `categoryNarrowsTheQueryAndEmptyMeansAny` called `setCategory()` at `:181-182`, both on the default path. `cleanupTestCase` (`:95-100`) redirects only after every case has run, so it cannot help. In the fixed file those same calls are at `:165` and `:204-205`; the unfixed `:146`/`:181` locations are the ones the failure log `test-1.log` names.
4. Observed, unfixed: with a scratch HOME whose `Documents/Zene Studio` exists, one run of the binary wrote `<HOME>/Documents/Zene Studio/browser-tags.json` holding tags for two temporary paths (`$L/user-store-evidence.log`, produced from the run in `$L/test-2.log`):

```
"/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-246.r1/tmp/BrowserCatalogQueryTest-LHLGyz/kick_48k.wav": ["favourite"],
"/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-246.r1/tmp/BrowserCatalogQueryTest-lLbEDg/kick_48k.wav": ["favourite"]
```

5. Observed, unfixed, with the real HOME (which has no `~/Documents/Zene Studio`, `ls -ld` EXIT 2): the same default path made `add()`/`setCategory()` fail, so two cases failed (`$L/test-1.log`, EXIT 8: `theQueryMatchesNameTagAndMetadata` matched 0, expected 1, line 146; `categoryNarrowsTheQueryAndEmptyMeansAny` `setCategory` returned FALSE, line 181). `docs/qwen-fixes-2026-10/cluster-new-p15-2.md` recorded these same two failures as an "unrelated environment issue"; this missing redirect is their cause.
6. Siblings: every other test that tags redirects before its first tag. `BrowserCatalogTest.cpp` opens its own file in each tag case (`:247` before `:253`, `:283` before `:288`); `BrowserTempoKeyTest.cpp:138`, `ControlBrowserCommandsTest.cpp:122`, `BrowserTagMenuTest.cpp:78`, `BrowserTempoKeyGuiTest.cpp:129` and `LibraryMenusTest.cpp:200` redirect in `initTestCase`. `BrowserCatalogQueryTest` was the only one that did not.

## (c) The fix and the regression test

- Fix, `tests/src/core/BrowserCatalogQueryTest.cpp:83-88` (`initTestCase`): `BrowserTagStore::instance().openAt(<tempdir>/browser-tags.json)` before the fixtures are written, so every case - and every query or tag operation - runs against a file inside the temporary tree. `cleanupTestCase` is unchanged and still leaves the store inside the tree.
- Regression test, `tests/src/core/BrowserCatalogQueryTest.cpp:106-117`, slot `theStoreFileIsInsideTheTemporaryTree()` (declared before every case that tags): it requires `storePath() != browserTagStorePath()`, requires the store file's directory to be the fixture directory, and requires a tag written through `add()` to reach that file. Without the redirect it fails at the first check (`:109` in the committed file, `:103` in the reverted file the RED logs name) with "the fixture points the tag store at the user's own file"; with it, it passes and proves the redirect is live rather than a string that merely looks right.
- No `QSKIP`, `QEXPECT_FAIL` or other skip was added anywhere.

## (d) Commands, logs and EXIT codes

Run from `$W` unless `build/tests` is stated.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Baseline build (unfixed tree) | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-1.log` | 0 |
| Baseline test (unfixed) | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-1.log` | 8: 14 passed, 2 failed (the two store-path failures above) |
| User-store proof, unfixed | `cd build/tests && HOME="$L/scratch-home" QT_QPA_PLATFORM=offscreen ./BrowserCatalogQueryTest` | `test-2.log`, content in `user-store-evidence.log` | 0: 16 passed; the store file was created outside the tree |
| RED build (guard test only, no fix) | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-2.log` | 0 |
| **RED test** | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-3.log` | **8**: `theStoreFileIsInsideTheTemporaryTree` FAIL at `:103`, "the fixture points the tag store at the user's own file"; 14 passed, 3 failed |
| GREEN build (fix applied) | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-3.log` | 0 |
| **GREEN test** | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-4.log` | **0**: 1/1 passed |
| GREEN test, totals and user-store check | `cd build/tests && HOME="$L/scratch-home2" QT_QPA_PLATFORM=offscreen ./BrowserCatalogQueryTest` | `test-5.log`, `user-store-evidence.log` | 0: 17 passed, 0 failed; `<HOME>/Documents/Zene Studio` is empty |
| 4b: diff of the changed file | `git diff -- tests/src/core/BrowserCatalogQueryTest.cpp > "$L/fix-full.patch"` | `fix-full.patch` | 0 |
| 4b: fix hunk only | `sed -n '1,17p' "$L/fix-full.patch" > "$L/fix.patch"` | `fix.patch` | 0 |
| 4b: reverse dry run | `git apply -R --check "$L/fix.patch"` | (shell output: `CHECK_EXIT=0`) | 0 |
| 4b: revert the fix | `git apply -R "$L/fix.patch"` | `revert-fix.log` | 0 |
| 4b: rebuild reverted | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-4.log` | 0 |
| **4b RED run** | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-6.log` | **8**: `theStoreFileIsInsideTheTemporaryTree` FAIL at `:103`; 3 failed |
| 4b: reapply the fix | `git apply "$L/fix.patch"` | `apply-fix.log` | 0 |
| 4b: rebuild with the fix | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-5.log` | 0 |
| **4b GREEN run** | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-7.log` | **0**: 1/1 passed |
| Family build | `cmake --build build -j4 --target BrowserCatalogTest BrowserCollectionStoreWriteTest BrowserDragUrlTest BrowserFeaturesWindowTest BrowserIndexStoreWriteTest BrowserPreviewWindowTest BrowserProjectMediaTest BrowserSearchRowsTest BrowserTagMenuTest BrowserTempoKeyGuiTest BrowserTempoKeyTest ControlBrowserCommandsTest FileBrowserPreviewTeardownTest LibraryBrowserTest` | `build-6.log` | 0 |
| Family test | `cd build/tests && ctest -R 'Browser\|ControlBrowserCommands' --output-on-failure` | `test-8.log` | 0: 15/15 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py "$W"` | `gate-1.log` | 0: `RESULT: PASS`, every gate PASS |

Note on 4b: the finding names the test file as the defect, so there is no product file to diff. The reverted "product change" is exactly the `initTestCase` redirect hunk, kept separately in `fix.patch`, while the regression slot stays in place - which is what makes the RED run a test of the new slot rather than of a missing test. After the reapply, `git diff` of the file is byte-identical to the tested version (`final-diff.patch` vs `fix-full.patch`, `diff` EXIT 0).

## (e) Gate table

`feature_check.py "$W"`, EXIT 0:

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

No new file, so `tests/fork-sources.txt` is unchanged; the changed file is already listed there (`tests/fork-sources.txt:2830`). No header changed.

## Self-check

- **The regression test FAILS with the fix reverted and PASSES with it (exit codes).** `$L/test-6.log` EXIT 8: `theStoreFileIsInsideTheTemporaryTree` FAIL at line 103 with "the fixture points the tag store at the user's own file" (the run with `fix.patch` reverse-applied). `$L/test-7.log` EXIT 0: the same case PASS after `git apply fix.patch`, rebuilt (`build-5.log` EXIT 0). The first RED/GREEN pair is the same result before the patch round-trip: `test-3.log` EXIT 8 (guard only), `test-4.log` EXIT 0 (guard + fix).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It has no clock, sleep, thread or timeout. It uses fixed file names inside the `QTemporaryDir` that `initTestCase` already owns, asserts a path identity and performs one `add()`; its two refusals are exact and order-free. The `guard` tag it adds is the only state it introduces, and the cases after it are unaffected (`test-4.log`, `test-5.log`, `test-8.log` all pass). No timestamps needed because nothing depends on time.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the missing store redirect in the setup; `initTestCase` runs before every case, so every tag and category operation in the file (`add` at `:165` and `:239`, `setCategory` at `:204-205`, `clearCategory` at `:227`, the round-trip `openAt`s at `:264`, `:279`, `:284`) now runs after it. Siblings already did this and are unchanged: `BrowserCatalogTest.cpp:247,283`, `BrowserTempoKeyTest.cpp:138`, `ControlBrowserCommandsTest.cpp:122`, `BrowserTagMenuTest.cpp:78`, `BrowserTempoKeyGuiTest.cpp:129`, `LibraryMenusTest.cpp:200`. No product file, no header and no command is touched.
- **No collateral damage: old projects and saved data load as before, no new limit or check.** No product code or store format changed: `BrowserTagStore::load()` and `save()` are untouched, so a user's existing `browser-tags.json` is read exactly as before, and the test simply never points at it. Nothing outside the temporary tree is read or written by this test now (`user-store-evidence.log`: the scratch HOME's `Documents/Zene Studio` stays empty, versus the two temporary-path entries written before the fix). The family run passes 15/15 (`test-8.log`), including the two cases that used to fail here.
- **ALREADY-FIXED or FALSE-POSITIVE proof:** not applicable; the verdict is FIXED. The REAL evidence is in section (b), including the store file the unfixed binary wrote.

## Other findings

- `docs/qwen-fixes-2026-10/cluster-new-p15-2.md` listed the two `BrowserCatalogQueryTest` failures as an "unrelated environment issue" caused by the missing working directory. This job shows the actual cause was the unredirected store, and fixes it; the note is not a new defect.
- Nothing else was changed, and no unrelated defect was repaired here.
