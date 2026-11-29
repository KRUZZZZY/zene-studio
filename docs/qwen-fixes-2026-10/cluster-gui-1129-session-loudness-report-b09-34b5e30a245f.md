FIXED

# Loudness report expands the export dialog past the screen height (gui-1129, B09)

## Verdict: REAL

The report was shown on a word-wrapped `QLabel` laid out directly in the dialog, and the dialog
was then sized with a bare `adjustSize()`:

- `src/gui/modals/ExportProjectDialog.cpp:594` at this branch's base (`git show 34b5e30a24:src/gui/modals/ExportProjectDialog.cpp`):
  `m_loudnessResultLabel->show(); ... adjustSize();` — no scroll area, no screen limit.
- A word-wrapped label's own height becomes the layout's minimum, so the dialog's *minimum* height
  grew with the report. At the base, the new regression measured `dialog 497x838, sizeHint 497x940,
  minimumSizeHint 497x838` on the offscreen 800x800 screen (`logs/test-1-red.log`): the dialog was
  38 px taller than the screen and could not shrink, which is exactly the sweep's "report extends
  below the 1600x1000 screen, bottom buttons clipped". Luna's root cause is confirmed.

## Fix (at the cause, both halves of it)

- `src/gui/modals/ExportProjectDialog.cpp:220-226`: the report label now lives in a frameless
  `QScrollArea` (`exportLoudnessReportArea`, label `exportLoudnessReportText`), hidden until a
  report arrives; `:260` puts the area where the bare label was. The label stays word-wrapped,
  top-left aligned and selectable.
- `src/gui/modals/ExportProjectDialog.cpp:620-630` (`onRenderFinished`): the report area's height is
  capped at `clamp(screen / 3, 96, 320)` (`:627`), then `adjustSize()` runs and the dialog is
  resized to `min(size, availableRoom())` (`:629-630`).
- `src/gui/modals/ExportProjectDialog.cpp:635-640` (`availableRoom`, declared at
  `include/ExportProjectDialog.h:86`, area member `:139`): the screen's available geometry less 32 px
  for the title bar and frame — the same reservation `MainWindowGeometry.cpp:44` (`kTitleRoom`) and
  `ToolWindowMemory.cpp:133` make, because a dialog sized to the whole available geometry still loses
  its lower edge by the frame.

Why both: the cap keeps the dialog from becoming a full page on a big screen, and the clamp is what
guarantees "no taller than the room the screen has" on screens where even the dialog's base content
plus a small report would not fit. Neither limit touches any other widget: the area is hidden until
a report exists, so the dialog's opening size and every other row are unchanged.

Result at 800x800 (`logs/test-3-green-verbose.log`, `logs/test-7-green-restored.log`):
`dialog 497x617, sizeHint 497x805, minimumSizeHint 497x617` — inside the screen, report scrolls,
Close button visible (`logs/export-dialog-report.png`).

## Regression test

`tests/src/gui/ExportProjectDialogReportTest.cpp` (new; registered in `tests/CMakeLists.txt:1510-1511`
and given the offscreen platform and `TIMEOUT 900` at `:4535-4537`). It drives the real repro from
the finding: the dialog is shown, the loudness report checkbox is left on (its default), `Start` is
clicked, the render runs through the dialog's own `RenderManager`, and the test waits for the
dialog's own title (`Export finished - EBU R128 loudness report`) — condition polling via
`QTRY_VERIFY_WITH_TIMEOUT`, no sleep and no clock. It then asserts (a) the dialog is no taller/wider
than the screen's available geometry, (b) the Close button is visible and inside the dialog's rect,
(c) the whole report is reachable — it scrolls in an area whose scroll range plus viewport reaches
the label's height — and (d) the `.loudness.txt` sidecar exists, so a report was really produced.
`ZENE_EXPORT_REPORT_PROOF_PNG` additionally writes the screenshot.

