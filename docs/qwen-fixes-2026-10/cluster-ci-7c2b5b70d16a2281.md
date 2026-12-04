FIXED

# Cluster ci-7c2b5b70d16a2281 — the Qt 5 leg cannot compile ExportQualityControlsTest

Finding (Luna patrol): hosted CI on train `050/m0-train-63` at `53b1264c9b31e4b8a94fcfaf082c314b50a89b0a`,
run 47336841465, `linux-arm64 / Build` failed while building `tests/CMakeFiles/ExportQualityControlsTest.dir/src/gui/ExportQualityControlsTest.cpp.o`:

```
ExportQualityControlsTest.cpp:73:89: error: passing 'const QLayoutItem' as 'this' argument discards qualifiers [-fpermissive]
  const auto* label = item != nullptr ? qobject_cast<QLabel*>(item->widget()) : nullptr;
/usr/include/aarch64-linux-gnu/qt5/QtWidgets/qlayoutitem.h:78:22: note: in call to 'virtual QWidget* QLayoutItem::widget()'
```

## Verdict: REAL — a test-file defect (Qt 5 / Qt 6 portability), not a product defect

`53b1264c` is in this clone and HEAD is an ancestor of it (`git rev-list --count HEAD..53b1264c` = 234,
`53b1264c..HEAD` = 0), and `git diff HEAD 53b1264c -- tests/src/gui/ExportQualityControlsTest.cpp` is empty,
so the file is byte-identical at the pinned CI commit and here.

| Evidence | Where |
|---|---|
| both helpers bound the layout item to a **const** pointer, then called the non-const `widget()` on it | `tests/src/gui/ExportQualityControlsTest.cpp:72` and `:85` at base (`git diff` shows the removed lines) |
| Qt 6 declares `widget()` **const**, so the file compiles on this box | `/usr/include/qt6/QtWidgets/qlayoutitem.h:42` — `virtual QWidget *widget() const;` (Qt 6.12.0) |
| Qt 5 declares `widget()` **non-const**, so the same line is an error there | `qlayoutitem.h:78` on the aarch64 Qt 5 headers of the failing leg — `virtual QWidget *widget();`, quoted by the CI log above |
| the local compiler rejects the Qt 5 shape with the *identical* message, and accepts the fixed shape | scratch `/tmp`-free repro in the log folder, `scratch-qt5shape/compile.log`: `error: passing 'const QLayoutItem' as 'this' argument discards qualifiers [-fpermissive]` … `note: in call to 'QWidget* QLayoutItem::widget()'`, EXIT=1; the mutable-parameter form in the same file compiles with no diagnostic |
| the const binding was the anomaly: every other read in this file and in the GUI suite uses the mutable item `itemAt()` returns | same file `:228, :237, :245, :248, :276`; `tests/src/gui/LibraryMenusTest.cpp:455`; `tests/src/gui/MicrotunerScaleFileTest.cpp:275`; `tests/src/gui/TrackFolderMenuTest.cpp:380`; `tests/src/gui/ArrangerTimelineTestParts1.h:287` |
| the other `const QLayoutItem*` uses in the tree are legitimate and NOT affected: they only call const members (`sizeHint()`, `minimumSize()`, `layout()`) | `include/BrowserSearchRow.h:68`, `include/MixerModeBarLayout.h:67`, `src/gui/ControlLayout.cpp:221` |

This is a **test** defect: the product builds and is unchanged. It escapes every local run because only Qt 6
is installed here, and it only ever shows on the Qt 5 legs of hosted CI.

## Round 2 — the send-back and what changed

Round 1 was sent back as `test-proves-nothing`: the regression checked only the new helper's signature, so
restoring the two original const reads still built (exit 0) and still passed (exit 0). That was correct — both
guards from round 1 lived inside the helper bodies, and restoring the original hunk deletes them in the same
edit, leaving nothing to complain.

Round 2 adds `noLayoutItemIsDeclaredConst`, which reads this file itself and fails on any line that declares a
layout item through a const pointer. It sits outside both helpers, so deleting them no longer hides the defect.
The proofs were re-run the way the reviewer ran them — restoring the original reads, then building and running
`ctest -R '^ExportQualityControlsTest$'` — for both reads together and for each one alone:

| Restored | build | focused ctest | which line is named |
|---|---|---|---|
| both original reads (the CI hunk) | `BUILD_EXIT=0` | `CTEST_EXIT=8` | `line(s) 101, 114` |
| helper 1 only (`formatSettingsLayout`) | `BUILD1_EXIT=0` | `CTEST1_EXIT=8` | `line(s) 101` |
| helper 2 only (`pageRows`) | `BUILD2_EXIT=0` | `CTEST2_EXIT=8` | `line(s) 115` |
| none — the fix in place | `BUILD_EXIT=0` | `CTEST_EXIT=0` 1/1 passed | — |

Round 1's compile-time path is kept and still holds: with the accessor back in the CI form the build itself
stops (`EXIT=2`).

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | the dialog's file-format layout is found, its first label is `File format:`, the page below it is non-empty | `layoutItemsAreOnlyReadThroughMutablePointers` PASS |
| normal (existing) | every encoder selected in turn; page labels, order and count follow the item data | `theFormatPageFollowsTheItemDataNotItsPosition` PASS |
| failure (signature) | a layout item read through a `const` pointer at the accessor (the CI defect, reconstructed) | build fails: `static assertion failed: Qt 5 declares QLayoutItem::widget() non-const` |
| failure (restored reads) | either original `const QLayoutItem*` declaration put back, deleting the in-helper asserts with it | `noLayoutItemIsDeclaredConst` fails: `line(s) 101, 114 declare a layout item through a const pointer` |
| failure (null item) | `itemAt()` returning `nullptr` | guarded by the same `item != nullptr` test as before, unchanged |
| exhaustion / reconfiguration | an encoder removed from the list (the constructor's unavailable-encoder state) and every item re-selected | `theFormatPageFollowsTheItemDataNotItsPosition` second half PASS |
| audio thread | not applicable — no audio-path code touched; the diff is a test file only | — |
| supported platforms | Qt 5.15 and Qt 6 both declare `widget()` differently; the fix reads through the mutable item `itemAt()` returns, so it is valid on both, and on MSVC (no compiler-specific construct; `std::is_invocable_v` is C++17) | scratch repro + Qt 6 build PASS |

## The fix (one expression, at the cause)

`itemWidget` is the single place the test reads a layout item's widget, and it keeps the item **mutable** —
`QLayoutItem*`, exactly what `QFormLayout::itemAt` returns and what the rest of this file and the GUI suite
already use. A `const QLayoutItem` is what Qt 5 rejects and Qt 6 accepts.

```cpp
//! QLayoutItem::widget() is non-const in Qt 5 (qlayoutitem.h:78) and const in Qt 6 (qlayoutitem.h:42).
//! QFormLayout::itemAt hands back a mutable item, so it is read through a mutable pointer: a const
//! QLayoutItem compiles on the Qt 6 legs and breaks the Qt 5 one (CI run 47336841465).
QWidget* itemWidget(QLayoutItem* item)
{
	return item != nullptr ? item->widget() : nullptr;
}
```

Both helpers (`formatSettingsLayout`, `pageRows`) now read through it, and the regression keeps it that way.

## Regression test

Three checks, two compile-time and one that walks the file, so a restored const read cannot pass:

1. `layoutItemsAreOnlyReadThroughMutablePointers` (slot) — `itemWidget` refuses a const item:

```cpp
static_assert(!std::is_invocable_v<decltype(&itemWidget), const QLayoutItem*>,
    "Qt 5 declares QLayoutItem::widget() non-const (qlayoutitem.h:78): keep the item mutable");
```

`decltype(&itemWidget)` is `QWidget* (*)(QLayoutItem*)`, so a `const QLayoutItem*` is not invocable. The slot
then drives the real dialog and asserts the label the two helpers read.

2. Each helper asserts the item it holds is mutable (`66d9e50e62`, QA correction):

```cpp
auto* item = candidate->itemAt(0, QFormLayout::LabelRole);
static_assert(!std::is_const_v<std::remove_pointer_t<decltype(item)>>, "Qt 5 requires a mutable layout item");
const auto* label = qobject_cast<QLabel*>(itemWidget(item));
```

3. `noLayoutItemIsDeclaredConst` (slot) — the check that closes the hole the first two leave. Both of those
live **inside** the helper bodies, so restoring the original hunk deletes them in the same edit (that is exactly
what round 1 was sent back for: restoring both reads still built and passed). This slot reads
`ExportQualityControlsTest.cpp` itself through `QFINDTESTDATA` and fails on any line that declares a layout item
through a const pointer (a line naming the const type **and** assigning from it):

```cpp
const QString path = QFINDTESTDATA("ExportQualityControlsTest.cpp");
...
const QStringList offending = constLayoutItemDeclarations(QString::fromUtf8(source.readAll()));
QVERIFY2(offending.isEmpty(), qPrintable(QStringLiteral(
    "line(s) %1 declare a layout item through a const pointer: ...").arg(...)));
```

The needle is built from two string pieces so the check cannot match its own text, and requiring an assignment
on the line keeps the signature guard's own mention of the const type from counting.

Determinism: no timing, sleeps or races. Checks 1 and 2 are compile-time assertions; check 3 reads a static
source file, so it returns the same verdict on every run. Nothing is injected or waited on.

## Commands and exit codes (round 2 logs in `.../ci-7c2b5b70d16a2281.r2/logs`)

Baseline — the unmodified file **does build on this box**, which is why the defect reached CI:

```
cmake --build build --target ExportQualityControlsTest -j4        > build-1-red.log       EXIT=0
```

GREEN — the committed state plus the new check:

```
cmake --build build --target zene ExportQualityControlsTest -j4    > build-1.log           BUILD_EXIT=0
ctest -R '^ExportQualityControlsTest$' --output-on-failure         > test-1.log            CTEST_EXIT=0   1/1 passed
```

RED, round 2 — the reviewer's exact scenario: **both original const layout-item reads restored**, the full CI
hunk including the per-helper asserts (which the restore deletes with it). The build still succeeds, as the
reviewer observed, and the focused test now fails:

```
git apply -R .../logs/fix-AB.patch                                 REVERT_EXIT=0   (red-AB.log)
cmake --build build --target zene ExportQualityControlsTest -j4    BUILD_EXIT=0    (build-red-AB.log)
ctest -R '^ExportQualityControlsTest$' --output-on-failure         CTEST_EXIT=8    (test-red-AB.log)
  FAIL!  : ExportQualityControlsTest::noLayoutItemIsDeclaredConst() 'offending.isEmpty()' returned FALSE.
           (line(s) 101, 114 declare a layout item through a const pointer: ...)
  0% tests passed, 1 tests failed out of 1
git apply .../logs/fix-AB.patch                                    RESTORE_EXIT=0  (red-AB.log)
```

RED, round 2 — each declaration restored on its own, so "either" is covered separately:

```
helper 1 only:  git apply -R fix-1.patch  REVERT1_EXIT=0   BUILD1_EXIT=0   CTEST1_EXIT=8  (red-1/test-red-1)
  FAIL!  : noLayoutItemIsDeclaredConst() ... (line(s) 101 declare a layout item through a const pointer ...)
  git apply fix-1.patch                   RESTORE1_EXIT=0
helper 2 only:  git apply -R fix-2.patch  REVERT2_EXIT=0   BUILD2_EXIT=0   CTEST2_EXIT=8  (red-2/test-red-2)
  FAIL!  : noLayoutItemIsDeclaredConst() ... (line(s) 115 declare a layout item through a const pointer ...)
  git apply fix-2.patch                   RESTORE2_EXIT=0
```

GREEN after restoring the fix, and the file is byte-identical to the pre-patch copy:

```
cmp -s green.cpp tests/src/gui/ExportQualityControlsTest.cpp       IDENTICAL=0     (green-confirm.log)
cmake --build build --target zene ExportQualityControlsTest -j4    BUILD_EXIT=0    (build-green.log)
ctest -R '^ExportQualityControlsTest$' --output-on-failure         CTEST_EXIT=0    (test-green.log)  1/1 passed
```

Round 1 also showed the compile-time path: with the accessor back in the CI form (`const QLayoutItem*`), the
build stops on check 1 — `build-2-red.log` EXIT=2, `static assertion failed: Qt 5 declares
QLayoutItem::widget() non-const` (`...r1/logs`).

Family (from `build/tests`):

```
ctest -R 'ExportQualityControls|ExportProjectDialog|ExportChannels' --output-on-failure > test-family.log EXIT=0
  1/4 ExportQualityControlsTest ....... Passed    2/4 ExportChannelsTest ............... Passed
  3/4 ExportProjectDialogReportTest ... Passed    4/4 ExportProjectDialogPresetTest .... Passed
  100% tests passed out of 4
```

A wider `ctest -R Export` in round 1 (`test-3-family.log`, EXIT=8) failed only because 13 binaries are not built
in this local tree and ctest reports them as `***Not Run` — not run, not failing.

## 4b — the test catches the bug (reverse/forward apply)

The whole change is in one **test** file, so there is no non-test hunk to reverse: the "product" hunk and the
test live in the same file. Round 1 diffed only the accessor's const qualification, which is why the RED it
showed was weaker than the defect. Round 2 diffs **the two original reads themselves**, so reversing the patch
puts the exact CI code back — `const QLayoutItem* item = ...` plus `item->widget()` in both helpers, deleting the
per-helper asserts in the same edit:

```
--- a/tests/src/gui/ExportQualityControlsTest.cpp
+++ b/tests/src/gui/ExportQualityControlsTest.cpp
-		const QLayoutItem* item = candidate->itemAt(0, QFormLayout::LabelRole);
-		const auto* label = item != nullptr ? qobject_cast<QLabel*>(item->widget()) : nullptr;
+		auto* item = candidate->itemAt(0, QFormLayout::LabelRole);
+		static_assert(!std::is_const_v<std::remove_pointer_t<decltype(item)>>, "Qt 5 requires a mutable layout item");
+		const auto* label = qobject_cast<QLabel*>(itemWidget(item));
...and the same pair in pageRows()
```

```
git apply -R .../logs/fix-AB.patch                                REVERT_EXIT=0    (red-AB.log)
cmake --build build --target zene ExportQualityControlsTest -j4    BUILD_EXIT=0     (build-red-AB.log)
ctest -R '^ExportQualityControlsTest$' --output-on-failure         CTEST_EXIT=8     (test-red-AB.log)
  FAIL!  : noLayoutItemIsDeclaredConst() ... (line(s) 101, 114 declare a layout item through a const pointer)
git apply .../logs/fix-AB.patch                                   RESTORE_EXIT=0   (red-AB.log)
cmp -s green.cpp tests/src/gui/ExportQualityControlsTest.cpp      IDENTICAL=0      (green-confirm.log)
cmake --build build --target zene ExportQualityControlsTest -j4    BUILD_EXIT=0     (build-green.log)
ctest -R '^ExportQualityControlsTest$' --output-on-failure         CTEST_EXIT=0     (test-green.log)  1/1 passed
```

Each declaration was also restored on its own, so "either" is proven separately: helper 1 alone gives
`BUILD1_EXIT=0` / `CTEST1_EXIT=8` naming line 101 (`fix-1.patch`, `test-red-1.log`), helper 2 alone gives
`BUILD2_EXIT=0` / `CTEST2_EXIT=8` naming line 115 (`fix-2.patch`, `test-red-2.log`), each restored with
`RESTORE1_EXIT=0` / `RESTORE2_EXIT=0`.

Round 1 additionally proved the compile-time path: with the accessor back in the CI form
(`const QLayoutItem*`), check 1 fails the build — `build-2-red.log` EXIT=2, `static assertion failed: Qt 5
declares QLayoutItem::widget() non-const`; restored, `BUILD_EXIT=0` / `CTEST_EXIT=0`
(`...r1/logs`).

## Gates

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>   > gates-1.log   GATES_EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace
  PASS no-tautology / doc-figures / complexity / file-length
  RESULT: PASS
```

`tests/src/gui/ExportQualityControlsTest.cpp` already carries its entries in `tests/upstream-modifications.txt`,
so no list file changes; no new source file was added.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Round 2 puts
   the original reads back (`git apply -R fix-AB.patch`, `REVERT_EXIT=0`): the build still succeeds
   (`BUILD_EXIT=0`, exactly what round 1's reviewer observed) and the focused test now fails
   (`CTEST_EXIT=8`, `FAIL! : noLayoutItemIsDeclaredConst() ... line(s) 101, 114`). Restored
   (`RESTORE_EXIT=0`): build `BUILD_EXIT=0`, ctest `CTEST_EXIT=0`, 1/1 passed, and the file is byte-identical
   to the pre-patch copy (`IDENTICAL=0`). Each declaration alone is caught too: helper 1 → `CTEST1_EXIT=8`
   (line 101), helper 2 → `CTEST2_EXIT=8` (line 115), both with `BUILD*_EXIT=0`. Chain of custody:
   `red-AB.log`, `build-red-AB.log`, `test-red-AB.log`, `red-1.log`, `test-red-1.log`, `red-2.log`,
   `test-red-2.log`, `green-confirm.log`, `build-green.log`, `test-green.log` (all in `...r2/logs`). The
   compile-time path is still proven from round 1 (`build-2-red.log` EXIT=2, `...r1/logs`). Honest limit,
   stated plainly: Qt 5 headers are not installed on this box, so the Qt 5 leg itself must confirm the build;
   what is proven here is that every route back to the const read now fails locally.
2. **Deterministic: no wall-clock timing, sleeps or races.** Checks 1 and 2 are `static_assert`s evaluated at
   compile time; check 3 reads a static source file through `QFINDTESTDATA`, so it returns the same verdict on
   every run. The runtime half constructs `ExportProjectDialog` synchronously in the test thread and reads its
   layout items — no timers, no `QTest::qWait`, no injected timestamps, because nothing time-dependent is
   observed.
3. **The fix is at the cause and complete; every caller and sibling checked.** The cause is the const
   qualification of the item the two helpers read. Both helpers were changed (`formatSettingsLayout`,
   `pageRows` — the only two call sites of `itemWidget`), and `itemWidget` is the only place the file touches
   `QLayoutItem`. Siblings checked: every other layout-item read in this file (at base
   `:228, :237, :245, :248, :276`; unchanged by this commit, shifted to `:235, :244, :252, :255, :283`)
   and in the GUI suite (`LibraryMenusTest.cpp:455`, `MicrotunerScaleFileTest.cpp:275`,
   `TrackFolderMenuTest.cpp:380`, `ArrangerTimelineTestParts1.h:287`) already uses the mutable item, so they
   are consistent and needed no change. The remaining `const QLayoutItem*` in the tree
   (`include/BrowserSearchRow.h:68`, `include/MixerModeBarLayout.h:67`, `src/gui/ControlLayout.cpp:221`) only
   call const members and are correct — deliberately left alone.
4. **No collateral damage.** No product code changed, so no project file, saved data, limit or check is
   affected: the diff is confined to `tests/src/gui/ExportQualityControlsTest.cpp`. The dialog is only read,
   never written, by the new slot. The four export-dialog/export tests that share this area all pass
   (`test-family.log`, CTEST_EXIT=0). No new limit or validation was added that other callers could exceed.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is FIXED. For completeness the code that shows
   the defect was real is `tests/src/gui/ExportQualityControlsTest.cpp:72` and `:85` at base, read against
   `/usr/include/qt6/QtWidgets/qlayoutitem.h:42` (const) versus the Qt 5 `qlayoutitem.h:78` (non-const) quoted
   in the CI log and reproduced locally in `scratch-qt5shape/compile.log`.

No skip, `QEXPECT_FAIL`, `xfail` or disabled assertion was added; the new slot asserts unconditionally.

## Scope notes

- No change under `src/gui` — the diff is `tests/src/gui/...`, so no GUI-harness screenshot applies: there is
  no changed GUI entry point to drive, the dialog itself is unchanged.
- No file under `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `*Take*` or `AudioEngine*` changed, so no
  `state-sequence` applies.
- No control command added or changed; `ControlCommandsSnapshot` is untouched.

## Other findings

- `ctest -R Export` in this local tree reports 13 `***Not Run` tests (`ExportDitherTest`,
  `ExportNoiseShaperTest`, `ExportWavDitherTest`, `ExportWavWriteErrorTest`, `SurroundExportTest`,
  `MidiExportTest`, `StemExportTest`, `ControlStemExportTest`, `RealtimeExportMenuTest`,
  `ExportProjectDialogReportTest`, `CarlaVst2ExportTest`, `ExportProjectDialogPresetTest`,
  `PluginExportBranchTest`). Their binaries are simply not built here; this is a local build-tree gap, not a
  regression, and I built the two dialog siblings that matter for this area. Not fixed here.
- `PluginExportBranchTest` is named `PluginExportBranchTest` in the log but `build/tests` has no binary for it;
  worth a separate look if the queue ever needs that family green locally.
