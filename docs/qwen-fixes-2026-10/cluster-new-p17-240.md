FALSE-POSITIVE

# Cluster new-p17-240 — BrowserTagStore::clear() does not persist

## Verdict

`BrowserTagStore::clear()` is documented memory-only by design and used only
by tests as a cache-busting reset. There is no production caller that expects
it to wipe the persisted file. Every user-facing mutator persists via
`save()` with rollback. No product code was changed.

## Intended contract (file:line evidence)

- `include/BrowserCatalog.h:355-357` — “Empties the in-memory store. It does
  NOT touch the file (the tests use it to prove a write really reached the
  file rather than the cache)” above `void clear();` at
  `include/BrowserCatalog.h:357`.
- `src/core/BrowserTagStore.cpp:414-418` — implementation matches the
  contract: `m_tags.clear(); m_categories.clear();`, no `save()` call.
- `include/BrowserCatalog.h:296-301` — the store is UI-thread-only / not
  thread-safe and is not on the audio thread; nothing new is needed there.
- `include/BrowserCatalog.h:17-19` — tags live in the config-dir JSON
  (`workingDir()/browser-tags.json`), not the project file, so saved-project
  compatibility is unaffected.

## Persisting mutators (siblings, checked)

- `src/core/BrowserTagStore.cpp:308-314` — `add()` calls `save()` and rolls
  back in memory on failure.
- `src/core/BrowserTagStore.cpp:331-336` — `remove()` persists via `save()`
  with the same rollback.
- `src/core/BrowserTagStore.cpp:383-391` — `setCategory()` persists via
  `save()` with rollback.
- `src/core/BrowserTagStore.cpp:394-412` — `clearCategory()` (per-file)
  persists via `save()` at line 407. It is a different method from
  `clear()` and must not be conflated with it.

## Callers of `clear()` — tests only, all relying on memory-only semantics

- `tests/src/core/BrowserCatalogTest.cpp:267-299`
  `tagStoreRoundTripsThroughItsFile()`: adds tags at lines 277-278, calls
  `store.clear()` at line 286, `store.load()` at line 288, and expects the
  tags back at line 289 — proving `add()` reached disk.
- `tests/src/core/BrowserCatalogTest.cpp:272, 286, 308, 321` — additional
  `store.clear()` resets in the same test class; line 308-309 pairs
  `clear()` + `save()` explicitly when an empty file is wanted, and lines
  321-323 rely on `clear()` + `load()` restoring the tag from disk.
- `tests/src/core/BrowserCatalogQueryTest.cpp:251-277`
  `theCategoryTableRoundTripsAndAnOldStoreLoadsEmpty()`: line 275
  `store.clear();  // the in-memory half is gone; only the file remains`,
  line 276 `load()`, line 277 expects the category back.
- `tests/src/gui/LibraryMenusTest.cpp:668-677`
  `tagSearchStaysInTheSearchField()`: comment at lines 668-672 states the
  store is emptied in memory after the tag is written so only a re-read of
  its file can answer the search; line 677 calls
  `BrowserTagStore::instance().clear()`.

No production caller of `clear()` exists. Production uses
`add`/`remove`/`setCategory`/`clearCategory` through
`src/core/ControlCommandsBrowserTags.cpp` (`browser.tag.add`,
`browser.tag.remove`, `browser.category.set`, `browser.category.clear`,
lines 96-273) and reads through `tagsOf`/`categoryOf`
(`src/core/BrowserCatalog.cpp:292-293`, `src/gui/BrowserTagMenu.cpp:87,125`).
Making `clear()` persist would deterministically break the three test
files above (empty store after `load()`), which is the regression signal
the scout recorded; no new test is needed for this false-positive verdict —
the existing tests encode the intended semantics.

