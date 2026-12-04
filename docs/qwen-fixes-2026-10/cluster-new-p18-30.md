FALSE-POSITIVE

# cluster new-p18-30 - the native plug-in filter button label is clipped

Revised after review: the finding names `src/gui/modals/EffectSelectDialog.cpp`, but no product path
opens that dialog. The effect picker a person reaches is `DevicePicker`, and the readability criterion -
the native plug-ins must be identifiable - is already met there. The round-1 geometry change to the
unreachable dialog is withdrawn in this round.

## What the product actually does

* The real entry point: `src/gui/EffectRackView.cpp:252` `EffectRackView::addEffect()`, which calls
  `DevicePicker::pick(this, DevicePicker::Kind::Effect, tr("Add effect"))` at
  `src/gui/EffectRackView.cpp:257`. Its own comment says so: "the searchable device picker the Device
  panel uses (DevicePicker.h) ... in place of the older select dialog".
* `EffectSelectDialog` has no construction site: a `multi_grep` for `EffectSelectDialog` across the
  worktree finds only its own `src/gui/modals/EffectSelectDialog.cpp` and `include/EffectSelectDialog.h`,
  one comment (`src/core/ControlDeviceHosted.cpp:286`), the build list (`src/gui/CMakeLists.txt:380`),
  tests and docs. Nothing in `src/` includes its header or constructs it.
* The reachable picker has no fixed-width filter buttons to clip. `src/gui/shell/DevicePicker.cpp:135-200`
  builds a search field (`:132`, "Search by name, vendor, format or type"), a five-column `QTreeWidget`
  (`:142`) whose columns are `QHeaderView::ResizeToContents` (`:143`, with only Name stretched, `:144`),
  a caption and a button box. The format is a per-row cell, never a fixed square.
* The native label in that picker is `devicelabels::formatLabel` (`src/gui/shell/DevicePicker.cpp:95-104`):
  `builtin` -> `tr("Built-in")`, `ladspa` -> `LADSPA`, `lv2` -> `LV2`. Native devices also carry the vendor
  "Zene Studio" (`src/core/ControlDeviceCatalogue.cpp:167`).
* The filter is the search field, and it matches the Format words: every row's haystack is all five of its
  columns joined and lower-cased (`src/gui/shell/DevicePicker.cpp:80`), so typing "built-in" narrows the
  list to the native devices.

So the finding's "what" - a 50 px button in `EffectSelectDialog` - is a true statement about that class,
but its "when" ("Opening the effect picker clips the label") is not reachable, and the picker that is
reachable cannot clip its format text because the column sizes to its content.

## Evidence through the real entry point (this round)

`tests/src/gui/EffectRackAddTest.cpp::theNativeFormatIsReadWholeInTheRealPicker` (added this round):

1. clicks the rack's own **Add effect** button (`QTest::mouseClick` on the visible `QPushButton`),
2. inside the modal the click opens, types `Built-in` into the picker's own search field
   (`QTest::keyClicks` on `devicePickerSearch`), i.e. the word the Format column shows,
3. reads the Format column (`devicePickerRows`, the column whose header says `Format`): every shown row
   reads `Built-in`, the column is drawn at least as wide as its text needs (measured this run: **61 px
   column for 40 px of text**), and the shown rows equal the rows whose Format cell says `Built-in`,
4. types a word no device carries (`no-such-device-in-this-build`) and requires the list to empty - so the
   search, not the catalogue, is what narrows it,
5. leaves the picker on the native rows and captures it with the product's own `window.screenshot`
   (`window=active`), falling back to the dialog's `grab()` where the platform keeps no active window.

The capture `effect-rack-picker-built-in.png` shows the driven state: "Built-in" typed in the search, the
"Amplifier" row with Format `Built-in` and Vendor `Zene Studio` drawn whole, and "1 device(s)".

## Withdrawal of the round-1 change

Round 1 changed the dead dialog (`src/gui/modals/EffectSelectDialog.cpp`: `setFixedHeight(50)` +
`setMinimumWidth(50)` instead of `setFixedSize(50, 50)`) and added `tests/src/gui/EffectSelectDialogButtonsTest.cpp`.
Both are reverted in this round, together with their registrations (`tests/CMakeLists.txt`,
`tests/fork-sources.txt`, `tests/all-sources.txt`, and the two `tests/upstream-modifications.txt` reasons):

```
git show 8e48d6bd35:src/gui/modals/EffectSelectDialog.cpp > src/gui/modals/EffectSelectDialog.cpp
git rm --cached tests/src/gui/EffectSelectDialogButtonsTest.cpp && rm -f tests/src/gui/EffectSelectDialogButtonsTest.cpp
git diff --stat 8e48d6bd35 -- src/ include/ plugins/     # prints nothing: no product file differs from the base
```

