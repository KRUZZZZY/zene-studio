FIXED

# gui-1201-session-b-cpu-diagnostics-audio-device-t-e7d694fc07a6: the audio-device table clipped its Reading labels

## Verdict: REAL (fixed)

The finding's line still points at the cause. `makeTable` (`src/gui/shell/CpuDiagnosticsDialog.cpp:48`) creates each
table and gives it one header policy:

```
48  QTableWidget* makeTable(const QStringList& headers, const QString& name, QWidget* parent)
56      table->horizontalHeader()->setStretchLastSection(true);
```

`setStretchLastSection(true)` hands every remaining pixel to the last section. The other sections keep the style's
default resize mode (`QHeaderView::Interactive`) and were therefore created at the default width - **100 px**, as the
new test measures - so the audio-device table's `Reading` column (`m_device`, `:107`) is the one column that holds a
label list ("Engine sample rate", "Input sample rate", "Engine late periods") and it got 100 px, of which 96 px are
left for text after the delegate's own margins (`QStyle::PM_FocusFrameHMargin`, 2 px per side). "Engine sample rate"
needs 112 px, so the delegate elided it to "Engine sample …" while the `Value` column held ~440 px of unused width -
exactly what the sweep saw ("Engine samp...", "Engine late ..."), and it persisted while scrolling because nothing
ever resized that column.

Reproduced from this branch's product code during this session: the same window driven by the CPU readout's action,
before the fix (`shots/cpu-diagnostics-before.png`): rows read "Engine sample…", "Device sample…", "Input sample …"
beside a `Value` column as wide as the window. After the fix (`shots/cpu-diagnostics-after.png`) the same rows read
in full.

## Fix

`src/gui/shell/CpuDiagnosticsDialog.cpp:130-132` - the device table's own header policy, one statement in the window's
constructor:

```cpp
	// The Reading column is as wide as its labels, so none is elided ("Engine samp...") while the Value column
	// holds the rest of the window's width.
	m_device->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
```

The label column is sized to its contents (and stays sized as the labels change: `ResizeToContents` re-measures on
every `refresh()`, which is why the test checks the table again after the window rebuilt its rows); the last section
still stretches, so the `Value` column keeps the window's free width. `makeTable` is untouched, so the synthesis and
late-period tables keep the policy they had.

No data path changed: the table is rebuilt from `mixer.cpu_load`'s `audio_device` on every `refresh()`, nothing about
the table is saved or read back, no command was added or altered (`mixer.cpu_load` is unchanged), and the file is
GUI-only - no process, render or play path, so nothing new runs on the audio thread. The header
`include/CpuDiagnosticsDialog.h` is untouched, so only the two targets built below needed rebuilding.

