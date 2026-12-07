FIXED

# gui-1201-menu-window-track-manager-t16-005dcb217181 - the Track Manager's CPU (%) column reads raw float digits

## Verdict: REAL, fixed at the cause

The finding is right about the mechanism and about the line. Window > Track Manager... builds
`CommandLists::trackManager()` (`src/gui/WorkspaceMenus.cpp:134`), whose last column is `cpu_percent`
(`src/gui/CommandListsCustom.cpp:49-51`). The reply's figure is a measured float widened to a double:
`entry.insert("cpu_percent", static_cast<double>(channel->dspLoad()))`
(`src/core/ControlCommandsTrackLooks.cpp:113`; `dspLoad()` returns the `std::atomic<float> m_dspLoad`,
`include/Mixer.h:318-319`), so the double carries the float's whole tail (`0.1151963472366333` is exactly what
`static_cast<double>(0.115196347f)` prints). `CommandListDialog::fill` then showed every cell through one generic
reading, `valueText(...)` (`src/gui/CommandListDialog.cpp:229` as found; the same statement is line 236 now), which
for a number is `numberText` (`src/gui/CommandMetadata.cpp:259-265`) and for a non-whole value is
`QString::number(number, 'g', QLocale::FloatingPointShortest)` - the shortest text that round-trips. That law is
correct where it is used for input (a form field must not change on its way to a command) and wrong for a measured
percentage in a column, which is why the column had no display formatter of its own.

The same defect sat one click away in the same window: the Track Manager's "Channel Load" button shows
`mixer.cpu_load`'s reply through `resultSummary`, and `summaryValue` (`src/gui/CommandMetadata.cpp:516-520`) appended
the key's unit to the same round-trip digits, so the Results log said `engine_percent: 0.1151963472366333 %`.

## Fix

- `QString percentText(double)` - new, declared in `include/CommandMetadata.h:100-103` and defined in
  `src/gui/CommandMetadata.cpp:493-499`: `QString::number(percent == 0.0 ? 0.0 : percent, 'f', 1)`. One decimal
  place, never an exponent, a whole percentage keeps its decimal (`1.0`, not `1`) so a column lines up, and `-0.0`
  reads `0.0`. This is the law the app's other percentage readout already uses
  (`src/gui/shell/CpuDiagnosticsDialog.cpp:68-71`: `"%1%"` at `0, 'f', 1`), so the two CPU readouts agree.
- `src/gui/CommandListDialog.cpp:57-69`: `cellText` became column-aware. `columnReading(column, value)` formats a
  numeric value as a percentage exactly when the column's unit is `%` - the same `fieldUnit(key)` the summary line
  and the field labels already use, so "CPU (%)" stays in the title and the cell holds the number - and everything
  else keeps `valueText`'s reading. It is used by the cells (`:236`), the "are you sure" row name (`:79`) and the
  summary line (`:210`), so one rule covers the whole dialog.
- `src/gui/CommandMetadata.cpp:516-520`: a numeric reply field whose unit is `%` reads through `percentText` in the
  "Label: value" lines too, which is the string the Results log and the palette show.

Siblings checked, and deliberately unchanged: `valueText`/`numberText` (a form field, a default and a script value
keep their exact round-trip reading - `tests/src/gui/CommandFormTest.cpp:315-318` still passes untouched);
`CommandFormFields.cpp` (form editors and tips, input, not display); `commandUndoWarning`, `fieldLabel`,
`fieldUnit` and `fieldRange` (no percentages rendered); the reply JSON itself is not reformatted - `cpu_percent`
still answers `track.overview` at full precision for scripts and `mixer.cpu_load` is untouched
(`tests/control-cpu-diagnostics.py` and `tests/src/core/TrackSynthesisLoadTest.cpp` compare the doubles, not text).
No command was added or changed, no undo step touched, nothing on the audio thread (all of this runs in the GUI
thread when a list or a reply is drawn). No saved data or file format is involved, so old projects load exactly as
before.

## Tests

