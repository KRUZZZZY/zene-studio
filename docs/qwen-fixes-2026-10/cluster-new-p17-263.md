FIXED

# cluster new-p17-263: an empty root filter silently searches every browser root

## Verdict

FIXED. The finding is real on this branch, and it is real for a stronger reason than the report says: the
blank value was not merely ignored, it was accepted as a successful query that walked every root.

- `src/core/ControlBrowserSupport.cpp:174` (before this change) - `readQueryRoot()` began
  `const QString id = args.value(QStringLiteral("root")).toString().trimmed(); if (id.isEmpty()) { return true; }`.
  A present-but-blank `root` therefore took the same branch as an absent one and set no filter.
- `src/core/BrowserCatalog.cpp:417` - the walk skips a root only when the filter is non-empty:
  `if (!query.root.isEmpty() && query.root != QLatin1String(kRoots[i].id)) { continue; }`. An empty
  `query.root` means every root is walked, which is what "broadens the query" is.
- The sibling reader in the same file already refused this shape: `src/core/ControlBrowserSupport.cpp:126-146`
  (`readQueryPath`) answers `InvalidArgs` for a present-but-empty `path`, with the reason written out at
  `:126-130` - "the caller named a directory to walk and named nothing, so answering with a roots-wide query
  would search somewhere other than what was asked, silently". The same sentence is true of `root`, and
  `root` has the tighter contract of the two: it is an id from a closed list (`browser.roots`), checked
  against `browserRootById()` on the very next line.
- Reproduced before changing anything (log `test-5.log`): `browser.query` with `{"root": ""}` answered
  `ok`, i.e. `blank.ok` was `1`, so the invalid explicit filter ran as a roots-wide search. Same log,
  `tests/src/core/BrowserCollectionStoreWriteTest.cpp:294`.

The internal struct contract is unchanged: `BrowserQuery::root` empty still means "every root"
(`include/BrowserCatalog.h:216`), and a `BrowserQuery` built in C++ with no root keeps walking every root.
What changed is the wire argument, which is where the caller states an intent.

## Fix

One guard at the cause, mirroring `readQueryPath`:

- `src/core/ControlBrowserSupport.cpp:172-193` - `readQueryRoot()` now returns early only when the key is
  ABSENT (`:174`), and refuses a present-but-empty (or whitespace-only, after trimming) value with
  `ControlErrorKind::InvalidArgs` and a message naming the key (`:177-183`). An unknown id keeps its
  existing `NotFound` (`:184-189`).
- `src/core/ControlBrowserSupport.cpp:441-446` - the comment above the shared reader said an empty `root`
  behaves "like an empty 'kind' or 'category'"; that is no longer true, so it now says so and points at
  `readQueryRoot`.

## Callers and siblings checked

`readQueryRoot()` is reached only through `readBrowserQueryArguments()` (`src/core/ControlBrowserSupport.cpp:468`),
whose callers are:

- `browser.query` - `src/core/ControlCommandsBrowser.cpp:151` (the reported path);
- `browser.collection_save` - `src/core/ControlCommandsBrowserCollections.cpp:156`; a collection whose root
  is blank could only ever run as a roots-wide search, so it is refused at save, exactly as the file's own
  comment asks ("a collection that can never run is refused now");
- `browser.collection_run` - through `browserQueryCommand()` (`src/core/ControlCommandsBrowserCollections.cpp:196`),
  so a stored query is held to the same rule;
- `browser.index_query` - `src/core/ControlCommandsBrowserIndex.cpp:153` uses the same reader, but its schema
  (`:249-253`) declares no `root`, so a `root` key cannot reach the reader there (schema validation refuses
  it first, `ControlRegistry.cpp:251`);
- `browser.browse` / `browser.history_go` - `src/core/ControlCommandsBrowserNavigation.cpp:76-84` dispatch
  through `ControlRegistry::instance()->invoke()`, so they re-validate and land in the paths above.

The GUI is not a second broken path: `src/gui/BrowserSearchView.cpp:369-372` inserts `root` only
`if (!m_indexed->isChecked() && !m_root->currentData().toString().isEmpty())`, so an unselected source sends
no key at all. A search of `tests/` finds no other caller: the Python driver
`tests/control-session-library-save.py:216` sends `"root": "samples"`, and `ScriptCommandBridge` treats
`browser.query`'s `root` as a path key (`tests/src/core/ScriptCommandBridgeTest.cpp:195-198`), which is a
separate sandbox rule and unchanged.

The `kind` and `category` facets are deliberately untouched: both are free-form labels where empty means
"any" (`src/core/ControlBrowserSupport.cpp:441-446`, `include/BrowserCatalog.h:200-215`), and no finding
describes them. `root` is an id from a closed list, which is why it takes the `path` rule. `browser.roots`,
`browser.tags`, `browser.categories`, `browser.peaks*`, `browser.reindex`, `browser.similar` do not read a
`root` and are unchanged.

