FIXED

# cluster new-p18-30 - the effect picker's format button label is clipped

The finding: `src/gui/modals/EffectSelectDialog.cpp:~135`, the "Zene Studio" filter button is fixed at
50 px wide, too narrow for its label, so the native plug-in filter cannot be read when the picker opens.

## Verdict: FIXED (real, at the widget)

Cause. The picker builds its format column from two parallel lists,
`src/gui/modals/EffectSelectDialog.cpp:117-118`:

```cpp
QStringList buttonLabels = { tr("All"), "Zene Studio", "LADSPA", "LV2", "VST" };
QStringList buttonSearchString = { "", "Zene Studio", "LADSPA", "LV2", "VST" };
```

and gave every one of those buttons, and the favourites star above them, a fixed 50 x 50 square
(`button->setFixedSize(50, 50);`, the same in the premier loop and on `favourites`). A QVBoxLayout can
never give such a button more than its 50 px maximum, so a label wider than 50 px is elided by the style.
Measured on this box (`QPushButton::sizeHint()`, what `QStyle::sizeFromContents(CT_PushButton)` asks for):

| label | width the style needs | width before |
| --- | --- | --- |
| All | 45 px | 50 px |
| Zene Studio | 99 px | 50 px (elided) |
| LADSPA | 77 px | 50 px (elided) |
| LV2 | 52 px | 50 px (elided by 2 px) |
| VST | 54 px | 50 px (elided by 4 px) |

The pre-fix capture, taken by the test through the product's `window.screenshot`, is
`effect-picker-red-before-fix.png` (sha256 `f71d8d146ea0f1a24a2486a632224873d334281e700451d9c5cb95ec14ab581f`):
the native filter reads "\u2248 St" and LADSPA reads ".DSI".

Fix. The two squares become a fixed height and a minimum width:
`favourites->setFixedHeight(50); favourites->setMinimumWidth(50);` (`:127-128`) and
`button->setFixedHeight(50); button->setMinimumWidth(50);` (`:145-146`). The column is a QVBoxLayout,
so it is now as wide as its widest label and every control in it gets that width; the 50 px row height is
unchanged, and when no label is wider than 50 px the geometry is exactly what it was. The click handler,
the labels and the search strings are untouched. Post-fix capture
`effect-picker-format-buttons.png` (sha256 `13dc8842c581ef7ac050cdaedce65b2000a55c5af2fe5c71e48f82722d6c5f90`)
shows all five labels whole, with the native "Amplifier" row (Type "Zene Studio") listed after the
"Zene Studio" button was clicked.

Reachability, stated plainly: no file under `src/` constructs `EffectSelectDialog` today - the effect
rack's own "Add effect" opens the newer `DevicePicker` (`tests/src/gui/EffectRackAddTest.cpp`), and a
`multi_grep` for `EffectSelectDialog` finds only the class's own `.cpp`/`.h`, a comment in
`src/core/ControlDeviceHosted.cpp:286`, `src/gui/CMakeLists.txt:380`, the tests and the docs. The class is
still compiled into the product and its own GUI test opens it; the defect was in that code and is gone
wherever the dialog is shown. It is listed again under "Other findings".

## Test matrix