Determinism: the only inputs are the temp directory, the real report text the renderer produces, and
the offscreen screen's geometry; no timestamps are injected because nothing in the assertion depends
on time. The render is the product's own asynchronous render; the wait is the production title change
(a synchronisation hook), not a delay.

## Commands and exit codes (copied from this session's logs)

All from the worktree root. Logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-loudness-report-b09-34b5e30a245f.r1/logs/`.

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `cmake --build build --target cmake_check_build_system` (registers the new test target; `cmake -S . -B build` is refused by the lane guard, `configure-1.log` exit 97) | `configure-2.log` | 0 |
| 2 | `cmake --build build --target ExportProjectDialogReportTest -j4` (unfixed product) | `build-1-red.log` | 0 |
| 3 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-1-red.log` | 8 |
| 4 | `cmake --build build --target ExportProjectDialogReportTest -j4` (with the fix) | `build-2-green.log` | 0 |
| 5 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-2-green.log` | 0 |
| 6 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" -V` (the sizes quoted above) | `test-3-green-verbose.log` | 0 |
| 7 | `cmake --build build --target ExportProjectDialogPresetTest ExportChannelsTest ExportQualityControlsTest AccessibilityWalkTest LoudnessReportTest -j4` | `build-3-family.log` | 0 |
| 8 | `cd build/tests && ctest -R "^(ExportProjectDialogReportTest\|ExportProjectDialogPresetTest\|ExportChannelsTest\|ExportQualityControlsTest\|AccessibilityWalkTest\|LoudnessReportTest)$" --output-on-failure` (6/6 passed) | `test-5-family.log` | 0 |
| 9 | `git diff -- src/gui/modals/ExportProjectDialog.cpp include/ExportProjectDialog.h > <logs>/fix.patch` | `fix.patch` | 0 |
| 10 | `git apply -R <logs>/fix.patch` (product hunks reversed, tests untouched) | `revert-1.log` | 0 |
| 11 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `revert-1.log` | 0 |
| 12 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-6-red-after-revert.log` | 8 |
| 13 | `git apply <logs>/fix.patch` | `restore-1.log` | 0 |
| 14 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `restore-1.log` | 0 |
| 15 | `cd build/tests && ZENE_EXPORT_REPORT_PROOF_PNG=<logs>/export-dialog-report.png ctest -R "^ExportProjectDialogReportTest$" --output-on-failure -V` | `test-7-green-restored.log` | 0 |
| 16 | `cmake --build build --target zene -j4` | `build-4-zene.log` | 0 |
| 17 | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui` (GUI harness: `PASS: shell control-surface driver (every check held)`) | `gui-harness-1.log` | 0 |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-2.log` | see below |

Step 4b, verbatim from the logs:

- Reverted build ran the test: `FAIL! : ... 'dialog.height() <= room.height()' returned FALSE. (the
  report made the dialog 838 px tall, past the 800 px screen (dialog 497x838, sizeHint 497x940,
  minimumSizeHint 497x838))` — test EXIT=8 (`test-6-red-after-revert.log`).
- Restored build ran the test: 3 passed, 0 failed — EXIT=0 (`test-7-green-restored.log`).

## Gates

```
feature-check kads-gui-1129-session-loudness-report-b09-34b5e30a245f (base 34b5e30a2, 8 changed files)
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

`feature-check-2.log`, EXIT=0. (The first run, `feature-check-1.log` EXIT=1, failed `fork-sources`
and `all-sources-reproduce` only because the new test source was still untracked — the manifests
derive themselves from `git ls-files` — and because the report this section is in did not exist yet.
Nothing was weakened or re-anchored; both gates pass unmodified once the files are staged.)

## GUI evidence

- GUI harness: `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui`
  — EXIT=0, `PASS: shell control-surface driver (every check held)`, three shell PNGs in `logs/gui/`
  (`gui-harness-1.log`).