## Regression test

`tests/src/core/BrowserCollectionStoreWriteTest.cpp:290` -
`aBlankRootFilterIsRefusedNotBroadened()`. It covers:

- normal path A: `browser.query` with the key ABSENT still succeeds (all roots), so the retained behaviour is
  asserted, not assumed;
- normal path B: `browser.query` with `root: "samples"` still succeeds, so the new check does not reject the
  filter it exists for;
- failure path: `root: ""` is `InvalidArgs` with a message naming `root`, and `root: "   "` is the same
  refusal, so trimming cannot turn it back into "no root given";
- the second path into the same reader: `browser.collection_save` with a blank `root` is `InvalidArgs` and
  `browser.collection_run` on that name is `NotFound`, i.e. the store gained nothing;
- exhaustion/reconfiguration: none exists for this argument - no bound, no store format and no setting is
  touched, and `limit`/`offset` clamping is unchanged;
- audio thread: the reader runs in the control-thread handler; no process/render code is touched;
- platforms: plain `QString`/`QJsonObject`, no POSIX or GUI-only call, no Qt-6-only API, so the Qt 5 and
  MSVC hosted builds see the same code.

It lives in `BrowserCollectionStoreWriteTest.cpp` rather than `ControlBrowserCommandsTest.cpp` because that
file is at the file-length gate's ceiling: the gate counts CODE lines and reported 517 for it with the test
there (`gates-1.log`: `FAIL  file-length  NEW: new file over 500 lines:
tests/src/core/ControlBrowserCommandsTest.cpp (517)`); without the test it measures exactly 500. The
collections file is the same command group, is a command-level browser suite, and its subject
(`browser.collection_save`) is one of the callers of the shared reader. Its measured size before this change
was 205 code lines.

## Commands and results (copied from this session's logs; `logs` is the run's log folder)

First RED, with the test briefly in `ControlBrowserCommandsTest.cpp` (before the gate forced the move):

```
cmake --build <build> --target ControlBrowserCommandsTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R ControlBrowserCommandsTest --output-on-failure > logs/test-1.log 2>&1; echo EXIT=$?
EXIT=8
FAIL!  : ControlBrowserCommandsTest::aBlankRootIsRefusedInsteadOfSearchingEveryRoot() Compared values are not the same
   Actual   (blank.ok): 1
   Expected (false)   : 0
   Loc: [../../tests/src/core/ControlBrowserCommandsTest.cpp(249)]
Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted, 701ms
```

Step 4b, product hunk reversed (the test file moved to its final home in between):

```
git diff -- src/core/ControlBrowserSupport.cpp > logs/fix.patch; echo DIFF_EXIT=$?
DIFF_EXIT=0
git apply -R logs/fix.patch; echo APPLY_REVERSE_EXIT=$?
APPLY_REVERSE_EXIT=0
cmake --build <build> --target BrowserCollectionStoreWriteTest -j4 > logs/build-5.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^BrowserCollectionStoreWriteTest$' --output-on-failure > logs/test-5.log 2>&1; echo EXIT=$?
EXIT=8
FAIL!  : BrowserCollectionStoreWriteTest::aBlankRootFilterIsRefusedNotBroadened() Compared values are not the same
   Actual   (blank.ok): 1
   Expected (false)   : 0
   Loc: [../../tests/src/core/BrowserCollectionStoreWriteTest.cpp(294)]
Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 564ms
```

Restored, rebuilt (with `zene`) and rerun:

```
git apply logs/fix.patch; echo APPLY_EXIT=$?
APPLY_EXIT=0
cmake --build <build> --target BrowserCollectionStoreWriteTest ControlBrowserCommandsTest zene -j4 > logs/build-6.log 2>&1; echo EXIT=$?
EXIT=0
cd build/tests && ctest -R '^BrowserCollectionStoreWriteTest$' --output-on-failure > logs/test-6.log 2>&1; echo EXIT=$?
EXIT=0
1/1 Test #306: BrowserCollectionStoreWriteTest ...   Passed    1.45 sec
```

Family run (the browser command group that shares the reader and the store):

```
cd build/tests && ctest -R '^(ControlBrowserCommandsTest|BrowserCollectionStoreWriteTest|BrowserCatalogTest|BrowserTempoKeyTest)$' --output-on-failure > logs/test-6b.log 2>&1; echo EXIT=$?
EXIT=0
100% tests passed, 0 tests failed out of 4
1/4 Test  #35: BrowserTempoKeyTest ...............   Passed    0.25 sec
2/4 Test  #36: BrowserCatalogTest ................   Passed    0.08 sec
3/4 Test  #75: ControlBrowserCommandsTest ........   Passed    0.67 sec
4/4 Test #306: BrowserCollectionStoreWriteTest ...   Passed    1.32 sec
```

