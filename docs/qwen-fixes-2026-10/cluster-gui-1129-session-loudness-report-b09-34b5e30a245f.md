FIXED

# Loudness report expands the export dialog past the screen height (gui-1129, B09)

## Verdict: REAL

The report was shown on a word-wrapped `QLabel` laid out directly in the dialog, and the dialog was
then sized with a bare `adjustSize()`:

- `src/gui/modals/ExportProjectDialog.cpp:591` and `:595` at this branch's base
  (`git show 34b5e30a24:src/gui/modals/ExportProjectDialog.cpp`): `m_loudnessResultLabel->show();`
  followed by `adjustSize();` — no scroll area, no screen limit.
- A word-wrapped label's own height becomes the layout's minimum, and `adjustSize()` sizes this
  dialog to that minimum. With the report shown, the dialog's minimum was its report height: the
  new regression measured, with the product change reverted, `before report 497x543 (minimum 543),
  after dialog 497x838, sizeHint 497x923, minimumSizeHint 497x838` on the offscreen 800x800 screen
  (`logs/test-14-red-final.log`, ctest EXIT=8). The dialog was 38 px taller than the screen and could
  not shrink — the sweep's "report extends below the 1600x1000 screen, bottom buttons clipped".
  Luna's root cause is confirmed.

## Fix (at the cause, all three parts of it)

- `src/gui/modals/ExportProjectDialog.cpp:220-231`: the report label now lives in a frameless
  `QScrollArea` (`exportLoudnessReportArea`, label `exportLoudnessReportText`), hidden until a
  report arrives; `:264` puts the area where the bare label was. `:228` gives the area a 1 px
  minimum so its own minimum height cannot become the dialog's again on a screen shorter than the
  dialog's content plus a scrollbar. The label keeps its word wrap, top-left alignment and
  selectable text.
- `src/gui/modals/ExportProjectDialog.cpp:630-636` (`onRenderFinished`): the report area's height is
  capped at `clamp(screen / 3, 96, 320)` (`:631`), then the dialog is sized to its own `sizeHint()`
  bounded by the room the screen has (`:634-636`). The size is asked for explicitly because
  `adjustSize()` sizes a height-for-width dialog to its **minimum** — measured in
  `logs/test-11-probe.log`, where the same dialog answered `adjustSize()` with 550 and an explicit
  `resize(700)` with 700. Replacing `adjustSize()` with the bounded hint is what lets the report
  area take the room the screen has instead of collapsing to a scrollbar's height.
- `src/gui/modals/ExportProjectDialog.cpp:639-647` (`availableRoom`, declared at
  `include/ExportProjectDialog.h:86`, area member `:139`): the screen's available geometry less
  32 px for the title bar and frame — the same reservation `MainWindowGeometry.cpp:44`
  (`kTitleRoom`) and `ToolWindowMemory.cpp:133` make, because a dialog sized to the whole available
  geometry still loses its lower edge by the frame.

Why all three: the scroll area stops the report from deciding the dialog's minimum; the cap keeps
the dialog from becoming a full page on a big screen; the bounded hint/clamp is what guarantees "no
taller than the room the screen has" on any screen. Nothing else is touched: the area is hidden until
a report exists, so the dialog's opening size and every other row are unchanged.

Result at 800x800 (`logs/test-15-green-final.log`, `logs/test-12-green3.log`):
`before report 497x543 (minimum 543), after dialog 497x768, sizeHint 497x805, minimumSizeHint
497x550` — inside the screen, the report gets 225 px (13 lines at this font) and scrolls for the
rest, `Close` is visible. `logs/export-dialog-report.png` shows it.

## Regression test

`tests/src/gui/ExportProjectDialogReportTest.cpp` (new; registered in `tests/CMakeLists.txt:1509-1510`
and given the offscreen platform and `TIMEOUT 900` at `:4537-4539`). It drives the real repro from
the finding: the dialog is shown, the loudness report checkbox is left on (its default), `Start` is
clicked, the render runs through the dialog's own `RenderManager`, and the test waits for the
dialog's own title (`Export finished - EBU R128 loudness report`) — condition polling via
`QTRY_VERIFY_WITH_TIMEOUT`, no sleep and no clock. It then asserts (a) the report did not raise the
dialog's minimum height, and neither its height nor its width goes past the room the screen has
(the screen's available geometry, unless the dialog's own content already needed more than that
before the report — so an 800x600 hosted-CI screen or a 1366x768 laptop is not asked to hold more
than it can); (b) the Close button is visible and inside the dialog's rect; (c) the whole report is
reachable — it scrolls in an area whose scroll range plus viewport reaches the label's height; and
(d) the `.loudness.txt` sidecar exists, so a report was really produced.
`ZENE_EXPORT_REPORT_PROOF_PNG` additionally writes the screenshot.

