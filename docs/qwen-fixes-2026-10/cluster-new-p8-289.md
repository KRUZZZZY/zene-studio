FIXED

# Cluster new-p8-289: result sorting used rounded display values instead of exact metadata

Verdict: **FIXED** — a real bug, fixed at the cause (`src/gui/BrowserResults.cpp`), with a regression
test that fails without the change and passes with it, and GUI captures of the changed entry point
(the results tree's Size/Modified header clicks) driven in the real application.

## What the bug was (evidence, current tree pre-fix)

- `src/gui/BrowserResults.cpp:108` (pre-fix) stored the sort-visible size as integer kilobytes:
  `row->setData(Size, Qt::DisplayRole, sizeBytes / 1024)`. 1025 and 2047 bytes both display and sort
  as `1`, although the header labels the column "Size (KB)" (`src/gui/BrowserSearchView.cpp:181`)
  and the enum contract says the size sorts as a number (`include/BrowserResults.h:58`).
- `src/gui/BrowserResults.cpp:110` (pre-fix, now `:146`) stored the modified time only as a
  second-precision local ISO string, `QDateTime::fromMSecsSinceEpoch(modifiedMs).toString(Qt::ISODate)`,
  via `setText`. Times 500 ms apart inside one displayed second tie, and repeated fall-back local
  times compare equal.
- QTreeWidget's default sorter compares `Qt::DisplayRole` for the sort column (verified against the
  Qt 6.12 `QTreeWidgetItem::operator<` source, which returns
  `QAbstractItemModelPrivate::variantLessThan(data(column, Qt::DisplayRole), …)`), and
  `src/gui/BrowserSearchView.cpp:182` enables sorting with no custom comparator.
- The exact values arrive in `rowOf` (`jsonInteger(item.value("size_bytes"))` /
  `jsonInteger(item.value("modified_ms"))`) and both producers are exact
  (`src/core/ControlBrowserSupport.cpp:221-222`; `src/gui/BrowserSearchViewMedia.cpp:113-114`),
  so the loss was only in `rowOf`.

## The fix

`src/gui/BrowserResults.cpp:103-146`: `rowOf` now creates a `ResultRow` (a `QTreeWidgetItem`
subclass at `:113`) and stores the exact `sizeBytes`/`modifiedMs` as `qlonglong` under two new
roles (`SizeSortRole = Qt::UserRole + 2` at `:108`, `ModifiedSortRole = Qt::UserRole + 3` at `:109`;
`PathRole`/`KindRole` occupy `Qt::UserRole`/`+1`, `include/BrowserResults.h:50-51`, so there is no
collision). `ResultRow::operator<` compares those exact values when the sort column is Size or
Modified and both rows carry them, and otherwise falls back to the base implementation. Display text
is unchanged: integer-KB `DisplayRole` (`:144`), the ISO display string (`:146`), and the `-`
placeholder for `sizeBytes < 0` / `modifiedMs <= 0` (`:143`, `:145`). The single production caller
(`BrowserSearchView::showItems`, `src/gui/BrowserSearchView.cpp:478`) and the Project Media path
flow through the same `rowOf`, so both are fixed together; no producer or wire format changed.

## Test matrix

| Path | What covers it |
|---|---|
| Normal | `LibraryMenusTest::resultRowsSortByExactSizeAndModifiedTimeNotDisplayValues` (`tests/src/gui/LibraryMenusTest.cpp:585`): rows of 1025 vs 2047 bytes and times 500 ms apart inside one displayed second sort ascending by exact metadata on both columns; display text still reads "1" for both sizes and the same ISO second for both times. The capture harness clicks the real Size and Modified headers and asserts the same orders. |
| Failure (the bug) | The same test inserted larger/later first (sorting disabled during populate, as `showItems` does, so insertion does not reorder by Name) fails pre-fix at `LibraryMenusTest.cpp:596`. |
| Exhaustion / reconfiguration | None: pure row construction, no limit, cache or regenerated state; fresh rows per test. Re-enabling sorting after a column sort keeps the exact order (asserted in the regression test). |
| Audio thread | Untouched: GUI-thread row construction and `QTreeWidgetItem::operator<` only; nothing added to process/render paths, no allocation/lock/log on any realtime path. |
| Platforms | `QTreeWidgetItem::operator<` is virtual in Qt 5.15 and Qt 6 (Qt docs, `qtreewidgetitem.html#operator-lt`); `QVariant(qint64)`/`toLongLong()` exist in both; no Qt-6-only API was added. |

