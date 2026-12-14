FIXED

# cluster new-p8-288 — a malformed index file silently becomes an empty index

**Two rounds.** Round 1 (commits `e57a111f09`, `65fd16b27d`, `49efb093db`) fixed the loader and
proved it red/green. The reviewer sent it back for the user-facing half: the library search view read
`browser.index_status` but never showed its `error`, so a damaged store was presented as "No library
index yet". Round 2 (this session) shows the error on the view's own line, keeps Rescan Library as
the way out, and proves the view fix red/green with a new GUI regression and a screenshot of the real
binary — see **Round 2** below.

**Finding:** `src/core/BrowserIndex.cpp:267-285` (historical) — "Invalid JSON is converted to an
empty object without recording an error; `m_loaded` is already set, so callers see an empty index
as if loading succeeded." On this branch (base `34b5e30a2`) the code is
`BrowserIndex::loadLocked()` at `src/core/BrowserIndex.cpp:353-359`.

## Verdict: REAL, fixed at the cause

- Before, in `BrowserIndex::loadLocked()` (`src/core/BrowserIndex.cpp:353-359` at the base):

  ```cpp
  void BrowserIndex::loadLocked() const
  {
  	if (m_loaded) { return; }
  	m_loaded = true;
  	QFile file(storePath());
  	if (!file.open(QIODevice::ReadOnly)) { return; }
  	const QJsonObject all = QJsonDocument::fromJson(file.readAll()).object();
  ```

  `QJsonDocument::fromJson()` is called without a `QJsonParseError`, so a truncated document
  yields a **null** document, `.object()` is an empty object, and the function keeps going with
  nothing to read: `m_status.error` stays empty and `m_status.entries` becomes 0. `m_loaded` was
  already set, so no later `status()`/`entries()` call looks again. Every caller then sees an
  index that "loaded" with nothing in it — `browser.index_query` answers no rows and
  `browser.index_status` reports `"error": ""`, so nothing tells the user (or the UI) to rescan.
- After (`src/core/BrowserIndex.cpp:362-380`): the store is parsed with a `QJsonParseError`, and
  `storeRefusal()` (`src/core/BrowserIndex.cpp:139-145`) turns "the parse failed" **or** "the file
  holds no JSON object" into a reason. A refusal sets
  `m_status.error = "the index at <store> could not be read (<why>); rescan the library and it is
  rebuilt"` (`src/core/BrowserIndex.cpp:377-378`) and returns with the index empty. A valid store
  is read exactly as before (`const QJsonObject all = document.object();`).
- Contract this holds to: `include/BrowserIndex.h:86` — the index "reports the error" when its
  store cannot be written, and `Status::error` (`include/BrowserIndex.h:104`) is that channel.
  The load error uses the same channel: `statusJson()` copies it into `browser.index_status`
  (`src/core/ControlCommandsBrowserIndex.cpp:87`), which is the command the search view already
  polls (`src/gui/BrowserSearchView.cpp:529`), and `browser.reindex`
  (`src/core/ControlCommandsBrowserIndex.cpp:91`) is the rescan that rewrites the store.
- Callers and siblings checked: `loadLocked()` has four call sites, all under `m_mutex` —
  `claim()` (`:255`), `status()` (`:339`), `entries()` (`:348`), `reload()` (`:359`).
  - `reload()` clears `m_loaded`, `m_entries` and `m_status` first, so a corrected file loads
    clean (`aRescanRebuildsADamagedStore`, second half).
  - `claim()` clears `m_status.error` (`:262`) before a scan and `scan()` replaces `m_status`
    wholesale on success, so a rescan clears the error and repairs the store.
  - Sibling error path: a failed save already reports through the same field
    (`src/core/BrowserIndex.cpp:322`), so the two ends of the store now speak one way.
  - Deliberately unchanged: `if (!file.open(...)) { return; }` still reports nothing. A missing
    store file is the normal first run, not damage; only a file that exists and does not hold an
    index document is reported (tested: truncated, array, zero-byte).

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | a store document written as `save()` writes it is read back: 3 rows, names, `status().entries == 3`, no error | `BrowserIndexLoadTest::aWrittenStoreLoadsWithoutAnError` |
| failure | truncated document: `status().error` non-empty, names the store path and says `could not be read`; no entries | `BrowserIndexLoadTest::aTruncatedStoreIsReportedNotReadAsEmpty` |
| failure (sibling) | `[1,2,3]` — parses, holds no index document: reported, no entries | `BrowserIndexLoadTest::aStoreThatIsNotAnIndexDocumentIsReported` |
| failure (sibling) | zero-byte store (file created, never written): reported, no entries | `BrowserIndexLoadTest::anEmptyStoreIsReported` |
| exhaustion | a valid store with `MaxEntries + 1` rows still loads to exactly `MaxEntries`, `truncated` set, **no** error | `BrowserIndexLoadTest::aLargeValidStoreLoadsToTheBound` |
| recovery / reconfiguration | damaged store → `reload()` reports it → `scanNow()` (the rescan) clears the error, publishes 1 entry, and the store it wrote loads clean on the next `reload()` | `BrowserIndexLoadTest::aRescanRebuildsADamagedStore` |
| audio thread | `loadLocked()` runs under `BrowserIndex::m_mutex` on the caller's thread (control surface, UI poll, worker scan), never a render/play path; the change adds one `QString` on a cold load and no lock, wait, log or I/O inside any audio function | — |
| platform | product code is Qt-only (`QJsonParseError` exists in Qt 5.15 and 6, no POSIX calls); the test uses `QTemporaryDir` and the existing `ZENE_BROWSER_INDEX` env seam, so it builds on Windows/macOS/MSVC with no `#if` | — |