Gates (the procedure's exact command, unpiped):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-3.log 2>&1; echo EXIT=$?
EXIT=0
RESULT: PASS
```

The gate run before the test moved (`logs/gates-1.log`) exited 1 with the single line quoted in the
regression-test section above; nothing else failed in it.

Registration: no new file. `src/core/ControlBrowserSupport.cpp` is already listed at
`tests/fork-sources.txt:1748` and `tests/src/core/BrowserCollectionStoreWriteTest.cpp` at `:2948`, so
`tests/upstream-modifications.txt` needs no entry either (no inherited file changed).

## Self-check

- **Verdict and evidence:** REAL/FIXED, with the pre-fix branch at `src/core/ControlBrowserSupport.cpp:174`
  and the widening at `src/core/BrowserCatalog.cpp:417`; the failure was reproduced as `blank.ok == 1` in
  `test-1.log` and `test-5.log`, not inferred.
- **Regression fails without the fix, passes with it:** `test-5.log` EXIT=8 on
  `tests/src/core/BrowserCollectionStoreWriteTest.cpp:294` with only
  `src/core/ControlBrowserSupport.cpp` reversed (`logs/fix.patch`), and `test-6.log` EXIT=0 after
  `git apply logs/fix.patch` (APPLY_EXIT=0) and a rebuild. The patch file holds the product file only.
- **Deterministic:** the test calls commands synchronously, writes nothing outside the slot's
  `QTemporaryDir` store, uses no timer, sleep, thread, wall clock or external process, and asserts on
  replies only. There is no sampling or ordering dependency: it creates nothing the other slots count.
- **Cause and completeness:** the guard is in the one reader every path shares, and every caller of that
  reader was checked above (`browser.query`, `browser.collection_save`, `browser.collection_run`,
  `browser.index_query`, `browser.browse`/`history_go`). No second place builds a root filter from JSON:
  `query->root` is assigned only in `readQueryRoot()`.
- **No collateral damage:** an absent key still walks every root and a valid id still narrows (both
  asserted); an unknown id still answers `NotFound` (`ControlBrowserCommandsTest::refusalsAreTypedAndChangeNothing`
  passes unchanged in `test-6b.log`); the store format, the schemas, `limit`/`offset` clamping and the
  struct-level "empty root = every root" contract are untouched. One behaviour does change for data written
  by a pre-fix client: a collection stored with `root: ""` now answers `InvalidArgs` at
  `browser.collection_run` instead of silently searching every root. That is the same consequence the
  existing `path` rule already has for such a collection, it is confined to library state (not project
  files), and no in-repo or GUI writer produces such an entry.
- **Realtime, undo, commands:** nothing new runs on the audio thread (the change is in a control-thread
  argument reader: one branch and one string, no allocation on any render path), no undo step is added or
  merged, and no control command is added or renamed, so `ControlCommandsSnapshot` is unchanged.
- **Gates and registration:** `gates-3.log` EXIT=0, `RESULT: PASS`, no FAIL line; both changed files were
  already registered, so this commit adds no manifest entry and no new file.
- **ALREADY-FIXED / FALSE-POSITIVE question:** not applicable - the verdict is FIXED, and the pre-fix code
  that shows the defect is `src/core/ControlBrowserSupport.cpp:174` (the
  `if (id.isEmpty()) { return true; }` branch, which accepted a blank filter) with the widening at
  `src/core/BrowserCatalog.cpp:417`. The same command answered `ok` with `root: ""` in `test-5.log`.

## Other findings

- `BrowserCatalogQueryTest` fails two slots on this branch, before and after this job: from `test-3.log`,
  with this job's product hunk reversed, `theQueryMatchesNameTagAndMetadata()`
  (`tests/src/core/BrowserCatalogQueryTest.cpp:146`, `runBrowserQuery(byTag).matched` 0 vs 1) and
  `categoryNarrowsTheQueryAndEmptyMeansAny()` (`:181`,
  `store.setCategory(kick, "Drums")` returned FALSE). That suite does not include
  `ControlRegistry`/`ControlBrowserSupport` (`:32-46`) and drives `runBrowserQuery()` with a `BrowserQuery`
  struct directly, so the reader changed here is unreachable from it. Not fixed here.
- `readBrowserQueryArguments()` treats a blank `kind` and a blank `category` as "any"; that is the documented
  policy for those facets (`include/BrowserCatalog.h:200-215`) and no finding covers it, so it was left
  alone. If a future finding asks for the same rule on `kind`, `readQueryRoot` is the shape to copy.