## Commands and exit codes

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-289`, branch
`bugs/qwen-new-p8-289`, base `c0482f9ec4`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-289.r2/logs` (`LOG` below).

| Step | Command (from `<worktree>` unless noted) | EXIT |
| --- | --- | --- |
| Build RED test | `cmake --build build --target LibraryMenusTest -j4 > LOG/build-1-red.log 2>&1` | 0 |
| **RED (pre-fix, named)** | `cd build/tests && QT_QPA_PLATFORM=offscreen ./LibraryMenusTest resultRowsSortByExactSizeAndModifiedTimeNotDisplayValues > LOG/test-1-red-named.log 2>&1` | **1** — `FAIL! … Compared pointers are not the same … Loc: LibraryMenusTest.cpp(596)` |
| Build fix + family | `cmake --build build --target zene LibraryMenusTest BrowserProjectMediaTest BrowserDragUrlTest -j4 > LOG/build-2-green-family.log 2>&1` | 0 |
| **GREEN + family** | `cd build/tests && ctest -R '^(LibraryMenusTest\|BrowserProjectMediaTest\|BrowserDragUrlTest)$' --output-on-failure > LOG/test-2-green-family.log 2>&1` | **0** — 3/3 passed |
| 4b save patch | `git diff -- src/gui/BrowserResults.cpp > LOG/fix.patch` | 0 |
| 4b revert | `git apply -R LOG/fix.patch` | 0 |
| 4b build reverted | `cmake --build build --target zene LibraryMenusTest -j4 > LOG/build-3-reverted.log 2>&1` | 0 |
| **4b RED (product change reverted)** | `cd build/tests && ctest -R '^LibraryMenusTest$' --output-on-failure > LOG/test-3-red-proof.log 2>&1` | **8** — `Totals: 28 passed, 1 failed` |
| 4b reapply | `git apply LOG/fix.patch` | 0 |
| 4b build reapplied | `cmake --build build --target zene LibraryMenusTest -j4 > LOG/build-4-reapplied.log 2>&1` | 0 |
| **4b GREEN (restored)** | `cd build/tests && ctest -R '^LibraryMenusTest$' --output-on-failure > LOG/test-4-green-proof.log 2>&1` | **0** — 1/1 passed |
| Reconfigure for the new harness target | `cmake --build build --target zene -j4 > LOG/build-5-reconfigure.log 2>&1` (the build tree's own check re-ran CMake when `tests/CMakeLists.txt` changed; a direct `--target BrowserResultSortCaptureTest` before this exited 2 with "No rule to make target" in round 1) | 0 |
| GUI harness build | `cmake --build build --target BrowserResultSortCaptureTest -j4 > LOG/build-6-capture.log 2>&1` | 0 |
| **GUI harness run** | `cd build/tests && QWEN_CAPTURE_DIR=LOG QT_QPA_PLATFORM=offscreen ./BrowserResultSortCaptureTest > LOG/gui-harness-1.log 2>&1` | **0** — `Totals: 3 passed, 0 failed`; header clicks at column 2 (220,15) and column 3 (370,15) of a 540 px viewport, captures rendered by `window.screenshot` at 1600x1000 |
| Gates | `FEATURE_CHECK_LOG_DIR=LOG/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | **0** — `RESULT: PASS` (all 8 rows PASS, complexity/file-length "no new item in your files"); the new test file was staged with explicit `git add` paths first, which the all-sources recipe needs to derive it (unstaged, the gate fails listing it as not derived) |

## GUI evidence (the changed entry point, driven)

`tests/src/gui/BrowserResultSortCaptureTest.cpp` is the capture harness (the pattern
`BrowserMissingMediaCaptureTest.cpp` uses): it starts the REAL `GuiApplication`, shows the main
window, picks the shell Browser panel's own "Search" source, widens the panel column, puts two
`rowOf` rows (`a.wav`: 1025 bytes, modified second+500 ms; `z.wav`: 2047 bytes, modified second)
into that view's own results tree, then **mouse-clicks the tree's Size header section** and then
its **Modified header section** (`QTest::mouseClick` on the header viewport), rendering each state
with the product's `window.screenshot` command. I opened all three images this session and checked
the rows: both size cells read `1`, both modified cells read the identical `2023-11-14T22:13:20`.

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `LOG/result-sort-before.png`, 1600x1000 | `29022f70fba55168cd58ebd5d4e75a5a5a7706a6ee92d345344fb47caec8ccf8` | the Search source's results before any header click: `z.wav` above `a.wav` (Name descending) |
| `LOG/result-sort-by-size.png`, 1600x1000 | `4054d4e95dd5b398123bd8aa234e4aded53763da73e072d4e594f39c4bda8fce` | after clicking the "Size (KB)" header (sort arrow on Size): `a.wav` (1025 bytes) first, `z.wav` (2047) second — both cells display `1` |
| `LOG/result-sort-by-modified.png`, 1600x1000 | `5870830f66cd3761eb9f046ed9ed9620d1383a9d079d3d7f4825eaddc070b4e3` | after clicking the "Modified" header (sort arrow on Modified): `z.wav` (500 ms earlier) first, `a.wav` second — both cells display the same second |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted: `git apply -R LOG/fix.patch` (EXIT 0), rebuilt (`build-3-reverted.log`, EXIT 0),
  `ctest -R '^LibraryMenusTest$'` **EXIT 8** (`test-3-red-proof.log`: `Totals: 28 passed, 1 failed`,
  failure at `LibraryMenusTest.cpp:596`). Restored: `git apply LOG/fix.patch` (EXIT 0), rebuilt
  (`build-4-reapplied.log`, EXIT 0), same `ctest` **EXIT 0** (`test-4-green-proof.log`). The first
  RED run against the unmodified tree is `test-1-red-named.log`, EXIT 1.
- **The test is deterministic.** No timers, sleeps, threads, filesystem or wall-clock reads: the
  sizes and `modified_ms` are injected constants in the JSON passed to `rowOf`, the modified base
  `1700000000000` is an exact second boundary in every timezone, and the oracle is item pointer
  order after synchronous `sortByColumn` calls. One subtlety found while making it RED: adding the
  rows to a sorting-enabled tree reorders them by the Name column on insertion, which can mask the
  bug, so the test disables sorting during populate exactly as `showItems` does
  (`src/gui/BrowserSearchView.cpp:476-479`) and only then sorts — the first draft without this
  passed pre-fix for that unrelated reason and was corrected before the fix was applied.
- **The fix is at the cause and complete.** `rowOf` is the only place the Size/Modified columns are
  built; its only production caller is `showItems` (`BrowserSearchView.cpp:478`) and the Project
  Media producer feeds the same keys through it (`BrowserSearchViewMedia.cpp:113-114`, with `-1`
  for missing files, whose `-` display is unchanged and whose sort keys are the stored `-1`).
  Columns other than Size/Modified keep the base `QTreeWidgetItem::operator<`; a row missing a
  sort key also falls back to it. Display-role text, column indices, and the `-` placeholders are
  byte-identical to before.
- **No collateral damage.** No file format, saved project, producer or wire JSON changed; missing
  rows still display `-` (the existing `aResultRowForMissingMediaShowsPlaceholdersInsteadOfZeroAnd1970`
  case passes in the family run, `test-2-green-family.log`, EXIT 0). No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — verdict FIXED; the pre-fix lines
  quoted above are from the base tree read this session.
- **Realtime, undo and commands.** GUI thread only; nothing was added to process/render code. No
  control command was added or changed, so `ControlCommandsSnapshot` and the reversibility table
  are untouched, and no undo step is involved. Registration: no new product file; the new capture
  harness test file is registered in `tests/CMakeLists.txt` (source list + `set_tests_properties`)
  and in `tests/all-sources.txt`, staged before the gates so the derivation recipe sees it
  (`gates-1.log`, EXIT 0). `src/gui/BrowserResults.cpp` is a fork file already in
  `tests/fork-sources.txt`; no inherited file was changed.
- **Unverified:** I did not run the whole `ctest` tree (the three binaries in the family run plus
  the capture harness are the ones that cover this code); TSan is not run on this box, and the
  change introduces no shared/threaded state (per-row `QVariant` data on the GUI thread) — reasoned,
  not race-tested.

## Other findings

- None.