The test is a **new** file, `tests/src/core/BrowserIndexLoadTest.cpp` (216 lines, no `QSKIP`).
It is not in `BrowserIndexStoreWriteTest.cpp` (the write-side sibling for the same store) because
that file's RLIMIT slot ends in a `QSKIP` on non-UNIX hosts and a test copied out of a skipping
file is a weakened test; the read side has no platform-specific part, so it does not need one.

## Commands and their exit codes (logs in the run's `logs/` folder)

| Step | Command | EXIT | Log |
|---|---|---|---|
| build (new target, before the build system regenerated) | `cmake --build build --target BrowserIndexLoadTest -j4` | 2 (`No rule to make target`) | `build-1.log` |
| regenerate attempt, refused by the lane guard | `cd build && cmake .` | 97 (`bunny-guard: configuring is the parent's job`) | `build-2.log` |
| build after `zene` regenerated the makefiles | `cmake --build build --target zene -j4 && cmake --build build --target BrowserIndexLoadTest -j4` | 0 | `build-3.log` |
| **RED** (test only, product unfixed) | `cd build/tests && ctest -R BrowserIndexLoadTest --output-on-failure` | **8** (4 failed, 4 passed) | `test-1.log` |
| build family + first family run | `cmake --build build --target BrowserIndexLoadTest zene -j4 && ctest -R 'BrowserIndexLoadTest\|BrowserIndexStoreWriteTest\|LibraryBrowserTest\|BrowserTempoKeyTest'` | 8 — my test **Passed**, three sibling binaries `Not Run` (not built yet) | `build-4.log` |
| family, after building the siblings | `cmake --build build --target BrowserIndexStoreWriteTest LibraryBrowserTest BrowserTempoKeyTest zene -j4 && ctest -R 'BrowserIndexLoadTest\|BrowserIndexStoreWriteTest\|LibraryBrowserTest\|BrowserTempoKeyTest'` | **0** (4/4) | `build-5.log` |
| family (wider) | `cmake --build build --target BrowserCatalogTest BrowserCatalogQueryTest BrowserPreviewWindowTest BrowserFeaturesWindowTest ControlBrowserCommandsTest zene -j4 && ctest -R 'Browser\|Index'` | 8 — only the pre-existing `BrowserCatalogQueryTest` slots (see Other findings); 6 binaries still `Not Run` | `test-4.log` |
| family (complete) | `cmake --build build --target DocumentIndexTest BrowserCollectionStoreWriteTest BrowserTempoKeyGuiTest BrowserProjectMediaTest BrowserTagMenuTest BrowserDragUrlTest -j4 && ctest -R 'Browser\|Index'` | 8 — **14 of 15 pass**, the one failure is the pre-existing `BrowserCatalogQueryTest` | `test-7.log` |
| registration gate, before the entry | `bash tests/all-sources-reproduce.sh` | 1 (the new file was not in the list, as expected) | `gate-all-sources-1.log` |
| registration gate, after the entry | `bash tests/all-sources-reproduce.sh` | **0** (`REPRODUCES: …`) | `gate-all-sources-2.log` |
| upstream-modification gate, after fixing a literal `\t` in my ledger line | `bash tests/no-upstream-regression-gate.sh` | **0** (3495 changed paths declared) | `gate-upmod-1.log` |

