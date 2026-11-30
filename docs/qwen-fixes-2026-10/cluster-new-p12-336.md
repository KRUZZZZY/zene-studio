FIXED - cluster new-p12-336: an unreadable directory now marks the search incomplete

# Cluster new-p12-336: unreadable directories produced a falsely complete search

**Verdict: FIXED**

## Evidence

The finding is real on this branch. The walk that answers `browser.query` filtered its entries with
`QDir::Readable`:

- Before: `src/core/BrowserCatalog.cpp:350-351` built `QDirIterator entries(dirPath, QDir::Files |
  QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable);`. A directory the user cannot read is then
  not even listed by its parent, so `walkMayDescend` (`:317`) never queues it and `skippedForDepth`
  (`:327`) never sees it. Nothing was appended for it, `*truncated` stayed false, and the result
  claimed to be the whole answer while the files below that directory were never looked at
  (`readDirectory` was the finding's line 274; it is at `:395-420` now).
- The second entry point is the root itself: `filesUnder` (`:426`) calls `readDirectory` on
  `query.path` with no parent listing above it, so an unreadable root produced an empty result with
  `truncated: false` as well.
- After: `readDirectory` (`src/core/BrowserCatalog.cpp:395-420`) checks the directory it is about to
  read (`:397-406`, `isDir() && !isReadable()` sets `*truncated`) and classifies every entry it does
  see with `entryHidesFiles` (`:343-372`): an unreadable FILE stays out of the answer and spends no
  scan budget exactly as the filter left it, an unreadable non-symlink directory sets `*truncated`
  (`unreadableDirectory`, `:333-341`). `QDir::Readable` is gone from the iterator (`:407`), because
  that filter is what hid the entry.
- The contract now says so: `include/BrowserCatalog.h:238-242` (`BrowserQueryResult::truncated`) and
  the `readDirectory`/`filesUnder` comments (`src/core/BrowserCatalog.cpp:384-393`, `:422-425`).

Mechanism, measured on this machine (Qt 6.12.0, uid 1000) with a throwaway program, not with the
product: `logs/probe-qtdir-parity.log`. On a tree holding `readable.wav` (0644), `secret.wav` (0000),
`open/` (0755), `locked/` (0000), `link-ok.wav` and `link-secret.wav`:

- `QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable` lists `open`, `readable.wav`,
  `link-ok.wav` only.
- The same iterator without `QDir::Readable` lists those three plus `locked` (`isReadable() == false`,
  `isDir() == true`), `secret.wav` and `link-secret.wav` (`isReadable() == false`).

So the explicit `isReadable()` check reproduces the filter exactly for what is listed, and adds only
the truncation signal for an unreadable directory. `logs/probe-qtdir-readable.log` shows the same
filter hiding an unreadable directory in a readable parent, and an unreadable directory itself
yielding no entries.

Callers and siblings checked:

- `readDirectory` has one caller, `filesUnder` (`src/core/BrowserCatalog.cpp:426`, the call at
  `:434`); `filesUnder` has one caller, `runBrowserQuery` (`:617`, the walk at `:637-646`, the
  `filesUnder` call at `:640`). One walk, one place to report.
- The wire: `src/core/ControlCommandsBrowser.cpp:168` copies `found.truncated` into the
  `browser.query` result, and `src/gui/BrowserSearchView.cpp:85-88` shows the "search stopped early"
  line from it. No command, argument or schema changed.
- Sibling deliberately not changed: `openListing` (`src/core/BrowserIndex.cpp:192-195`) filters the
  index walk with the same `QDir::Readable`. Its `Status::truncated` is the 50,000-entry cap AND the
  loop condition (`src/core/BrowserIndex.cpp:214`, `while (... && !walk->status.truncated)`), so
  reusing it for an unreadable directory would abort a scan at the first locked folder — a different
  defect with a different fix. Listed under Other findings.

## Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| normal | a readable tree reports `truncated: false` and finds its file | `unreadableDirectoryMarksTheAnswerIncomplete`, first block (`tests/src/core/BrowserCatalogQueryTest.cpp:635-641`) |
| failure (below the root) | a readable root holding an unreadable directory: the hidden file is absent and the result says so | same slot, `:643-651` |
| failure (the root) | `query.path` is the unreadable directory: no match, `truncated: true` | same slot, `:653-657` |
| exhaustion | the scan and probe budgets still report `truncated` | `scanLimitBoundsTheWalkOverDirectories` (`:469`), `probeLimitReportsTruncation` (`:590`) — unchanged and passing |
| reconfiguration | the walk over configured roots and over `query.path` share `readDirectory`; both are exercised (`roots` tests in `theQueryMatchesNameTagAndMetadata`, explicit `path` in every case) | unchanged |
| audio thread | not reached: `runBrowserQuery` is called from the control handler (`ControlCommandsBrowser.cpp:157-158`) and the search view, never from a process period. The change adds no allocation, lock, wait or log to any render path | code read |
| platform | the permission half is `#ifdef Q_OS_UNIX` (`:621-658`), the precedent `theStoreKeyIsCanonical` uses; `QFile::setPermissions` cannot deny read on Windows, so the case would measure nothing there. The product code uses only `QFileInfo`/`QDirIterator` API present in Qt 5.15 and Qt 6 (`next()` + `fileInfo()`, never `nextFileInfo()`) | `:621`, `:386` |

## Regression test

`tests/src/core/BrowserCatalogQueryTest.cpp`, slot `unreadableDirectoryMarksTheAnswerIncomplete`
(`:619`, body `:619-659`), helper `LockedDirectory` (`:77-95`, removes a directory's permissions and
restores them when the case ends so the temporary tree stays removable whatever an assertion did).

- Deterministic: no clock, sleep, thread or race. The hole is a real directory whose permissions are
  cleared with `QFile::setPermissions` before the query and restored after it; `QVERIFY2(lock.isLocked())`
  (`:644`) fails rather than passing quietly if the platform ignores the permission.
- Asserts the harm, not only the flag: `hiding.matched == 1` (`:650`) is the file below the lock
  being absent from the answer, and `hiding.truncated` (`:651`) is the answer saying it is a prefix.
- The control block (`:635-641`) pins the other direction: a tree with nothing to hide in must NOT be
  reported incomplete, so a fix that sets the flag always fails here.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-336.r1/logs`. Builds and tests
were run from the worktree and from `build/tests` as noted, never piped.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| RED build (test added, product unchanged) | `cmake --build build --target BrowserCatalogQueryTest -j4` | `build-1-red.log` | 0 |
| RED test | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-1-red.log` | 8 |
| GREEN build (fix + header) | `cmake --build build --target zene BrowserCatalogQueryTest BrowserCatalogTest LibraryBrowserTest ControlBrowserCommandsTest -j4` | `build-2-green.log` | 0 |
| GREEN family | `cd build/tests && ctest -R '^(BrowserCatalogQueryTest\|BrowserCatalogTest\|LibraryBrowserTest\|ControlBrowserCommandsTest)$' --output-on-failure` | `test-2-green.log` | 8 (see baseline below) |
| browser test targets | `cmake --build build -j4 --target BrowserTempoKeyTest BrowserCollectionStoreWriteTest BrowserIndexStoreWriteTest BrowserPreviewWindowTest BrowserFeaturesWindowTest BrowserTempoKeyGuiTest BrowserProjectMediaTest BrowserTagMenuTest BrowserDragUrlTest` | `build-3-browser-targets.log` | 0 |
| browser family, all 13 | `cd build/tests && ctest -R 'Browser' --output-on-failure` | `test-3-browser-family.log` | 8 (12/13, see below) |
| 4b save patch | `git diff -- src/core/BrowserCatalog.cpp include/BrowserCatalog.h > logs/fix.patch` | `fix.patch` | 0 |
| 4b reverse | `git apply -R logs/fix.patch` | - | 0 |
| 4b reversed build | `cmake --build build --target zene BrowserCatalogQueryTest -j4` | `build-4-reversed.log` | 0 |
| 4b reversed test | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-4b-reversed.log` | 8 (new case FAILS at `:651`) |
| 4b re-apply | `git apply logs/fix.patch` | - | 0 |
| 4b re-applied build | `cmake --build build --target zene BrowserCatalogQueryTest -j4` | `build-5-reapplied.log` | 0 |
| 4b re-applied test | `cd build/tests && ctest -R '^BrowserCatalogQueryTest$' --output-on-failure` | `test-5-reapplied.log` | 8 (new case PASSES; the baseline cases still fail) |
| slot green | `cd build/tests && ./BrowserCatalogQueryTest unreadableDirectoryMarksTheAnswerIncomplete` | `test-6-slot-green.log` | 0 |
| gates, first run | `python3 .../feature_check.py <worktree>` | `gates-1.log` | 1 |
| refactor build (complexity) | `cmake --build build --target zene BrowserCatalogQueryTest BrowserCatalogTest LibraryBrowserTest ControlBrowserCommandsTest -j4` | `build-8-green-refactor.log` | 0 |
| family after refactor | `cd build/tests && ctest -R 'Browser' --output-on-failure` | `test-10-family-after-refactor.log` | 8 (12/13) |
| gates, second run | `python3 .../feature_check.py <worktree>` | `gates-2.log` | 0 |
| final 4b save patch | `git diff -- src/core/BrowserCatalog.cpp include/BrowserCatalog.h > logs/fix.patch` | `fix.patch` (149 lines) | 0 |
| final 4b reverse | `git apply -R logs/fix.patch` | - | 0 |
| final 4b reversed build | `cmake --build build --target zene BrowserCatalogQueryTest -j4` | `build-9-reversed-final.log` | 0 |
| final 4b RED (slot) | `cd build/tests && ./BrowserCatalogQueryTest unreadableDirectoryMarksTheAnswerIncomplete` | `test-11-slot-red-final.log` | 1 |
| final 4b re-apply | `git apply logs/fix.patch` | - | 0 |
| final 4b re-applied build | `cmake --build build --target zene BrowserCatalogQueryTest -j4` | `build-10-reapplied-final.log` | 0 |
| final 4b GREEN (slot) | `cd build/tests && ./BrowserCatalogQueryTest unreadableDirectoryMarksTheAnswerIncomplete` | `test-12-slot-green-final.log` | 0 |
| family in the final state | `cd build/tests && ctest -R 'Browser' --output-on-failure` | `test-13-family-post-4b.log` | 8 (12/13) |

What the logs say:

- RED (`test-1-red.log`): `FAIL! : BrowserCatalogQueryTest::unreadableDirectoryMarksTheAnswerIncomplete()
  'hiding.truncated' returned FALSE. (a file below an unreadable directory was skipped without a
  word)`, `Totals: 14 passed, 3 failed`.
- Reversed (`test-11-slot-red-final.log`, EXIT 1): the same assertion, same line.
- GREEN (`test-12-slot-green-final.log`, EXIT 0): `PASS : BrowserCatalogQueryTest::
  unreadableDirectoryMarksTheAnswerIncomplete()`, `Totals: 3 passed, 0 failed, 0 skipped`.
- Family in the final state (`test-13-family-post-4b.log`): `92% tests passed, 1 tests failed out of
  13`; the one failing executable is `BrowserCatalogQueryTest`, for the two cases below. The other
  twelve — `BrowserTempoKeyTest`, `BrowserCatalogTest`, `ControlBrowserCommandsTest`,
  `BrowserCollectionStoreWriteTest`, `BrowserIndexStoreWriteTest`, `LibraryBrowserTest`,
  `BrowserPreviewWindowTest`, `BrowserFeaturesWindowTest`, `BrowserTempoKeyGuiTest`,
  `BrowserProjectMediaTest`, `BrowserTagMenuTest`, `BrowserDragUrlTest` — pass.

Pre-existing failures, not caused by this change and not fixed here: `theQueryMatchesNameTagAndMetadata`
(`BrowserCatalogQueryTest.cpp:170`, `runBrowserQuery(byTag).matched` 0, expected 1) and
`categoryNarrowsTheQueryAndEmptyMeansAny` (`:205`, `store.setCategory(...)` returned FALSE). Both are
`BrowserTagStore` edits, not walk behaviour; they fail identically in `test-1-red.log`, where the
product code was untouched (only the test file had changed). The same two cases and lines are the
recorded baseline in `docs/qwen-fixes-2026-10/cluster-new-p17-241.md:80`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`, table copied
from `gates-2.log`, unpiped EXIT=0:

```
feature-check kads-new-p12-336 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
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

The first gate run (`gates-1.log`, EXIT=1) failed the complexity ratchet:
`NEW: new function over target: lmms::readDirectory@363-413@src/core/BrowserCatalog.cpp (CCN 11)`.
`readDirectory` was not in `tests/complexity-baseline.tsv`, so the added branches made it exceed the
target. I split the per-entry classification out into `entryHidesFiles`
(`src/core/BrowserCatalog.cpp:343-372`). `python3 -m lizard src/core/BrowserCatalog.cpp` now measures
`readDirectory@395-420` at CCN 7, `entryHidesFiles@352-372` at 5, `unreadableDirectory@337-341` at 4
and `filesUnder@426-442` at 6. No baseline or limit was changed.

Registration: no new file. `src/core/BrowserCatalog.cpp` is already in `tests/fork-sources.txt:1704`
(and `tests/all-sources.txt:1626`), `include/BrowserCatalog.h` in `tests/fork-sources.txt:255`; the
test file was already registered. `fork-sources` and `no-upstream-regression` pass, and
`tests/fork-sources.txt` ends with a newline (checked with `od -c`).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** RED:
   `test-1-red.log` (only the test file changed, product code untouched) EXIT 8 with
   `FAIL! : ... unreadableDirectoryMarksTheAnswerIncomplete() 'hiding.truncated' returned FALSE`.
   Reverted with `git apply -R logs/fix.patch` and rebuilt (`build-9-reversed-final.log` EXIT 0):
   `./BrowserCatalogQueryTest unreadableDirectoryMarksTheAnswerIncomplete` →
   `test-11-slot-red-final.log` EXIT 1, same assertion at `:651`. Re-applied with
   `git apply logs/fix.patch` and rebuilt (`build-10-reapplied-final.log` EXIT 0): same command →
   `test-12-slot-green-final.log` EXIT 0, `PASS`. The ctest runs show the same pair
   (`test-4b-reversed.log` vs `test-5-reapplied.log`).
2. **The test is deterministic.** No wall clock, sleep, thread or race. The seam is the filesystem
   permission itself: `LockedDirectory` (`tests/src/core/BrowserCatalogQueryTest.cpp:77-95`) clears a
   real directory's permissions with `QFile::setPermissions` before the query and restores them in its
   destructor; no value is injected and none is timed. `QVERIFY2(lock.isLocked())` (`:644`) makes the
   case fail loudly instead of passing on a platform where the permission cannot be removed. The
   answer is read from the synchronous `runBrowserQuery` call, so there is nothing to wait for.
3. **The fix is at the cause and complete.** REAL, not already fixed: `QDir::Readable` in the
   iterator (`src/core/BrowserCatalog.cpp:350-351` before the change) hid the unreadable directory,
   and no other code set `truncated` for it. The hole is reported where the walk learns about it: the
   directory it is about to read (`:397-406`) and each entry it classifies (`:412-417`). Both routes
   into the same function are covered — a directory below a readable root and the queried root
   itself. Callers: `readDirectory` ← `filesUnder` (`:426`, call `:434`) ← `runBrowserQuery` (`:617`,
   call `:640`), one walk and one place to report; the flag's only consumer
   (`ControlCommandsBrowser.cpp:168`) and its GUI reader (`BrowserSearchView.cpp:85-88`) carry it
   unchanged. Sibling checked and deliberately not changed: `openListing`
   (`src/core/BrowserIndex.cpp:192-195`) — its `Status::truncated` is the loop condition at `:214`,
   so the same trick would abort a scan; named under Other findings with that evidence.
4. **No collateral damage.** Old projects and saved data load exactly as before: nothing persisted
   changes — no store, save format, project field or wire schema is touched (`browser.tag.*`, the
   index file and `.mmp` loading are untouched). An unreadable FILE is still excluded and still
   spends no scan budget (the `readable` test decides the decrement, `:415-416`), an LV2 bundle is
   still one item, a symlinked or hidden directory still never makes the answer incomplete, and a
   path that does not exist still answers empty and complete (`isDir()` gates the root check,
   `:399`). No limit or check was added, so no caller can be newly rejected. The whole 13-test
   `Browser` family ran before and after with the same result (`test-3-browser-family.log`,
   `test-13-family-post-4b.log`: 12 of 13 pass, the same two pre-existing `BrowserTagStore` cases
   fail in both).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, so this item does not
   apply. The evidence for the alternative verdicts is item 3: the code path existed and was wrong.
6. **Realtime, undo and commands.** No render code is touched; `runBrowserQuery` runs on the control
   thread (`ControlCommandsBrowser.cpp:157-158`). No allocation, lock, wait or log was added to any
   process path. No control command was added, so `ControlCommandsSnapshot` and its canary are
   untouched. No undo step is involved (the query is read-only).
7. **Registration and gates.** Table above, EXIT=0; the complexity failure of the first run is
   reported with its fix. No new file, so no registration line was needed.
8. **`git status` clean** after the commit; the worktree holds only the commit's files.
9. **Completion check** (`submit_check.py`, logs/submit-check-1.log, EXIT=0):
   `PASS commits on the branch`, `PASS working tree clean`, `PASS report
   docs/qwen-fixes-2026-10/cluster-new-p12-336.md`, `PASS tests added or changed`,
   `PASS gates (feature_check.py)`, `RESULT: PASS - submit`. Its five ASK items are answered by
   items 1-5 above.

## Files committed

- `src/core/BrowserCatalog.cpp` (fix: `unreadableDirectory`, `entryHidesFiles`, `readDirectory`)
- `include/BrowserCatalog.h` (comment only: what `truncated` now covers)
- `tests/src/core/BrowserCatalogQueryTest.cpp` (`LockedDirectory` + `unreadableDirectoryMarksTheAnswerIncomplete`)
- `docs/qwen-fixes-2026-10/cluster-new-p12-336.md` (this report)

## Other findings

- `src/core/BrowserIndex.cpp:192-195` (`openListing`) hides an unreadable directory from the index
  walk the same way, and `BrowserIndex::Status::truncated` cannot carry it: the same flag is the loop
  condition at `:214`, so setting it there would abort the scan at the first locked folder. A correct
  fix needs a separate "unreadable" state on the index status. Not fixed here (different search,
  different defect).
- `src/gui/BrowserSearchView.cpp:87` says "the search stopped early, so narrow it to see the rest"
  for every `truncated` result. For a depth-limited or unreadable directory, narrowing cannot reveal
  the missing files. Pre-existing wording, and changing it would be a `src/gui` change outside this
  finding.
- `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata` and
  `categoryNarrowsTheQueryAndEmptyMeansAny` fail on this tree for `BrowserTagStore` edits (`:170`,
  `:205`) before and after this change; they are the baseline recorded in
  `cluster-new-p17-241.md:80`.