Determinism: the only inputs are the temp directory, the report text the renderer produces, and the
offscreen screen's geometry; nothing in an assertion depends on time, so nothing needs injecting.
The wait is a production state change (the title), not a delay. The render is the product's own
asynchronous render, the same one `ExportProjectDialogPresetTest` already drives in this suite.

## Commands and exit codes (copied from this session's logs)

All from the worktree root. Logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-loudness-report-b09-34b5e30a245f.r1/logs/`.

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cmake --build build --target cmake_check_build_system` (registers the new test target; `cmake -S . -B build` is refused by the lane guard, `configure-1.log` exit 97) | `configure-2.log` | 0 |
| 2 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `build-8-green3.log` | 0 |
| 3 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" -V` | `test-12-green3.log` | 0 |
| 4 | `git diff 34b5e30a24 -- src/gui/modals/ExportProjectDialog.cpp include/ExportProjectDialog.h > <logs>/fix.patch` (the whole product change, base..worktree; 144 lines) | `revert-3.log` (`DIFF_BASE_EXIT`) | 0 |
| 5 | `git apply -R <logs>/fix.patch` (product hunks reversed, tests untouched) | `revert-3.log` (`APPLY_REVERSE_EXIT`) | 0 |
| 6 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `revert-3.log` (`BUILD_EXIT`) | 0 |
| 7 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-14-red-final.log` | 8 |
| 8 | `git apply <logs>/fix.patch` | `restore-2.log` (`APPLY_EXIT`) | 0 |
| 9 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `restore-2.log` (`BUILD_EXIT`) | 0 |
| 10 | `cd build/tests && ZENE_EXPORT_REPORT_PROOF_PNG=<logs>/export-dialog-report.png ctest -R "^ExportProjectDialogReportTest$" --output-on-failure -V` | `test-15-green-final.log` | 0 |
| 11 | `cmake --build build --target ExportProjectDialogPresetTest ExportChannelsTest ExportQualityControlsTest AccessibilityWalkTest LoudnessReportTest zene -j4` | `build-9-family-final.log` | 0 |
| 12 | `cd build/tests && ctest -R "^(ExportProjectDialogReportTest\|ExportProjectDialogPresetTest\|ExportChannelsTest\|ExportQualityControlsTest\|AccessibilityWalkTest\|LoudnessReportTest)$" --output-on-failure` (6/6 passed) | `test-16-family-final.log` | 0 |
| 13 | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui-final` (GUI harness: `PASS: shell control-surface driver (every check held)`) | `gui-harness-2.log` | 0 |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-3.log` | see below |

Step 4b, verbatim from the logs:

- Reverted build ran the test: `FAIL! : … 'dialog.minimumSizeHint().height() <= fitHeight' returned
  FALSE. (the report raised the dialog's minimum height to 838 px, past the 800 px it may take
  (dialog 497x838, sizeHint 497x923, minimumSizeHint 497x838))` — test EXIT=8
  (`test-14-red-final.log`).
- Restored build ran the test: 3 passed, 0 failed, `after dialog 497x768` — EXIT=0
  (`test-15-green-final.log`).

## Gates

```
feature-check kads-gui-1129-session-loudness-report-b09-34b5e30a245f (base 34b5e30a2, 9 changed files)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

`feature-check-3.log`, EXIT=0. (An earlier run, `feature-check-1.log` EXIT=1, failed `fork-sources`
and `all-sources-reproduce` only because the new test source was still untracked — the manifests
derive themselves from `git ls-files` — and because this report did not exist yet. Nothing was
weakened or re-anchored: both gates pass unmodified.)

## GUI evidence

- GUI harness: `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene
  <logs>/gui-final` — EXIT=0, `PASS: shell control-surface driver (every check held)`, three shell
  PNGs in `logs/gui-final/` (`gui-harness-2.log`).