New regression test: `tests/src/gui/EffectSelectDialogButtonsTest.cpp` (GUI harness: the real
`GuiApplication` over a throwaway home, the build's own plug-in modules).

| path | case | what it drives |
| --- | --- | --- |
| normal: every format button in the real dialog | `everyFilterButtonShowsItsWholeLabel` | each of the five buttons' own width against `sizeHint().width()` (the width the style needs for its label) |
| the reported failure | same case | the "Zene Studio" button, 50 px wide, needing 99 px - the assertion that fails without the fix |
| clicking each filter (the sibling of the geometry change) | `eachFilterButtonAppliesItsOwnType` | a real `QTest::mouseClick` on every button in turn; the visible rows must equal the rows whose Type the button names ("All" carries the empty search string, `EffectSelectDialog.cpp:118`) |
| reconfiguration | `EffectSelectDialog` constructor path | the column geometry is set once, in the constructor; the organiser's favourite/folder/hidden changes only re-filter (`setOrganiserFilter`), they do not rebuild the column - untouched, and covered by `EffectPickerOrganiserTest` |
| capture | `eachFilterButtonAppliesItsOwnType` | after the "Zene Studio" click, the product's own `window.screenshot` (`window=active`), falling back to the dialog's `grab()` where the platform keeps no active window |
| audio thread | none | no process/render code is touched; the change is constructor geometry in a GUI dialog |
| supported platforms | build | `setFixedHeight`/`setMinimumWidth` exist in Qt 5 and Qt 6; no Qt-6-only API is used |

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-30.r1/logs`)

| step | command | exit | log |
| --- | --- | --- | --- |
| registration (whole-tree manifest) | `bash tests/all-sources-reproduce.sh` | 0 (`REPRODUCES`) | `allsources-1.log` |
| RED build | `cmake --build build --target EffectSelectDialogButtonsTest -j4` | 0 | `build-red-2.log` |
| RED test | `cd build/tests && ctest -R '^EffectSelectDialogButtonsTest$' --output-on-failure` | **8** (`the Zene Studio filter button is 50 px wide; its label needs 99 px`) | `test-red-1.log` |
| GREEN build (product) | `cmake --build build --target zene -j4` | 0 | `build-green-3.log` |
| GREEN build (test) | `cmake --build build --target EffectSelectDialogButtonsTest -j4` | 0 | `build-green-3.log` |
| GREEN test | `cd build/tests && ctest -R '^EffectSelectDialogButtonsTest$' --output-on-failure` | **0** | `test-green-2.log` |
| proof 1: product patch out | `git diff -- src/gui/modals/EffectSelectDialog.cpp > .../logs/fix.patch` | 0 | `fix.patch` (27 lines) |
| proof 2: revert | `git apply -R .../logs/fix.patch` | 0 | - |
| proof 3: rebuild | `cmake --build build --target zene -j4` then `... --target EffectSelectDialogButtonsTest -j4` | 0, 0 | `build-proof-red-1.log` |
| proof 4: test without the fix | `cd build/tests && ctest -R '^EffectSelectDialogButtonsTest$' --output-on-failure` | **8** | `test-proof-red-1.log` |
| proof 5: restore | `git apply .../logs/fix.patch` | 0 | - |
| proof 6: rebuild | `cmake --build build --target zene -j4` then `... --target EffectSelectDialogButtonsTest -j4` | 0, 0 | `build-proof-green-1.log` |
| proof 7: test with the fix | `cd build/tests && ctest -R '^EffectSelectDialogButtonsTest$' --output-on-failure` | **0** | `test-proof-green-1.log` |
| family | `cmake --build build --target EffectSelectDialogFilterTest EffectPickerOrganiserTest -j4` | 0 | `build-family-1.log` |
| family | `cd build/tests && ctest -R '^(EffectSelectDialogButtonsTest\|EffectSelectDialogFilterTest\|EffectPickerOrganiserTest)$' --output-on-failure` | 0 (3/3 passed) | `test-family-1.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `feature-check-1.log` |

Notes on two environment facts seen this session:
* `cmake -S . -B build` is refused by the lane guard (`bunny-guard: configuring is the parent's job`,
  exit 97, `configure-red-1.log`); the build system regenerates through
  `cmake --build build --target zene`, which is how the new test target appeared (`build-zene-reconfigure-1.log`).
* The test sets `LMMS_PLUGIN_DIR` from its own `LMMS_TEST_PLUGIN_DIR` define inside `initTestCase()`, the
  way `EffectRackAddTest` does; no shell command of mine sets that variable.

## Files changed

* `src/gui/modals/EffectSelectDialog.cpp` - the fix (two pairs of `setFixedHeight`/`setMinimumWidth`).
* `tests/src/gui/EffectSelectDialogButtonsTest.cpp` - the regression test and its capture.
* `tests/CMakeLists.txt` - registers the test (list entry, `QT_QPA_PLATFORM=offscreen`, the build's
  plug-in modules, and `add_dependencies(... amplifier)` so a targeted build lists one native effect).
* `tests/fork-sources.txt`, `tests/all-sources.txt` - the new test source, registered.
* `tests/upstream-modifications.txt` - the two inherited files above, with reasons.

## Self-check

`submit_check.py` printed `RESULT: PASS` (`submit-check-1.log`, exit 0). Its five ASK items:

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
   `git apply -R .../logs/fix.patch` (exit 0), rebuilt (`build-proof-red-1.log`, both builds exit 0) and
   ran `ctest -R '^EffectSelectDialogButtonsTest$'`: **exit 8**, `the Zene Studio filter button is 50 px
   wide; its label needs 99 px` (`test-proof-red-1.log`). Restored with `git apply .../logs/fix.patch`
   (exit 0), rebuilt (`build-proof-green-1.log`, exit 0), ran the same command: **exit 0**
   (`test-proof-green-1.log`). The original RED run of the freshly written test is `test-red-1.log`
   (exit 8) and its GREEN run is `test-green-2.log` (exit 0).
2. **Deterministic: no wall-clock timing, no sleeps, no races.** The assertion compares the button the
   constructor built with that button's own `sizeHint()` - the width `QStyle::sizeFromContents(CT_PushButton)`
   derives from its text and the active font, i.e. the seam is the style itself, not a constant. The clicks
   are `QTest::mouseClick(button, Qt::LeftButton, Qt::NoModifier, button->rect().center())` on the real
   widget, and each step only calls `QCoreApplication::processEvents()` to drain the posted events - no
   `QTimer`, no `qSleep`, no ordering assumption. The expected row list is derived from the rows the same
   picker showed under "All", so the case holds for an empty catalogue and for a populated one instead of
   depending on which plug-ins this build happened to produce.
3. **The fix is at the cause and complete.** Both places that fixed that column's size are changed: the
   favourites star (`src/gui/modals/EffectSelectDialog.cpp:127-128`) and the five format buttons built in
   the loop (`:145-146`). Their siblings are untouched and consistent: `buttonLabels`/`buttonSearchString`
   (`:117-118`) keep the same five labels and search strings, and the `clicked` handler that feeds
   `m_model.setEffectTypeFilter(searchString)` is unchanged - the second test case clicks all five and holds
   the visible rows to the types each names. `DualColumnFilterProxyModel` (`include/EffectSelectDialog.h:51-90`)
   is unchanged. Nothing else in the tree builds this column: a `multi_grep` for `EffectSelectDialog.h`
   across `src/**` matches only its own `.cpp`, and `src/gui/shell/DevicePicker.cpp:98` has its own format
   labels without a fixed width.
4. **No collateral damage.** No save format, project loader, limit or check is touched: the change is two
   widget geometry calls in a constructor. The 50 px floor is kept (`setMinimumWidth(50)`), so a column
   whose labels all fit inside 50 px renders exactly as before, and the row height is unchanged. No other
   caller can be affected, because nothing else constructs the dialog (see "Other findings").
5. **Verdict is FIXED**, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply. The evidence that the
   defect was real is the pre-fix measurement the test failed with - 50 px wide against 99 px of label at
   `src/gui/modals/EffectSelectDialog.cpp:145` (the old `setFixedSize(50, 50)`) - and its capture
   `effect-picker-red-before-fix.png`, which shows the clipped labels.

## Other findings

* `EffectSelectDialog` has no construction site in `src/` - nothing opens the older effect picker any
  more (`src/gui/shell/DevicePicker.cpp` replaced it for the racks and the Inspector). The class, its
  filter proxy and its organiser are still built, tested and maintained, so the label defect was real
  code, but a person cannot reach it from the current menus. Removing or re-wiring the dialog is a
  product decision, not this bug fix.
* The application style sheet caps a push button's height (`maximumSize` 50, `minimumSize` height 30 on
  these buttons), so `setFixedHeight(50)` behaves as the previous `setFixedSize(50, 50)` did - the height
  is governed by the theme either way. That is why only the width was the defect.
