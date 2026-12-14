FALSE-POSITIVE

## Finding

Cluster `gui-1211-session-search-view-category-filter-narr-3aa183147ae4`: a shared
category can return a different file than the row the category was assigned
from (observed: category QA assigned from a warm_deep result, then QA filtering
showed one TR909-RimS preset; Any category restored 69 results).

## Why this is not a defect

A category is a shared label stored per file, not an exclusive property of the
row that was last edited. Every file carrying the label matches the filter.

Code evidence read this session:

- `src/core/BrowserCatalog.cpp:528-529` - the category filter is per-item label
  equality: `if (!query.category.isEmpty() && QString::compare(item.category,
  query.category, Qt::CaseInsensitive) != 0) { return false; }`.
- `src/core/BrowserCatalog.cpp:291-293` - each walked item takes its label from
  the store for its own path: `item.category =
  BrowserTagStore::instance().categoryOf(path);`.
- `src/core/BrowserTagStore.cpp:339-341` - `categoryOf` keys by
  `browserCanonicalKey(file)`, the same key `setCategory` writes at
  `src/core/BrowserTagStore.cpp:373`.
- `src/core/BrowserTagStore.cpp:354-361` - `filesWithCategory` counts every file
  whose value matches the label, i.e. many files may share one label by design.
- `tests/src/core/BrowserCatalogQueryTest.cpp:173-225` - the existing test
  `categoryNarrowsTheQueryAndEmptyMeansAny` already asserts that a category
  query returns the files carrying it and that an empty category means "any".

The finding's own expected behaviour is "choosing a category reduces the result
list to matching files only". That is exactly what the observation shows if the
TR909 preset also carries QA (the store persists across runs) and the warm_deep
result is outside the current text/kind/root scope. The observation does not
establish that the TR909 preset lacks QA, and "Any category restored 69 results"
is the documented empty-means-any behaviour.

## Isolated experiment (temporary test, reverted after the run)

To rule out a canonical-keying bug, a temporary test slot was added to
`tests/src/core/BrowserCatalogQueryTest.cpp` using an isolated store
(`openAt(<QTemporaryDir>/tags.json)`): assign `QAunique` to file A, query it
(1 result, A); assign the same label to file B, query (both A and B); clear B,
query (1 result). It passed with no product change, so shared-label semantics -
not a key mismatch - explain the observation. The slot was then removed again;
the worktree carries no test or product change.

Commands and exit codes (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-search-view-category-filter-narr-3aa183147ae4.r1/logs`):

- `cmake --build build --target BrowserCatalogQueryTest -j4` (build-1.log): EXIT=0
- `ctest -R BrowserCatalogQueryTest --output-on-failure` from `build/tests`
  (test-1.log): EXIT=8 - the temporary shared-label test PASSED; two pre-existing
  slots failed because the default store path is not writable here (see Other
  findings), not because of this finding.
- `./BrowserCatalogQueryTest aSharedCategoryReturnsEveryFileCarryingIt` from
  `build/tests` (test-2.log): EXIT=0, 3 passed / 0 failed.

No product code was changed, so there is no RED/GREEN pair: the isolated test
passes on the unmodified branch, which is the evidence that the behaviour is by
design.

## Self-check

- Regression test fails with the product change reverted and passes with it:
  not applicable. The verdict is FALSE-POSITIVE and there is no product change,
  so no RED/GREEN pair can exist. The isolated shared-label experiment passed on
  the unmodified branch (`test-2.log`, EXIT=0: assign a label to A -> 1 result;
  assign the same label to B -> 2 results; clear B -> 1), which is the evidence
  that the behaviour is by design.
- Deterministic: yes. The experiment used `QTemporaryDir` fixtures and
  `BrowserTagStore::openAt(<temp>/tags.json)` as the isolation seam; no sleeps,
  wall-clock timing or races.
- Fix at the cause and complete: no fix was made, so no caller or sibling
  changed. The two query engines and the GUI dropdown read the same per-file
  label store and are untouched.
- No collateral damage: no product code, data format or saved collection was
  changed; `git status` is clean apart from the committed report.
- FALSE-POSITIVE evidence: `src/core/BrowserCatalog.cpp:528-529` filters by
  each item's own label, `src/core/BrowserCatalog.cpp:293` fills that label from
  the store per path, `src/core/BrowserTagStore.cpp:339-341` keys it by the
  canonical path and `src/core/BrowserTagStore.cpp:354-361` counts every file
  carrying a label; `tests/src/core/BrowserCatalogQueryTest.cpp:173-225` already
  specifies the same contract.

## Other findings

- In this environment `BrowserCatalogQueryTest::theQueryMatchesNameTagAndMetadata`
  and `categoryNarrowsTheQueryAndEmptyMeansAny` fail when run through ctest:
  `BrowserTagStore::save()` targets `ConfigManager::workingDir()`, which is
  `~/Documents/Zene Studio/` (not present on this box), so tag/category writes
  fail. Unrelated to this cluster; noted, not fixed here.