- The changed entry point is the Export Project dialog, which the control shell cannot reach: it is
  opened by `MainWindow::exportProject()` only after a modal file chooser
  (`src/gui/MainWindow.cpp:1949-2032`), and no control command opens it. The image therefore comes
  from the regression test's own `QWidget::grab()` under the same offscreen platform — the call the
  control socket's `window.screenshot` uses (`src/gui/ControlCommandsShell.cpp:419`):
  `logs/export-dialog-report.png`, 498x768, sha256
  `44ac7fbb4cdd0a0e44105a8f75605920528fcf643f2befa5b779708e79ad0e17`. It shows the report in its
  bounded, scrolling area (scrollbar on the right), `Start` disabled, `Close` in reach above the
  100% bar.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, ctest **EXIT=8** (the report
   raised the dialog's minimum to 838 px past the 800 px it may take,
   `test-14-red-final.log`). Restored: `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0, ctest
   **EXIT=0** (3 passed, `after dialog 497x768`, `test-15-green-final.log`). The reverted run is a
   test-assertion failure, not a build failure: the test compiles against the unfixed product (it
   uses no test seam).
2. **The test is deterministic.** No sleep, no wall clock, no timer: it waits on the dialog's own
   title, which the production code sets when the render finished (`QTRY_VERIFY_WITH_TIMEOUT`, a
   condition poll), and every assertion is geometry or file existence. Its inputs are the temp
   directory and the renderer's own report text. The render is the product's real path, already
   driven by `ExportProjectDialogPresetTest` in this suite.
3. **The fix is at the cause and complete.** The cause is the report's height becoming the dialog's
   minimum and the unbounded `adjustSize()`; both are addressed (scroll area + a 1 px area minimum +
   a capped, screen-bounded size). Callers/siblings checked: `onRenderFinished` is the only place
   that fills `m_loudnessResultLabel` (`grep m_loudnessResultLabel` in `src/` hits only its
   construction at `:211-215` and `:614`), it serves both `Mode::ExportProject` and
   `Mode::ExportTracks` (same function, same code once a report exists), and `ExportProjectDialog` is
   the only GUI consumer of `RenderManager::loudnessReportText()`; `RenderManager::loudnessReportReady`
   has no other GUI subscriber. Every target that includes the changed header was rebuilt:
   `ExportProjectDialog.cpp`, `MainWindow.cpp`, `AudioFileDevice.cpp` (all in the `lmmsobjs`
   rebuild), the new test, `AccessibilityWalkTest`, `ExportChannelsTest`,
   `ExportProjectDialogPresetTest`, `ExportQualityControlsTest`, and `zene` (table rows 2, 11).
4. **No collateral damage.** No project data, setting, command or serialisation changed (GUI-only:
   constructor, `onRenderFinished`, one private accessor). The area is hidden until a report arrives,
   so a dialog that never shows a report has exactly its old size hint and layout —
   `AccessibilityWalkTest`, `ExportChannelsTest`, `ExportQualityControlsTest` and
   `ExportProjectDialogPresetTest` all pass (table row 12). The new limits apply only to the report
   area; nothing else is capped, and the test's bound does not demand more of a screen than the
   dialog already needed.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is REAL, with the base-line code and
   the reverted measurement quoted above.

Realtime/undo: no audio-thread code touched (a modal dialog's constructor and its `finished` slot on
the GUI thread), nothing allocates or locks on the render path, no undo checkpoint is added or
removed, and no control command is added (`ControlCommandsSnapshot` untouched).

Unverified: no X display is available in this lane (`Xvfb`, `xdotool` are not installed), so the
screenshot is the offscreen render, not a window-manager capture. The 800x600 case is reasoned from
the measured minimum (550 px with the report, `test-15-green-final.log`), not executed — the
offscreen screen here is 800x800.

## Other findings

- The offscreen platform's screen is 800x800, not the sweep's 1600x1000, so the regression is
  *stricter* than the reported screen; its numbers are in `logs/test-15-green-final.log`.
- A screen shorter than the dialog's own non-report content (543 px at this font) would still clip
  it: that is the base layout's minimum, not the report, and out of this finding's scope.
- No other dialog in `src/gui` sizes itself after long text with a bare `adjustSize()` (grep), so
  there is no sibling to keep consistent.