## Commands and exit codes (run this session)

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build targets | `cmake --build build --target BrowserCatalogTest BrowserCatalogQueryTest LibraryMenusTest -j4` | `build-1.log` | 0 |
| Family ctest (first run, binaries absent) | `ctest -R 'BrowserCatalogTest\|BrowserCatalogQueryTest\|LibraryMenusTest' --output-on-failure` from `build/tests` | `test-1.log` | 8 (executables not built; `Could not find executable`) |
| Family ctest after build | same | `test-2.log` | 8 (67% passed: `BrowserCatalogTest` PASS, `LibraryMenusTest` PASS, `BrowserCatalogQueryTest` 2 pre-existing failures, see Other findings) |
| QueryTest full run | `./BrowserCatalogQueryTest` from `build/tests` | `test-3.log` | 2 (15 passed, 2 failed) |
| Round-trip test | `./BrowserCatalogTest tagStoreRoundTripsThroughItsFile` | `test-4.log` | 0 (PASS) |
| Category round-trip test | `./BrowserCatalogQueryTest theCategoryTableRoundTripsAndAnOldStoreLoadsEmpty` | `test-5.log` | 0 (PASS) |
| BrowserCatalogTest full | `./BrowserCatalogTest` | `test-6.log` | 0 (15 passed) |
| LibraryMenus tag-search test | `./LibraryMenusTest tagSearchStaysInTheSearchField` | `test-7.log` | 0 (PASS) |
| QueryTest name/tag test (pre-existing failure) | `./BrowserCatalogQueryTest theQueryMatchesNameTagAndMetadata` | `test-8.log` | 1 (`matched: 0` vs expected 1 at `BrowserCatalogQueryTest.cpp:170`) |
| QueryTest category test (pre-existing failure) | `./BrowserCatalogQueryTest categoryNarrowsTheQueryAndEmptyMeansAny` | `test-9.log` | 1 (`setCategory` returned FALSE at `BrowserCatalogQueryTest.cpp:205`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0, all rows PASS |

No product patch exists, so step 4b (revert/reapply) does not apply: there
is no product change to revert. The pre-existing tests above are the
regression signal — if `clear()` were changed to call `save()`,
`BrowserCatalogTest.cpp:289` and `BrowserCatalogQueryTest.cpp:277` would
fail deterministically with an empty store after `load()`.

## Self-check

- **Regression test FAILS with product change reverted and PASSES with it:**
  Not applicable — verdict is FALSE-POSITIVE, no product change was made, so
  there is nothing to revert. The existing tests that encode the contract
  were run individually this session and pass on the unmodified code:
  `tagStoreRoundTripsThroughItsFile` (`test-4.log`, EXIT=0),
  `theCategoryTableRoundTripsAndAnOldStoreLoadsEmpty` (`test-5.log`,
  EXIT=0), `tagSearchStaysInTheSearchField` (`test-7.log`, EXIT=0). These
  are the tests that would fail if `clear()` were wrongly made to persist.
- **Deterministic test (no timing/sleeps/races):** The cited tests use
  `QTemporaryDir` fixtures and direct `clear()`/`load()` calls on the
  singleton store; no clock, sleep, timer or thread is involved. The seam
  is `openAt()` pointing the store at a temp JSON file
  (`BrowserCatalogTest.cpp:270-271`), which makes each run hermetic.
- **Fix at the cause and complete; every caller and sibling checked:** No
  fix was applied because there is no defect. Callers checked:
  `BrowserCatalogTest.cpp:272,286,308,321`,
  `BrowserCatalogQueryTest.cpp:275`, `LibraryMenusTest.cpp:677` — all
  tests relying on memory-only semantics. Siblings checked:
  `add()` (`BrowserTagStore.cpp:308`), `remove()` (`:332`),
  `setCategory()` (`:384`), `clearCategory()` (`:407`) all persist via
  `save()` with rollback; production paths in
  `ControlCommandsBrowserTags.cpp:96-273` use only those persisting
  mutators and re-read via `load()` (`:64-76`). No production caller of
  `clear()` was found.
- **No collateral damage:** No product, header, or test file changed; only
  this report is committed. Old projects and saved data load exactly as
  before (the store file format at `BrowserTagStore.cpp:200-238` is
  untouched, and an old store without a `categories` key still loads empty
  per `BrowserCatalogQueryTest.cpp:279-282`). No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** The documented contract at
  `include/BrowserCatalog.h:355-357` states `clear()` does NOT touch the
  file, and the implementation at `src/core/BrowserTagStore.cpp:414-418`
  matches it. The tests at `BrowserCatalogTest.cpp:286-289`,
  `BrowserCatalogQueryTest.cpp:275-277` and `LibraryMenusTest.cpp:677`
  depend on that contract. Reload restoring tags is therefore the specified
  behaviour, not an omission.

## Other findings

- `BrowserCatalogQueryTest` has two pre-existing failures unrelated to this
  finding, reproduced this session on the unmodified tree:
  `theQueryMatchesNameTagAndMetadata` (`test-8.log`, EXIT=1,
  `runBrowserQuery(byTag).matched` is 0 vs expected 1 at
  `BrowserCatalogQueryTest.cpp:170`) and
  `categoryNarrowsTheQueryAndEmptyMeansAny` (`test-9.log`, EXIT=1,
  `store.setCategory(kick, "Drums")` returned FALSE at
  `BrowserCatalogQueryTest.cpp:205`). Neither test calls `clear()` before
  the failing assertion (`theQueryMatchesNameTagAndMetadata` adds its tag
  at line 166 with no prior `openAt`/reset, and `categoryNarrows...` sets
  the category with no isolation either), so both depend on the process-wide
  `BrowserTagStore` singleton pointing at a writable store file; the same
  pair of failures is recorded as pre-existing on a clean train in
  `docs/qwen-fixes-2026-10/cluster-new-p15-2.md:58`. Not fixed here — out
  of scope for this cluster.
- Optional hardening (not done here, would be a separate API decision):
  renaming `clear()` to `clearInMemory()` would stop future misreading.
  It is cosmetic; the contract is already documented at
  `include/BrowserCatalog.h:355-357`.