- The changed entry point is the Export Project dialog, which the control shell cannot reach: it is
  opened by `MainWindow::exportProject()` only after a modal file chooser
  (`src/gui/MainWindow.cpp:1953-2040`), and no control command opens it. The image therefore comes
  from the regression test's own `QWidget::grab()` under the same offscreen platform — the call the
  control socket's `window.screenshot` uses (`src/gui/ControlCommandsShell.cpp:415`):
  `logs/export-dialog-report.png`, 497x617, sha256
  `ec9c2004a8a149ca01481b2625a43ec3151827ecfb79cb7e4cb7c0b1f94045ee`. It shows the report in its
  bounded area (scrollbar on the right), `Start` disabled, `Close` in reach above the 100% bar.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Reverted: `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, ctest **EXIT=8** (838 px dialog on
   an 800 px screen, `test-6-red-after-revert.log`). Restored: `git apply logs/fix.patch` EXIT=0,
   rebuild EXIT=0, ctest **EXIT=0** (3 passed, `test-7-green-restored.log`). The reverted run is a
   *test assertion* failure, not a build failure: the test compiles against the unfixed product
   because it uses no test seam.
2. **The test is deterministic.** No sleep, no wall clock, no timer: it waits on the dialog's own
   title, which the production code sets when the render finished (`QTRY_VERIFY_WITH_TIMEOUT`, a
   condition poll), and every assertion is geometry or file existence. The inputs are the temp
   directory and the renderer's own report text. The render itself is the product's real path, the
   same one `ExportProjectDialogPresetTest` already renders through in this suite.
3. **The fix is at the cause and complete.** The cause is the label's height becoming the dialog's
   minimum height, and the unbounded `adjustSize()`; both are addressed (scroll area + cap + clamp).
   Callers/siblings checked: `onRenderFinished` is the only place that fills `m_loudnessResultLabel`
   (grep for `m_loudnessResultLabel` and `loudnessReport*` in `src/`), it serves both
   `Mode::ExportProject` and `Mode::ExportTracks` (same function, same code after the report exists),
   and `ExportProjectDialog` is the only GUI consumer of `RenderManager::loudnessReportText()`
   (`RenderManager::loudnessReportReady` has no other GUI subscriber). The dialog is constructed by
   `MainWindow::exportProject` only; the three other constructors in tests
   (`AccessibilityWalkTest`, `ExportChannelsTest`, `ExportQualityControlsTest`) pass unchanged.
4. **No collateral damage.** No project data, no setting, no command and no serialisation changed
   (GUI-only: constructor, `onRenderFinished`, one private accessor). The area is hidden until a
   report arrives, so a dialog that never shows a report has exactly its old size hint and layout —
   `AccessibilityWalkTest`, `ExportChannelsTest`, `ExportQualityControlsTest` and
   `ExportProjectDialogPresetTest` all pass (table row 8). The new height limit applies only to the
   report area; nothing else is capped.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is REAL, with the base-line code
   quoted above.

Realtime/undo: no audio-thread code touched (a modal dialog's constructor and its `finished` slot on
the GUI thread), nothing allocates or locks on the render path, no undo checkpoint is added or
removed, and no control command is added (`ControlCommandsSnapshot` untouched).

Unverified: no X display is available in this lane (`Xvfb`, `xdotool` are not installed), so the
screenshot is the offscreen render, not a window-manager capture.

## Other findings

- The offscreen platform's screen is 800x800, not the sweep's 1600x1000, so the test is *stricter*
  than the reported screen. Its numbers are in `logs/test-3-green-verbose.log`.
- A screen shorter than the dialog's own non-report content (~617 px at the offscreen font) would
  still clip the dialog: that is the base layout's minimum, not the report, and out of this finding's
  scope.
- The dialog's `Start` button and the preset row are unaffected by this change; no other dialog in
  `src/gui` sizes itself after long text with a bare `adjustSize()` (grep), so there is no sibling to
  keep consistent.