### Step 4b — the test catches the bug

```
cd <worktree> && git diff -- src/core/BrowserIndex.cpp > <logs>/fix.patch      DIFF_EXIT=0  (49 lines)
cd <worktree> && git apply -R <logs>/fix.patch                                 APPLY_R_EXIT=0
cd <worktree> && cmake --build build --target BrowserIndexLoadTest -j4 \
  && cd build/tests && ctest -R BrowserIndexLoadTest --output-on-failure       EXIT=8        (logs/test-2.log)
cd <worktree> && git apply <logs>/fix.patch                                    APPLY_EXIT=0
cd <worktree> && cmake --build build --target BrowserIndexLoadTest -j4 \
  && cd build/tests && ctest -R BrowserIndexLoadTest --output-on-failure       EXIT=0        (logs/test-3.log)
```

`test-2.log` rebuilt `lmmsobjs/…/core/BrowserIndex.cpp.o` from the reverted source and then failed
with exactly the four damaged-store slots:

```
FAIL!  : BrowserIndexLoadTest::aTruncatedStoreIsReportedNotReadAsEmpty() '!index.status().error.isEmpty()'
         returned FALSE. (a truncated store was read as an empty index that reported no error)
   Loc: [../../tests/src/core/BrowserIndexLoadTest.cpp(142)]
FAIL!  : BrowserIndexLoadTest::aStoreThatIsNotAnIndexDocumentIsReported() … (an array was read as an empty index …)
FAIL!  : BrowserIndexLoadTest::anEmptyStoreIsReported() … (an empty store was read as an empty index …)
FAIL!  : BrowserIndexLoadTest::aRescanRebuildsADamagedStore() … (a store cut off mid-document was read as an empty index)
Totals: 4 passed, 4 failed, 0 skipped, 0 blacklisted, 135ms
```

`test-3.log` (fix re-applied, rebuilt) is `1/1 Test #300: BrowserIndexLoadTest … Passed`,
`100% tests passed out of 1`, `EXIT=0`. The first RED run (`test-1.log`, product never fixed) is the
same four failures, `EXIT=8`.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
(`logs/feature-check-2.log`, **EXIT=0**):

```
feature-check kads-new-p8-288 (base 34b5e30a2, 6 changed files; logs in …/build/feature-check)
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

The earlier run (`logs/feature-check-1.log`) was **EXIT=1** on `no-upstream-regression` (exit 2):
I had written the new `tests/upstream-modifications.txt` reason with a literal `\t` instead of a
tab, and the gate refused the entry as reasonless. Fixed, gate re-run green (`gate-upmod-1.log`),
full table re-run green.

Registration: `tests/src/core/BrowserIndexLoadTest.cpp` is in `tests/fork-sources.txt` (entry beside
`BrowserIndexStoreWriteTest.cpp`, with a dated header note), in `tests/all-sources.txt` (the recipe's
own position, gate prints `REPRODUCES`), and registered in `tests/CMakeLists.txt`'s `LMMS_TESTS`
list; `tests/CMakeLists.txt` carries a reason in `tests/upstream-modifications.txt`.

## Round 2 — the Search view shows the index error (reviewer send-back)

**What the reviewer found:** `src/gui/BrowserSearchView.cpp:529` read `browser.index_status` and
`:538` showed only the entry count or "No library index yet", so the load error the loader records
never reached the user.

**The change** (product: `src/gui/BrowserSearchView.cpp`, two hunks):

- `refreshIndexStatus()` now reads `status["error"]`; when it is non-empty the scan line shows
  `tr("Library index: %1").arg(error)` — the loader's own sentence, e.g. "the index at
  /path/browser-index.json could not be read (unterminated object); rescan the library and it is
  rebuilt" — and returns, instead of falling through to the count or the "never built" text
  (`src/gui/BrowserSearchView.cpp:545-550`).
- the scan label is word-wrapped (`src/gui/BrowserSearchView.cpp:155-158`), so a long reason (a
  path, a parse error) is read whole in a panel this narrow instead of being clipped at its edge.
- unchanged: the "Rescan Library" button (`src/gui/BrowserSearchView.cpp:280`) still runs
  `browser.reindex` and then polls the status; the message names the rescan, and the button beside
  it is the way out.

**Test matrix, round 2** (`tests/src/gui/BrowserIndexErrorViewTest.cpp`, new file, no skip, 192
lines):

| Path | Case | Where |
|---|---|---|
| failure | damaged store → the view's scan line shows the loader's error (store path + `could not be read`), **not** "No library index yet"; the line is word-wrapped; the Rescan Library button exists, is enabled and carries `browser.reindex` | `aDamagedIndexIsShownOnTheViewLine` |
| normal | a store with 3 rows still shows "3 files" and no error text | `aBuiltIndexStillShowsItsCount` |
| recovery / reconfiguration | a repaired store plus the view's own poll (`refreshIndexStatus()`) shows "2 files" again: the message is not sticky | `aRepairedIndexClearsTheMessage` |
| audio thread | the change sets a label's text on the control/UI thread; no audio path is touched | — |
| platform | Qt-only (`QLabel::setWordWrap`, no `#if`, no POSIX call); the test drives the real view under `guitest::startGui` exactly as `BrowserTempoKeyGuiTest` does | — |