Reconnecting that dialog (or repairing it) is a product decision; nothing in this job's evidence says the
old picker is coming back, so it is not done here.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-30.r2/logs`)

| step | command | exit | log |
| --- | --- | --- | --- |
| registration (whole-tree manifest) | `bash tests/all-sources-reproduce.sh` | 0 (`REPRODUCES`) | `allsources-1.log` |
| build (product + test) | `cmake --build build --target zene -j4` then `... --target EffectRackAddTest -j4` | 0, 0 | `build-1.log` |
| the test file | `cd build/tests && ctest -R '^EffectRackAddTest$' --output-on-failure` | 0 | `test-1.log` |
| evidence slot, direct | `cd build/tests && QWEN_CAPTURE_DIR=<logs> ./EffectRackAddTest theNativeFormatIsReadWholeInTheRealPicker` | 0 | `test-2-slot.log` ("61 px wide ... needing 40 px") |
| rebuild after the filter check | `cmake --build build --target EffectRackAddTest -j4` | 0 | `build-3.log` |
| the test file again | `cd build/tests && QWEN_CAPTURE_DIR=<logs> ctest -R '^EffectRackAddTest$' --output-on-failure` | 0 (1/1 passed) | `test-3.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | `feature-check-1.log` |

Nothing was weakened: no test, assertion, gate or baseline was edited; the round-1 test is removed with
the product change it measured, not disabled.

## Files changed this round

* `tests/src/gui/EffectRackAddTest.cpp` - the real-entry-point case above and its helpers
  (`PickerRead`, `columnTitled`, `shownCells`, `widestTextOf`, `captureDialog`, `readFormatColumn`).
* `tests/CMakeLists.txt` - `add_dependencies(EffectRackAddTest amplifier)`, so the picker that test opens
  lists a native effect; the four round-1 registration blocks are removed.
* `tests/upstream-modifications.txt` - the two round-1 reasons removed, one reason for the CMake change.
* `tests/fork-sources.txt`, `tests/all-sources.txt` - the round-1 test's entries removed.
* `src/gui/modals/EffectSelectDialog.cpp` - restored to the base content (round-1 fix withdrawn).
* `tests/src/gui/EffectSelectDialogButtonsTest.cpp` - deleted (round-1 test withdrawn).

## Self-check

`submit_check.py` printed `RESULT: PASS` for this round (`submit-check-1.log`, exit 0). Its five ASK
items, answered for a claim-only closure:

1. **The regression test FAILS with your product change reverted and PASSES with it.** There is no
   product change in this round's diff (`git diff --stat 8e48d6bd35 -- src/ include/ plugins/` prints
   nothing), so this item becomes: the evidence case passes on the shipped product, and it does not pass
   by accident - it fails if the reachable picker's Format cell were cut (step 3 compares the column width
   with the text width the cell needs) or if the search stopped narrowing (step 4 requires an unmatched
   word to empty the list). Both are the criterion the finding names, measured on the real widget.
   `test-3.log`: `1/1 Test #501: EffectRackAddTest ... Passed`, log exit 0.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** The only timer is
   `onceModal` (the file's existing helper) waiting for the modal dialog a click opens, with no timing
   assertion; every number compared is read from the widgets themselves (`QTreeWidget::columnWidth`,
   `QFontMetrics::horizontalAdvance` on the rows' own font, the visible rows' cells). The typed query is
   `QTest::keyClicks` on the real search field, the click is `QTest::mouseClick` on the real button, and
   each step drains posted events with `QCoreApplication::processEvents()`.
3. **The fix is at the cause and complete.** There is nothing to fix in the reachable path: the picker's
   Format cell is a `ResizeToContents` column (`src/gui/shell/DevicePicker.cpp:143`) and native devices
   read `Built-in` (`:95-104`), both verified at runtime. Siblings checked: `EffectRackView::addEffect`
   (`:252-257`) is the only route into the picker from the rack; `DevicePicker::pick` is also used by the
   Device panel and the Inspector's "Add Insert..." (`tests/src/gui/InspectorAddInsertCaptureTest.cpp`),
   which get the same dialog and the same resize-to-contents columns; the finding's `EffectSelectDialog`
   has no caller at all.
4. **No collateral damage.** No product file changed in this round (`git diff --stat 8e48d6bd35 -- src/
   include/ plugins/` is empty), so no project, save format, limit or caller behaves differently. The one
   build-level change is a test dependency (`EffectRackAddTest` builds the existing `amplifier` module
   first); it alters no product artefact.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** FALSE-POSITIVE:
   `src/gui/EffectRackView.cpp:257` opens `DevicePicker` from the rack's "Add effect";
   `src/gui/shell/DevicePicker.cpp:142-144` gives the picker columns that resize to their content, with
   the native format spelt `Built-in` at `:95-104`; and no file under `src/`, `include/` or `plugins/`
   constructs `EffectSelectDialog`, the dialog the finding names.

## Other findings

* `EffectSelectDialog` (and its filter proxy and organiser) is dead code in this tree: built, tested, and
  reachable by nothing. Removing it, or re-wiring it, is a product decision - not this job.
* The reachable picker spells the native format "Built-in" while the native vendor is "Zene Studio"
  (`src/core/ControlDeviceCatalogue.cpp:167`); the old dialog used "Zene Studio" as the *format* filter
  label. That naming difference is worth knowing but is not a defect of this finding.
* `EffectRackAddTest::addEffectPicksFromTheDevicePicker` carries a pre-existing `QSKIP` for hosts that
  catalogue no "Amplifier"; the new amplifier dependency makes that skip unreachable in normal builds.
  The skip was not added here and was not removed.
