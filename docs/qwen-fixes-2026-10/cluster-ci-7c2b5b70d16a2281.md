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

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | the dialog's file-format layout is found, its first label is `File format:`, the page below it is non-empty | `layoutItemsAreOnlyReadThroughMutablePointers` PASS |
| normal (existing) | every encoder selected in turn; page labels, order and count follow the item data | `theFormatPageFollowsTheItemDataNotItsPosition` PASS |
| failure | a layout item read through a `const` pointer (the CI defect, reconstructed) | build fails: `static assertion failed: Qt 5 declares QLayoutItem::widget() non-const` |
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

`tests/src/gui/ExportQualityControlsTest.cpp::layoutItemsAreOnlyReadThroughMutablePointers` (new slot). It is a
compile-time contract plus a run:

```cpp
static_assert(!std::is_invocable_v<decltype(&itemWidget), const QLayoutItem*>,
    "Qt 5 declares QLayoutItem::widget() non-const (qlayoutitem.h:78): keep the item mutable");
```

`decltype(&itemWidget)` is `QWidget* (*)(QLayoutItem*)`, so passing a `const QLayoutItem*` is not invocable and
the assertion holds. Re-introducing the const — the exact defect CI hit — makes the accessor
`QWidget* (*)(const QLayoutItem*)`, `is_invocable` becomes true, and this file **stops compiling on Qt 6**,
where the bug used to hide. The slot then drives the real dialog and asserts the label the two helpers read.

Determinism: no timing, sleeps or races. The RED is a compile-time assertion (evaluated at build), and the
runtime half reads a dialog that is constructed synchronously; nothing is injected or waited on.

## Commands and exit codes (logs in `.../ci-7c2b5b70d16a2281.r1/logs`)

Baseline — the unmodified file **does build on this box**, which is why the defect reached CI:

```
cmake --build build --target ExportQualityControlsTest -j4        > build-1-red.log       EXIT=0
```

RED — the accessor back to the CI form (`const QLayoutItem*`), guard present:

```
cmake --build build --target ExportQualityControlsTest -j4        > build-2-red.log       EXIT=2
  error: static assertion failed: Qt 5 declares QLayoutItem::widget() non-const (qlayoutitem.h:78): keep the item mutable
```

GREEN — the fix:

```
cmake --build build --target ExportQualityControlsTest -j4        > build-3-green.log     EXIT=0
./ExportQualityControlsTest layoutItemsAreOnlyReadThroughMutablePointers > test-2-slot.log EXIT=0
  PASS   : ExportQualityControlsTest::layoutItemsAreOnlyReadThroughMutablePointers()
  Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 672ms
```

Family (from `build/tests`; the three dialog/export siblings were built first, `build-5-siblings.log` EXIT=0):

```
ctest -R 'ExportQualityControls|ExportProjectDialog|ExportChannels' --output-on-failure > test-4-family.log EXIT=0
  1/4 ExportQualityControlsTest ....... Passed    2/4 ExportChannelsTest ............... Passed
  3/4 ExportProjectDialogReportTest ... Passed    4/4 ExportProjectDialogPresetTest .... Passed
  100% tests passed out of 4
```

A wider `ctest -R Export` (`test-3-family.log`, EXIT=8) failed only because 13 binaries are not built in this
local tree and ctest reports them as `***Not Run` — not run, not failing. `test-1-green.log` shows the same for
`ExportChannelsTest` before it was built.

## 4b — the test catches the bug (reverse/forward apply)

The whole change is in one **test** file, so there is no non-test hunk to reverse: the "product" hunk and the
test live in the same file. `fix.patch` is therefore the single line that carries the defect — the accessor's
const qualification — diffed from the CI form to the fixed form:

```
--- a/tests/src/gui/ExportQualityControlsTest.cpp
+++ b/tests/src/gui/ExportQualityControlsTest.cpp
-QWidget* itemWidget(const QLayoutItem* item)
+QWidget* itemWidget(QLayoutItem* item)
```

```
git apply -R .../logs/fix.patch                                   GIT_APPLY_R_EXIT=0   (4b-revert-apply.log)
  accessor now: line 70  QWidget* itemWidget(const QLayoutItem* item)
cmake --build build --target ExportQualityControlsTest -j4         BUILD       EXIT=2   (build-6-4b-red.log)
git apply .../logs/fix.patch                                      GIT_APPLY_EXIT=0     (4b-restore-apply.log)
cmake --build build --target ExportQualityControlsTest -j4         BUILD_EXIT=0         (build-7-4b-green.log)
ctest -R 'ExportQualityControls' --output-on-failure               CTEST_EXIT=0         (test-5-4b-green.log)
  1/1 Test #558: ExportQualityControlsTest ........   Passed
```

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

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
   (`git apply -R fix.patch`): build `EXIT=2`, `static assertion failed: Qt 5 declares QLayoutItem::widget()
   non-const`. Restored (`git apply fix.patch`): build `BUILD_EXIT=0`, ctest `CTEST_EXIT=0`. Chain of custody:
   `4b-revert-apply.log`, `build-6-4b-red.log`, `4b-restore-apply.log`, `build-7-4b-green.log`,
   `test-5-4b-green.log`. Honest limit, stated plainly: the *original* file compiles on this box
   (`build-1-red.log` EXIT=0) because only Qt 6 is installed, so the RED cannot be "the historical lines on a
   Qt 6 compiler". The RED is the same const qualification CI rejected, which now fails here; the Qt 5 CI leg
   remains the end-to-end gate.
2. **Deterministic: no wall-clock timing, sleeps or races.** The failing half is a `static_assert` evaluated at
   compile time — there is no clock, thread or schedule in it. The runtime half constructs
   `ExportProjectDialog` synchronously in the test thread and reads its layout items; no timers, no
   `QTest::qWait`, no injected timestamps needed because nothing time-dependent is observed.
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
   (`test-4-family.log`, EXIT=0). No new limit or validation was added that other callers could exceed.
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