Callers checked: `CpuDiagnosticsDialog::open` (the readout's action, `addCpuDiagnosticsAction` at `:228`) and the
window's own twice-a-second `refresh()` are the only paths - neither touches column widths. Siblings checked: the
other two tables from `makeTable` (`m_tracks`, `m_late`) and the eight other widgets in the fork that stretch their
last section (`ChordProgressionPanel.cpp:137`, `ItemListPanel.cpp:265`, `ListTable.cpp:84`, `LivecodePanel.cpp:152`,
`MixerMaskingReport.cpp:74`, `ModulatorPanel.cpp:169`, `TempoMapPanel.cpp:206`, `ArticulationMapEditor.cpp:109`); their last column is the descriptive width-bearing one, not a short label column beside a value column, so
they are left exactly as they were. Where the fork already fixed this exact shape it did what this fix does
(`src/gui/ClipEffectsDialog.cpp:98`, `src/gui/shell/DevicePicker.cpp:143`).

## Regression test

`tests/src/gui/CpuDiagnosticsDialogTest.cpp:212` - `theReadingColumnFitsEveryLabel`, driving the real window the way a
musician reaches it: `TransportReadouts::load()` → the CPU readout's own `cpuDiagnosticsAction` → `trigger()` → the
`CpuDiagnosticsDialog` it opened, then its audio-device table. Helpers: `readingLabelsFit` (`:274`) - for every row the
label the delegate would draw (`QFontMetrics::elidedText` in the room the column leaves beside its text) must equal the
label the row carries; `valueColumnHasTheFreeWidth` (`:294`) - the `Value` column, not the `Reading` column, holds the
window's free width; `saveScreenshotIfAsked` (`:308`) - writes the dialog's rendering to `ZENE_CPUDIAG_SHOT` when that
names an absolute path (the picture an offscreen run leaves; no control command opens this window).

Without the fix it fails on the symptom, from `test-3.log`:

```
FAIL!  : CpuDiagnosticsDialogTest::theReadingColumnFitsEveryLabel() 'readingLabelsFit(table).isEmpty()' returned FALSE.
         (the Reading column is 100 px (96 px for text) and draws 'Engine sample rate' as 'Engine sample …';
         'Engine sample rate' needs 112 px)
```

The test is deterministic: no sleeps, timers or wall-clock reads. It measures the widget's own geometry
(`columnWidth`, `QStyle::PM_FocusFrameHMargin`, `QFontMetrics`) after one `QApplication::processEvents()` that flushes
the show's geometry, and re-checks after the window's own `refresh()` rebuilt every row. The refresh timer runs only
when events are processed and the data it re-reads is the same Dummy device, so the assertion cannot flip with time.

### Test matrix

| Path | What is exercised | Where |
|---|---|---|
| normal | the CPU readout's action opens the window; every Reading label is drawn in full at the window's startup size | `theReadingColumnFitsEveryLabel` |
| failure (the defect) | a label the column cannot draw in full is reported with its widths; the Value column must hold the free width, not the labels | `readingLabelsFit`, `valueColumnHasTheFreeWidth` |
| exhaustion | none applies: the table has a fixed 11-row label list, no resource, limit or quota; the room is a plain subtraction and never negative for these widths | same slot |
| reconfiguration | `dialog->refresh()` (called by the timer twice a second) rebuilds every row; the column is re-measured and still fits | same slot, second assertion |
| audio-thread constraints | none apply: the change is one header-policy statement in a `QDialog` constructor; no process/render/play path, no allocation, lock, log or signal on the audio thread | - |
| supported platforms | `QHeaderView::setSectionResizeMode`/`Qt::ResizeToContents`, `QStyle::PM_FocusFrameHMargin`, `QFontMetrics::elidedText`/`horizontalAdvance` - Qt 5.15 and 6, no Qt-6-only API, no POSIX-only path handling (the shot hook uses `QFileInfo::isAbsolute`) | - |

## Evidence (logs in `~/.config/kads/zene/state/runs/gui-1201-session-b-cpu-diagnostics-audio-device-t-e7d694fc07a6.r1/logs/`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| baseline build of the unmodified test | `cmake --build build --target CpuDiagnosticsDialogTest -j4` | 0 | `build-1.log` |
| baseline run, green before anything changed | from `build/tests`: `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | 0 | `test-1.log` |
| RED draft (first test revision) | `cmake --build build --target CpuDiagnosticsDialogTest -j4` then the same ctest | build 0, test **8** | `build-2.log`, `test-2.log` |
| RED (final test revision, unfixed product) | `cmake --build build --target CpuDiagnosticsDialogTest -j4` then the same ctest | build 0, test **8** | `build-3.log`, `test-3.log` |
| GREEN (fix applied) | `cmake --build build --target zene CpuDiagnosticsDialogTest -j4` then the same ctest | build 0, test **0** | `build-4.log`, `test-4.log` |
| screenshot of the fixed window | from `build/tests`: `ZENE_CPUDIAG_SHOT=<logs>/shots/cpu-diagnostics-after.png ./CpuDiagnosticsDialogTest theReadingColumnFitsEveryLabel` | 0 | `test-5-shot.log` |
| family (first attempt: two binaries not built yet, so "Not Run") | from `build/tests`: `ctest -R 'Cpu\|Diagnostics' --output-on-failure` | **8** | `test-6-family.log` |
| 4b revert: `git diff -- src/gui/shell/CpuDiagnosticsDialog.cpp > <logs>/fix.patch` | | 0 (`DIFF_EXIT`) | `patch-1.log` |
| 4b revert: `git apply -R <logs>/fix.patch` | | 0 (`REVERT_EXIT`) | `patch-1.log` |
| 4b RED build | `cmake --build build --target zene CpuDiagnosticsDialogTest AudioDeviceDiagnosticsTest TrackManagerCpuColumnCaptureTest -j4` | 0 | `build-5.log` |
| 4b RED run (product reverted, test in place) | from `build/tests`: `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | **8** | `test-7-red-after-revert.log` |
| 4b screenshot of the reverted window | from `build/tests`: `ZENE_CPUDIAG_SHOT=<logs>/shots/cpu-diagnostics-before.png ./CpuDiagnosticsDialogTest theReadingColumnFitsEveryLabel` | **1** (the picture is written before the assertions) | `test-8-shot-before.log` |
| 4b family, reverted | from `build/tests`: `ctest -R 'Cpu\|Diagnostics' --output-on-failure` | **8** (the new test fails; `ControlCpuDiagnostics` fails the same way as below) | `test-9-family-reverted.log` |
| 4b restore: `git apply <logs>/fix.patch` | | 0 (`APPLY_EXIT`) | `patch-2.log` |
| 4b GREEN build | `cmake --build build --target zene CpuDiagnosticsDialogTest AudioDeviceDiagnosticsTest TrackManagerCpuColumnCaptureTest -j4` | 0 | `build-6.log` |
| 4b GREEN run (final state) | from `build/tests`: `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | **0** | `test-10-green-restored.log` |
| family (final state) | from `build/tests`: `ctest -R 'Cpu\|Diagnostics' --output-on-failure` | **8**: 4 of 5 pass - `AudioDeviceDiagnosticsTest`, `CpuDiagnosticsDialogTest`, `TrackManagerCpuColumnCaptureTest`, `ControlDeviceDiagnostics`; `ControlCpuDiagnostics` fails "no loadable instrument in this build", identically with the fix reverted (`test-9-family-reverted.log`) | `test-11-family-green.log` |
| GUI harness on the rebuilt `zene` | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <worktree>/build/zene <logs>/ui-harness` | 0: `PASS: shell control-surface driver (every check held)` | `gui-harness-1.log` |
| gates, before the commit (product + test) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped) | 0: all eight rows PASS, `RESULT: PASS` | `gates-1.log` |
| gates, after the commit (product + test + this report, 3 changed files) | the same command | 0: all eight rows PASS, `RESULT: PASS` | `gates-2.log` |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-b-cpu-diagnostics-audio-device-t-e7d694fc07a6` | 0: every mechanical row PASS, `RESULT: PASS - submit` | `submit-1.log` |

### Pictures

| Picture | Command that produced it | EXIT | sha256 |
|---|---|---|---|
| `shots/cpu-diagnostics-before.png` - product code reverted, the defect visible ("Engine sample…", "Device sample…", "Input sample …") | `cd <worktree>/build/tests && ZENE_CPUDIAG_SHOT=<logs>/shots/cpu-diagnostics-before.png ./CpuDiagnosticsDialogTest theReadingColumnFitsEveryLabel` | 1 (expected: the test failed; the picture is written first) | `9da3f21d33a846136c56baea7335a97b31c6f6571037a51b3f58fcfd41fbb28f` |
| `shots/cpu-diagnostics-after.png` - the fix, the same rows in full beside the wide Value column | `cd <worktree>/build/tests && ZENE_CPUDIAG_SHOT=<logs>/shots/cpu-diagnostics-after.png ./CpuDiagnosticsDialogTest theReadingColumnFitsEveryLabel` | 0 | `fc7c86b60226c3f0352017637c6b49a47c6cd48b7708f087f0222f25ead52371` |
| `ui-harness/shell-arrange.png`, `shell-mix.png`, `shell-edit.png` - the harness's own `window.screenshot` renders of the rebuilt binary | the GUI harness row above | 0 | `941560e8…`, `91edb63e…`, `e39405bd…` |

Why the dialog picture comes from the window itself rather than `window.screenshot`: no registered command opens
`CpuDiagnosticsDialog` - it is reached only through the CPU readout's context-menu action
(`addCpuDiagnosticsAction`), so `window.screenshot` can only capture the main window, and adding a command for a bug
fix is out of scope (it would move the `ControlCommandsSnapshot` canary). The GUI harness was still run on the rebuilt
`zene` (`gui-harness-1.log`, exit 0, three `window.screenshot` PNGs in `<logs>/ui-harness/`), and the picture above is
the very widget the regression test drives - the same offscreen Qt, the same `QWidget::grab()` the command uses.

## Files

- `src/gui/shell/CpuDiagnosticsDialog.cpp` - the fix (`:130-132`). Fork-NEW, already listed in
  `tests/fork-sources.txt:3835`; no list change needed.
- `tests/src/gui/CpuDiagnosticsDialogTest.cpp` - the regression slot and its helpers. Fork-NEW, already listed in
  `tests/fork-sources.txt:3839`; no new file, so `tests/upstream-modifications.txt` is untouched.
- `docs/qwen-fixes-2026-10/cluster-gui-1201-session-b-cpu-diagnostics-audio-device-t-e7d694fc07a6.md` - this report
  (the `fork-sources` and `all-sources-reproduce` gates pass with it, `gates-1.log`).

No command, schema or reversibility table changed (`tools/mcp-zene-control/zene_control/commands_snapshot.json` and
`src/core/ControlReversibilityTableShell.cpp` are untouched).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`patch-1.log`: `DIFF_EXIT=0`, `REVERT_EXIT=0`; `git status` then showed only the test modified), rebuilt
   (`build-5.log` `BUILD_EXIT=0`), ran `test-7-red-after-revert.log` **EXIT=8** - `theReadingColumnFitsEveryLabel`
   fails with `the Reading column is 100 px (96 px for text) and draws 'Engine sample rate' as 'Engine sample …'`.
   Restored (`patch-2.log`: `APPLY_EXIT=0`), rebuilt (`build-6.log` `BUILD_EXIT=0`), ran
   `test-10-green-restored.log` **EXIT=0** - all slots pass. The same pair exists for the first test revision
   (`test-2.log` EXIT=8 unfixed, `test-4.log` EXIT=0 fixed).
2. **The test is deterministic.** It reads widget geometry (`columnWidth`, `QStyle::PM_FocusFrameHMargin`,
   `QFontMetrics::elidedText`/`horizontalAdvance`) and the row texts after one `QApplication::processEvents()` that
   flushes the show's geometry; no `QTest::qWait`, sleep, clock, random value or thread. The window's 500 ms refresh
   timer cannot fire inside that single `processEvents()` call, and the data it re-reads (the Dummy device) is the
   same, so a refresh would not change a single width. Repeated runs this session gave the same verdicts (test-2/3/7/8
   red, test-1/4/5/10 green).
3. **The fix is at the cause and complete.** The cause is the header policy of the device table: the last section
   stretched and the label column left at the default width. The fix sets that column to `ResizeToContents`, in the
   window's constructor, so it holds for the first draw and for every later `refresh()` (second assertion in the slot
   proves the rebuild). Callers: `CpuDiagnosticsDialog::open` and `refresh` - neither sets column widths, and no other
   file reads `audioDevice()` except this test. Siblings: `makeTable` (shared) is unchanged, so the synthesis and
   late-period tables keep their exact widths; the eight other widgets in the fork that stretch their last section
   (`ChordProgressionPanel.cpp:137`, `ItemListPanel.cpp:265`, `ListTable.cpp:84`, `LivecodePanel.cpp:152`,
   `MixerMaskingReport.cpp:74`, `ModulatorPanel.cpp:169`, `TempoMapPanel.cpp:206`,
   `ArticulationMapEditor.cpp:109`) are last-column-descriptive tables where stretching is right - none is a short label column beside a value column, so none is changed. The one that is, this window, now
   matches the fork's own solved cases (`ClipEffectsDialog.cpp:98`, `DevicePicker.cpp:143`).
4. **No collateral damage.** Nothing is persisted: the table is rebuilt from `mixer.cpu_load` on each refresh, no
   column width is saved, and no command, schema, project file or save format changed. No limit or check was added, so
   no caller can be rejected by it. Behaviour outside the column width is unchanged: same rows, same labels, same
   order, same texts - `theCpuReadoutOpensTheMarksAgentsRead`, `theDeviceTableShowsTheCommandsDeviceState` and
   `theDeviceTableShowsInputAndOutputAtTheirOwnRates` all still pass in `test-10-green-restored.log`, and
   `AudioDeviceDiagnosticsTest`, `TrackManagerCpuColumnCaptureTest` and `ControlDeviceDiagnostics` pass in
   `test-11-family-green.log`. Old projects: no save/load path is touched (`git diff --stat` is the two files below),
   and `ControlCpuDiagnostics` fails identically with and without the fix ("no loadable instrument in this build"),
   which is this box's missing instrument plugin, not the change.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is FIXED, so this item needs no citation.
6. **Sibling commands:** no command file changed (`git diff --stat` = the product file, the test and this report), so
   no command family is affected and the `ControlCommandsSnapshot` canary is untouched.
7. **Realtime / undo:** the change is a header resize mode in a `QDialog` constructor - no allocation, lock, wait, log
   or signal added to any process, render or play path; the window is read-only and has nothing to undo.
8. **Complexity / scope:** one product statement (plus a two-line comment) and one test slot with three small helpers;
   no new function over CCN 10 (`readingLabelsFit` 4, `valueColumnHasTheFreeWidth` 2, `textMargin` 1,
   `saveScreenshotIfAsked` 2, `theReadingColumnFitsEveryLabel` 7 by QVERIFY count), no new file.
   `feature_check.py` reports `PASS complexity` / `PASS file-length` with "no new item in your files"
   (`gates-1.log`, re-run after the commit as `gates-2.log` with the report included; lizard 1.26.1 is installed at
   `~/.local/bin/lizard`, so the complexity gate really measured).
9. **Completion check:** `submit_check.py` (`submit-1.log`) prints `RESULT: PASS - submit`, EXIT=0, no FAIL; the five
   ASK items are answered above as items 1-5, and item 6 adds the sibling-command statement.

## Other findings

- The late-period table in the same window still shows its last column (`Transport`) cut by a horizontal scrollbar
  (`shots/cpu-diagnostics-after.png`, the `Tr` header): six default-width columns do not fit 560 px. That is a
  different table and a different finding, not the Reading column; not changed here.
- `ControlCpuDiagnostics` (ctest #991) fails on this box with `FAIL: no loadable instrument in this build` both with
  and without the change (`test-9-family-reverted.log`, `test-11-family-green.log`) - a build-tree/plugin condition of
  this machine, unrelated to the fix.
- `AudioDeviceDiagnosticsTest` and `TrackManagerCpuColumnCaptureTest` were "Not Run" in the first family attempt only
  because their binaries had not been built in this tree yet (`test-6-family.log`); they were built and pass in
  `test-11-family-green.log`.