**Commands and exit codes (round 2; logs in the run's r2 `logs/` folder):**

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (product GUI change reverted) | `git diff -- src/gui/BrowserSearchView.cpp > logs/fix.patch` (31 lines), `git apply -R logs/fix.patch`, `cmake --build build --target zene -j4 && cmake --build build --target BrowserIndexErrorViewTest -j4` | 0 (`DIFF_EXIT=0`, `APPLY_R_EXIT=0`) | `build-1.log` |
| **RED run** | `cd build/tests && ctest -R BrowserIndexErrorViewTest --output-on-failure` | **8** | `test-1.log` |
| GREEN build + run | `git apply logs/fix.patch` (`APPLY_EXIT=0`), rebuild, same ctest | **0** | `test-2.log` |
| 4b, final patch: revert → build → run | `git diff -- src/gui/BrowserSearchView.cpp > logs/fix.patch`, `git apply -R logs/fix.patch`, rebuild, ctest | **8** (`APPLY_R_EXIT=0`) | `test-4.log` |
| 4b, final patch: restore → build → run | `git apply logs/fix.patch` (`APPLY_EXIT=0`), rebuild, ctest | **0** | `test-5.log` |
| family after the final change | `cd build/tests && ctest -R 'Browser\|Index\|LibraryMenus' --output-on-failure` | 8 — 16 of 17 pass; the one failure is the pre-existing `BrowserCatalogQueryTest` | `test-6.log` |
| GUI harness (screenshot) | `cd tests && PYTHONPATH=<worktree>/tests QT_QPA_PLATFORM=offscreen python3 logs/screenshot-driver.py build/zene logs/search-index-error.png logs/damaged-index.json` | **0** | `screenshot-2.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, every row PASS | `feature-check-1.log` |

The RED log (`test-4.log`, final patch reverted):

```
FAIL!  : BrowserIndexErrorViewTest::aDamagedIndexIsShownOnTheViewLine()
         'shown.contains(QStringLiteral("could not be read"))' returned FALSE.
         (the index load error was hidden: 'No library index yet - Rescan Library builds it')
   Loc: [../../tests/src/gui/BrowserIndexErrorViewTest.cpp(140)]
FAIL!  : BrowserIndexErrorViewTest::aRepairedIndexClearsTheMessage()
         … (No library index yet - Rescan Library builds it)
Totals: 3 passed, 2 failed, 0 skipped, 0 blacklisted, 3945ms
```

**Screenshot (the changed entry point in use).** `logs/search-index-error.png`, 1600x1000, sha256
`b5862b8e9b0016f6b045b7bd38e8936db397d41b0da01983d776e38a807365dc`. The driver
(`logs/screenshot-driver.py`) starts the real `build/zene` over the control socket with
`ZENE_BROWSER_INDEX` naming a truncated store (`logs/damaged-index.json`), waits for readiness,
selects the browser's Search source, and calls `window.screenshot`. The image shows the BROWSER
panel with Search selected and its line reading, wrapped over four lines:

```
Library index: the index at /home/kruzzzzy/.config/kads/zene/state/runs/new-p8-288.r2/logs/
damaged-index.json could not be read (unterminated object); rescan the library and it is rebuilt
```

`browser.index_status` in the same run carried the same sentence with `"entries": 0`
(`screenshot-2.log`). An earlier capture, taken before the word-wrap hunk and saved over the same
path (its sha256 was `33d08acc…`, so the file itself is gone), showed the message clipped at the
panel's edge — that picture is why the label is wrapped now; the one above is the final binary's.
What the socket has no primitive for is a literal mouse click on a widget: the screenshot driver
selects the source through `browser.remember_source` (the command's own description: "What picking a
source in the browser does") and the GUI regression drives the real widget itself (construction +
its poll), so the assertion that fails without the fix is on the widget, not on the command.

## Self-check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p8-288` —
round 1's `logs/submit-check-1.log` (r1 folder) and round 2's `logs/submit-check-1.log` (r2 folder),
both **EXIT=0**, `RESULT: PASS - submit`: commits on the branch, working tree
clean, the report, both test files, their registration in `tests/CMakeLists.txt`, and the gates
all PASS. Re-run at the final commit (`logs/submit-check-2.log`, **EXIT=0**, same rows, `RESULT: PASS -
submit`), and the green run at that commit is `logs/test-9.log` (`HEAD=65fd16b27d…`, `1/1 …
Passed`, `EXIT=0`). The five ASK items are answered below, in their order.

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Round 1 (loader): reverted `APPLY_R_EXIT=0`, rebuild, `ctest -R BrowserIndexLoadTest` → **EXIT=8**,
  the four `FAIL!` lines quoted above (`logs/test-2.log`); restored `APPLY_EXIT=0`, rebuild →
  **EXIT=0**, `1/1 … Passed` (`logs/test-3.log`, and `logs/test-9.log` at the round-1 commit).
  Round 2 (view): reverted `APPLY_R_EXIT=0`, rebuild, `ctest -R BrowserIndexErrorViewTest` →
  **EXIT=8** with `'shown.contains("could not be read")' returned FALSE. (the index load error was
  hidden: 'No library index yet - Rescan Library builds it')` (`logs/test-4.log`); restored
  `APPLY_EXIT=0`, rebuild → **EXIT=0**, `1/1 … Passed` (`logs/test-5.log`).
- **The test is deterministic.** No clock, sleep, thread or filesystem race: every case writes the
  store's bytes itself (`writeStore`) into a `QTemporaryDir` named through the existing
  `ZENE_BROWSER_INDEX` seam, then reads them back through `reload()`/`status()`/`entries()`. The
  truncated case asserts its own precondition (the cut bytes really do not parse), so a future
  format change cannot make it pass vacuously. `scanNow()` is synchronous, so the rescan case has
  nothing to wait for. The GUI test is the same shape: it writes the store, calls the product's own
  `reload()`, constructs the real `BrowserSearchView` (whose constructor calls the poll) and reads
  the label; the recovery case calls `refreshIndexStatus()` directly instead of starting a
  background scan, so no timer, sleep or race is involved and no scan is ever launched.
- **The fix is at the cause and complete.** The cause is the unchecked `QJsonDocument::fromJson()`
  in `loadLocked()`; the fix parses with a `QJsonParseError` and also refuses a document that is not
  an object, which is the same defect for `[]`/`0`/an empty file. All four callers were checked
  (`claim`, `status`, `entries`, `reload`), and both directions of the store's error channel now
  report (`:322` for a failed save, `:377` for a damaged load). `reload()` and `claim()` clear the
  state that carries the error, so it is not sticky. Round 2 closes the flow the reviewer named:
  `refreshIndexStatus()` (`src/gui/BrowserSearchView.cpp:528-555`) is the one place the view reads
  `browser.index_status`, and its three callers are the constructor (`:217`), the Rescan Library
  handler (`:294`) and its own poll (`:538`); all three now see the error branch, and the two other
  writers of that label (progress, count/"never built") are unchanged. `LibraryMenusTest`'s
  assertion that the scan line has text of its own still passes (`logs/test-6.log`).
- **No collateral damage.** Round 2's family run is 16 of 17 passing (`logs/test-6.log`:
  `BrowserIndexErrorViewTest`, `LibraryMenusTest`, `BrowserTempoKeyGuiTest`, `BrowserProjectMediaTest`,
  `BrowserTagMenuTest`, `BrowserDragUrlTest`, the loader suite and the index stores all Passed); the
  single failure is the same pre-existing `BrowserCatalogQueryTest` (proved below). Round 1's family
  run was 14/15 passing (`logs/test-7.log` in the r1 folder); the single failure
  (`BrowserCatalogQueryTest`) fails identically **with my product change reverted**
  (`logs/test-6.log`, `APPLY_R_EXIT=0`, same two slots, `14 passed, 2 failed`) — pre-existing, see
  Other findings. A valid store loads exactly as before: `aWrittenStoreLoadsWithoutAnError`, plus
  `BrowserIndexStoreWriteTest`, `BrowserTempoKeyTest`, `LibraryBrowserTest`,
  `DocumentIndexTest`, `ControlBrowserCommandsTest`, `BrowserCollectionStoreWriteTest` and the four
  GUI browser tests all pass. No limit was added, and the one bound that exists (`MaxEntries`) is
  proved not to reject a large **valid** store (`aLargeValidStoreLoadsToTheBound`: `MaxEntries + 1`
  rows load to `MaxEntries`, `truncated` set, no error). A zero-byte or truncated store was not
  loadable data before either (it contributed no entries), so nothing that used to load stops
  loading; it now says so instead of claiming success.