Regression test (product behaviour, no real interface, deterministic - a fixed reply and fixed numbers, no clock):
`tests/src/gui/CommandFormTest.cpp`, three slots over the fake list `formtest.list`, whose rows now carry a measured
load (`0.1151963472366333`, the finding's own value), a whole percentage, a count and a plain number:

- `theTrackManagersCpuColumnReadsAsAPercentage` - renders the **product's own** Track Manager columns
  (`CommandLists::trackManager()`) over that reply: the CPU cell reads `0.1` and `1.0`, and the `devices` count
  still reads `3` (not `3.0`).
- `aPercentageReadsAtOneDecimalPlace` - the reply's line: `Engine (%): 0.1 %`, `1.0 %`, `42.5 %`, and `0.0 %` for
  `-0.0`.
- `aListSummaryAndAPlainColumnKeepTheirOwnReading` - the line above the list ends `Engine (%): 0.1`, while a column
  that is not a percentage keeps `0.123456789` exactly.

GUI capture harness (new target, `tests/src/gui/TrackManagerCpuColumnCaptureTest.cpp`, registered in
`tests/CMakeLists.txt` and `tests/all-sources.txt`): runs the REAL `GuiApplication`, adds two tracks, installs the
product's Window menu with the product's own installer (`installWorkspaceMenus`), finds the `Track Manager...` entry
by its text and its `controlCommand` (`track.overview`) and **triggers that action** - not the list command, not a
handler - then asserts every cell of the `CPU (%)` column reads `^\d+\.\d$` and renders the dialog with the product's
`window.screenshot` command in its `window: "active"` form. The log prints each cell beside the reply's raw double.
It is red without the fix as well (`test-8-red2-capture.log`: `row 0's CPU cell reads "0.1388562172651291"`).

Test matrix: normal path (two tracks listed, CPU column reads a percentage); failure path (a reply figure that is
not a percentage keeps its exact reading, and a list with no rows still draws); exhaustion (no rows - the fake's
empty case is not exercised because the column law needs a value; the dialog's empty-list path is untouched and
`theListDialogMapsARowOntoAnotherCommand` still covers the selection/action paths); reconfiguration (the column set
comes from the spec, so a spec without a `%` column is the plain reading - asserted by the `ratio` column);
audio-thread constraints (nothing added there: the change is in two GUI translation units called from paint/fill and
from reply formatting); supported platforms (Qt 5.15 and Qt 6: `QString::number(double, char, int)` and
`fieldUnit`, no Qt-6-only API; MSVC: no new headers, `LMMS_EXPORT` kept on the declaration).

## Evidence

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-menu-window-track-manager-t16-005dcb217181.r1/logs/`.

| Step | Command | Exit | Result |
| --- | --- | --- | --- |
| baseline (before any test edit) | `cmake --build build --target CommandFormTest -j4` (`build-1-baseline.log`), then `cd build/tests && ctest -R CommandFormTest --output-on-failure` (`test-1-baseline.log`) | 0, 0 | the file passes untouched |
| RED round 1 - the fix reverted | `git diff -- include/CommandMetadata.h src/gui/CommandListDialog.cpp src/gui/CommandMetadata.cpp > <logs>/fix.patch` (`red-1-apply.log`, DIFF_EXIT=0), `git apply -R <logs>/fix.patch` (REVERT_EXIT=0), `cmake --build build --target CommandFormTest TrackManagerCpuColumnCaptureTest -j4` (`build-5-red.log`, BUILD_EXIT=0), `cd build/tests && ctest -R CommandFormTest --output-on-failure` (`test-5-red.log`) | 8 | `Totals: 35 passed, 2 failed`; `Actual: "0.1151963472366333"`, `Expected: "0.1"`; `Actual: "Engine (%): 0.1151963472366333 %"`. The third slot passed trivially, because it asked `contains("Engine (%): 0.1")` and the long digits contain that prefix - a weak assertion, strengthened to `endsWith` before it was trusted. |
| RED round 2 - the final test, fix still reverted | `cmake --build build --target CommandFormTest TrackManagerCpuColumnCaptureTest -j4` (`build-6-red2.log`, BUILD_EXIT=0), `cd build/tests && ctest -R CommandFormTest --output-on-failure` (`test-7-red2.log`) | 8 | `Totals: 34 passed, 3 failed`: the CPU cell, the reply line, and `2 item(s)   Engine (%): 0.1151963472366333` vs `endsWith("Engine (%): 0.1")` |
| RED - the capture harness, fix reverted | `QWEN_CAPTURE_DIR=<logs>/shots-red ./TrackManagerCpuColumnCaptureTest` from `build/tests` (`test-8-red2-capture.log`) | 1 | `FAIL! ... (row 0's CPU cell reads "0.1388562172651291")` |
| GREEN - the fix re-applied | `git apply <logs>/fix.patch` (`green-1-apply.log`, APPLY_EXIT=0), `cmake --build build --target zene CommandFormTest TrackManagerCpuColumnCaptureTest -j4` (`build-7-green.log`, BUILD_EXIT=0), `cd build/tests && ctest -R CommandFormTest --output-on-failure` (`test-9-green.log`) | 0 | `100% tests passed out of 1` |
| GREEN - the capture harness | `QWEN_CAPTURE_DIR=<logs>/shots ./TrackManagerCpuColumnCaptureTest` from `build/tests` (`test-10-green-capture.log`) | 0 | `CPU (%) cells: "0.1" <- 0.09143240749835968; "0.1" <- 0.09143240749835968`; `captured with window.screenshot window=active -> .../shots/track-manager-cpu-column.png`; `Totals: 3 passed, 0 failed` |
| family regression | `cmake --build build --target CommandPaletteTest ControllerMappingEditorTest DevicePanelTest MasteringChoicesGuiTest MasteringReleaseGuiTest InstrumentSetupUiTest GrooveMenuTest -j4` (`build-8-family.log`, BUILD_EXIT=0), then `cd build/tests && ctest -R '^(CommandFormTest\|CommandPaletteTest\|TrackManagerCpuColumnCaptureTest\|ControllerMappingEditorTest\|DevicePanelTest\|MasteringChoicesGuiTest\|MasteringReleaseGuiTest\|InstrumentSetupUiTest\|GrooveMenuTest)$' --output-on-failure` (`test-11-family.log`) | 0 | `100% tests passed out of 9` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (`gates-2.log`) | 0 | 8/8 PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in your files"), file-length ("no new item in your files") |

`gates-1.log` (EXIT 1) is the honest first run: `fork-sources` and `all-sources-reproduce` failed because the new
capture test was still untracked and `all-sources.txt` derives from `git ls-files`, so my manifest line was "an entry
the recipe does not derive". The file was staged and the gates were re-run unchanged (`gates-2.log`, EXIT 0). No gate,
manifest or baseline was edited to get there.

The capture: `logs/shots/track-manager-cpu-column.png`, 26495 bytes,
`sha256 848ec7a6f83c1a26366d8aaa23e43cf7ee41ace96adeecf694e180e2baae0335` - the real Track Manager dialog the Window
menu opened, header row ending `CPU (%)`, both rows reading `0.1`.

Files committed: `include/CommandMetadata.h`, `src/gui/CommandMetadata.cpp`, `src/gui/CommandListDialog.cpp`,
`tests/src/gui/CommandFormTest.cpp`, `tests/src/gui/TrackManagerCpuColumnCaptureTest.cpp`, `tests/CMakeLists.txt`,
`tests/all-sources.txt`, this report. All three product files are fork-NEW sources already listed in
`tests/fork-sources.txt`, so `tests/upstream-modifications.txt` needs no entry (the `no-upstream-regression` gate
passes).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** RED `test-7-red2.log`, exit
  **8** (3 slots failed; `"0.1151963472366333"` vs `"0.1"`); GREEN `test-9-green.log`, exit **0**. The capture
  harness is red the same way (`test-8-red2-capture.log`, exit 1) and green (`test-10-green-capture.log`, exit 0).
- **The test is deterministic.** No clock, timer, sleep or race: the list comes from the fake `formtest.list` reply
  (fixed literals `0.1151963472366333`, `1.0`, `0.123456789`, `3`), and the assertion is the exact cell text. The
  capture harness triggers the menu action synchronously and asserts a shape (`^\d+\.\d$`), and its raw values are
  only printed, never asserted, so a machine-dependent load cannot flake it.
- **The fix is at the cause and complete.** The cause was the list renderer having no percentage display formatter:
  `CommandListDialog::fill` now reads every cell through `columnReading`, which is also what the row name and the
  summary line use, and `summaryValue` - the other place a reply's figure becomes text - uses the same
  `percentText`. The wider type checked: the reply's `cpu_percent` is a `float`-derived `double`, and the JSON is
  untouched, so `track.overview`'s precision (and `mixer.cpu_load`'s) is unchanged for scripts; only what the
  interface prints changes.
- **No collateral damage.** `valueText`/`numberText` are untouched, so form fields, defaults and script arguments
  keep their exact reading (`CommandFormTest`'s existing number slots still pass, and the new `ratio` column asserts
  `0.123456789`). No file format, save journal, undo step or command id changed; the family run of 9 GUI tests passes.
  No limit or check was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed - this was REAL, and the code above shows both the cause and the fix.

## Other findings

- `CommandListDialog` shows a reply's nested `devices` object as compact JSON in a cell when a column names an
  object (not the Track Manager's `devices`, which is a count); out of scope here, unchanged.
- `src/gui/shell/CpuDiagnosticsDialog.cpp:68` keeps its own `percentText` helper instead of the new shared one.
  Same digits, and refactoring it is outside this finding's scope, so it was left alone.