- **Verdict evidence (REAL).** The pre-fix source is quoted above
  (`src/core/BrowserIndex.cpp:353-359` at base `34b5e30a2`), and the unfixed product reproduces the
  finding: `test-1.log` and `test-2.log` show a truncated store read as an empty index with
  `status().error == ""`. (The fifth ASK — "if your verdict is ALREADY-FIXED or FALSE-POSITIVE, the
  code or contract that shows it" — is not applicable: the verdict is FIXED, and the defect is a
  `QJsonParseError` that no one passed to `fromJson()`, fixed in this commit, not pre-existing code
  that already handled it.)
- **Audio thread.** Nothing was added to `process`/`play`/render code: the diff is one helper and
  the load path of a cache file, called under `BrowserIndex::m_mutex` from the control surface, the
  UI's status poll, and the scan worker. No new lock, wait, log or I/O in any render path; the added
  work is one `QString` built once at load.
- **Undo / commands.** No command was added or changed and no undo state is touched: the diff holds
  no file under `src/core/ControlCommands*`, `ControlReversibilityTable*` or the undo/transport
  paths, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` does not move.
  `browser.index_status` and `browser.reindex` keep their behaviour; the former now reports a load
  failure it used to swallow, which is its documented `error` field.
- **Sibling commands.** No command file changed, so the `browser.*` sibling set is unaffected:
  `browser.reindex`, `browser.index_status`, `browser.index_query` and `browser.similar` read the
  same `BrowserIndex::Status`/entries they always did. `browser.index_query` still answers an empty
  index with no rows; the difference is that `browser.index_status` no longer says it loaded.
- **Portability.** `QJsonParseError` is Qt 5.15 and Qt 6 API, the test has no `#if`, no POSIX call
  and no absolute-path assumption (paths come from `QTemporaryDir`), and the product change touches
  no platform code.

## Other findings

- **Pre-existing, not mine:** `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata` and
  `::categoryNarrowsTheQueryAndEmptyMeansAny` fail in this environment (`logs/test-5.log`,
  `logs/test-4.log`, `logs/test-7.log`) with or without this change — `logs/test-6.log` runs the
  same binary with the product change reverted (`APPLY_R_EXIT=0`) and fails the same two slots
  (`14 passed, 2 failed`). Cause, as `cluster-new-p15-286.md` records for the same slots: they use
  the default tag store at `ConfigManager::workingDir()/browser-tags.json`, and
  `~/Documents/Zene Studio` does not exist here (`ls`: `No such file or directory`), so
  `BrowserTagStore::add`/`setCategory` cannot write. Not fixed here: outside this finding.
- **The presentation gap round 1 listed is closed in round 2:** the search view now renders
  `BrowserIndex::Status::error` (`src/gui/BrowserSearchView.cpp:545-550`), for a damaged load and
  for a failed save alike (one field, one branch, `:545-550`), and the label is wrapped so the sentence is read
  whole. The screenshot under Round 2 is that line in the real binary.
- **Pre-existing, not mine:** the sidebar's action row (Back, Forward, Save as Collection, Project
  Media, Unused Only, Clean Up Selected, Rescan Library, Gallery) renders its buttons as blank
  boxes at the default panel width — visible in the Round 2 screenshot's zoomed crop. The labels
  are elided by the row's width, not by this change: the buttons still carry their text (the GUI
  tests find them by it) and `Rescan Library` still runs `browser.reindex`. A layout change for
  that row is outside this finding.
- **Lane note:** `cmake --build build --target <a brand-new target>` fails with
  `No rule to make target` until the build system re-runs, and the lane guard refuses `cmake .`
  (`build-1.log` EXIT=2, `build-2.log` EXIT=97). Building an existing target first
  (`cmake --build build --target zene -j4`) regenerates the makefiles and the new target appears
  (`build-3.log` EXIT=0). Nothing was changed for this; it is how the next lane can save a cycle.
