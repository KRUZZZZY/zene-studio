FIXED

# Loudness report expands the export dialog past the screen height (gui-1129, B09) - rework 2

## Verdict: REAL, and both halves are fixed on this branch

- **Size (round 1).** At the base, `src/gui/modals/ExportProjectDialog.cpp:591` shows the report on a
  word-wrapped label and `:595` calls a bare `adjustSize()`
  (`git show 34b5e30a24:src/gui/modals/ExportProjectDialog.cpp`). The label's whole height becomes
  the layout's minimum and `adjustSize()` sizes this height-for-width dialog to that minimum, so the
  dialog grows past the screen. With both product changes reverted the regression measures
  `before report 497x543 (minimum 543), after dialog 497x838, sizeHint 497x940, minimumSizeHint 497x838`
  and fails: *"the report raised the dialog's minimum height to 838 px, past the 800 px it may take"*
  (`test-9-red-base.log`, ctest EXIT=8).
- **Position (round 2, the reviewer's blocking point).** Round 1 resized the dialog but never moved
  it, so a render begun near the lower edge left the enlarged dialog hanging off the bottom. With
  only the position clamp reverted the regression measures `frame 0,256 501x772` on the 800x800
  screen and fails: *"the dialog's frame 0,256 501x772 exceeds the 800x800 screen"*
  (`test-8-red-placement.log`, ctest EXIT=8). That is the reviewer's own measurement reproduced.

## Fix, at the cause

1. **The report scrolls in its own bounded area** - `src/gui/modals/ExportProjectDialog.cpp:220-231`
   (`exportLoudnessReportArea`, label `exportLoudnessReportText`, a 1 px minimum of its own at
   `:228`), laid out where the bare label was at `:264`. A wrapped label's height can no longer
   become the dialog's minimum.
2. **The area and the dialog are sized to the room the screen has** - `:630-636`: the area is capped
   at `clamp(screen/3, 96, 320)` and the dialog is resized to its own `sizeHint()` bounded by
   `availableRoom()` (the available geometry less a 32 px title bar, `:651-656`). The explicit size
   is needed because `adjustSize()` sizes a height-for-width dialog to its *minimum* (measured in
   round 1's `probe` run).
3. **The grown dialog's frame is moved back onto the screen** - `:637-646` (commit `a3edaf1cbb`,
   "qa-fix(gui-1129): keep resized export dialog within screen"): after the resize, the frame's
   left/top are clamped into `QScreen::availableGeometry()`, with `qMax` bounds so a frame larger
   than the screen pins to the screen's left/top instead of inverting `std::clamp` (which would be
   undefined behaviour); the client is then moved by the frame's own offset
   (`move(pos() + QPoint(x - frame.left(), y - frame.top()))`). Only the dialog's own position
   changes - nothing else in the window is touched.

Result at 800x800 with the render begun at the lower edge (`test-10-green-final.log`):
`before report 497x543 (minimum 543), after dialog 497x768, sizeHint 497x805, minimumSizeHint
497x550` - the client fits, the frame is inside the available geometry (the test asserts it), the
report gets 225 px and scrolls, `Close` is visible (`logs/export-dialog-report.png`).

## Regression test

`tests/src/gui/ExportProjectDialogReportTest.cpp` drives the real repro: the dialog is shown, moved
to the screen's lower edge (`dialog.move(room.left(), room.bottom() - dialog.height())`, the sweep's
placement), the loudness report stays checked (its default), `Start` is clicked, the real
`RenderManager` renders, and the test waits on the dialog's own title - condition polling
(`QTRY_VERIFY_WITH_TIMEOUT`), no sleep and no clock. It then asserts, in this order:

1. the report did not raise the dialog's minimum height, and neither its height nor its width goes
   past what the screen has (the screen's available geometry, or what the dialog already needed
   before the report - so an 800x600 hosted-CI screen or a 1366x768 laptop is not asked to hold more
   than it can);
2. the dialog's **frame** is inside the screen after it grew from the lower edge;
3. the `Close` button is visible and inside the dialog's rect;
4. the whole report is reachable: its scroll range plus viewport reaches the label's height.

This round I moved assertion 2 *after* assertion 1. With the QA order (frame first) the base run
failed on the frame assertion and the size assertions were never reached, so the sizing contract no
longer had a RED of its own; now each contract fails on its own assertion in its own run
(`test-9` = size, `test-8` = position). `ZENE_EXPORT_REPORT_PROOF_PNG` writes the screenshot.

Determinism: inputs are the temp directory, the renderer's own report text and the offscreen screen's
geometry; no timestamp is injected because nothing asserted depends on time. The wait is a
production state change (the title), not a delay.

## Commands and exit codes (this round; logs in .../gui-1129-...r2/logs/)

| # | Command | Log | Exit |
|---|---|---|---|
| 1 | `git diff a3edaf1cbb~1 a3edaf1cbb -- src/gui/modals/ExportProjectDialog.cpp > <logs>/fix.patch` (the round-2 product hunk, 21 lines) | `revert-placement.log` | 0 |
| 2 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `build-1-green.log` | 0 |
| 3 | `cd build/tests && ZENE_EXPORT_REPORT_PROOF_PNG=<logs>/export-dialog-report.png ctest -R "^ExportProjectDialogReportTest$" --output-on-failure -V` | `test-1-green.log` | 0 |
| 4 | `git apply -R <logs>/fix.patch` | `revert-placement.log` | 0 |
| 5 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `revert-placement.log` | 0 |
| 6 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-2-red-placement.log` | 8 |
| 7 | `git apply <logs>/fix.patch` | `restore-placement.log` | 0 |
| 8 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `restore-placement.log` | 0 |
| 9 | `cd build/tests && ZENE_EXPORT_REPORT_PROOF_PNG=<logs>/export-dialog-report.png ctest -R "^ExportProjectDialogReportTest$" --output-on-failure -V` | `test-3-green-restored.log` | 0 |
| 10 | `git diff 34b5e30a24 -- src/gui/modals/ExportProjectDialog.cpp include/ExportProjectDialog.h > <logs>/fix-base.patch` (both product changes, 154 lines) | `revert-base.log` | 0 |
| 11 | `git apply -R <logs>/fix-base.patch` | `revert-base.log` | 0 |
| 12 | `cmake --build build --target ExportProjectDialogReportTest -j4` | `revert-base.log` | 0 |
| 13 | `cd build/tests && ctest -R "^ExportProjectDialogReportTest$" --output-on-failure` | `test-4-red-base.log` | 8 |
| 14 | `git apply <logs>/fix-base.patch` | `step-b.log` (`RESTORE_BASE_EXIT`) | 0 |
| 15 | `cmake --build build --target ExportProjectDialogPresetTest ExportChannelsTest ExportQualityControlsTest AccessibilityWalkTest LoudnessReportTest zene -j4` | `build-3-family.log` | 0 |
| 16 | `cd build/tests && ctest -R "^(ExportProjectDialogReportTest\|ExportProjectDialogPresetTest\|ExportChannelsTest\|ExportQualityControlsTest\|AccessibilityWalkTest\|LoudnessReportTest)$" --output-on-failure` (6/6 passed) | `test-11-family.log` | 0 |
| 17 | `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene <logs>/gui-final` (GUI harness: `PASS: shell control-surface driver (every check held)`) | `gui-harness-1.log` | 0 |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-1.log` | 0 |

## Step 4b, the decisive chain (all after the assertion reorder)

`step-a.log` records the tree state before each run (`git diff --stat` against HEAD).

| Run | Tree state | Result | Exit |
|---|---|---|---|
| `test-7-green.log` | product = HEAD (both fixes), `git diff --stat` empty | PASS, `after dialog 497x768` | 0 |
| `test-8-red-placement.log` | `git apply -R fix.patch` (`REVERT_PLACEMENT_EXIT=0`), product diff `-10` lines | FAIL: *the dialog's frame 0,256 501x772 exceeds the 800x800 screen* | 8 |
| `test-9-red-base.log` | `git apply -R fix-base.patch` (`REVERT_BASE_EXIT=0`), product diff `-77` lines | FAIL: *the report raised the dialog's minimum height to 838 px, past the 800 px it may take* | 8 |
| `test-10-green-final.log` | `git apply fix-base.patch` (`RESTORE_BASE_EXIT=0`), product diff empty | PASS, `after dialog 497x768`, PNG written | 0 |

Two intermediate logs are superseded and are *not* part of this proof: `test-5-green.log` and
`test-6-red-placement.log` were taken while the tree still had the base product reverted (a
sequencing mistake of mine, `revert-placement-2.log` shows `APPLY_REVERSE_EXIT=1` for that reason),
which is why both report the 838 px size failure. The runs above were redone from a verified clean
state.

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

`feature-check-1.log`, EXIT=0.

## GUI evidence

- GUI harness: `cd tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene
  <logs>/gui-final` - EXIT=0, `PASS: shell control-surface driver (every check held)`, three shell
  PNGs in `logs/gui-final/` (`gui-harness-1.log`).
- The changed entry point is the Export Project dialog, which the control shell cannot reach: it is
  opened by `MainWindow::exportProject()` only after a modal file chooser
  (`src/gui/MainWindow.cpp:1949-2032`) and no control command opens it. The image therefore comes
  from the regression test's own `QWidget::grab()` under the same offscreen platform - the call the
  control socket's `window.screenshot` uses (`src/gui/ControlCommandsShell.cpp:419`):
  `logs/export-dialog-report.png`, 497x768, sha256
  `f21a037b2672709ad9da058459bd83d998625b81ac2eab7a2fe5233d9300059e`. It shows the completed report
  in its bounded scroll area (scrollbar on the right), `Start` disabled, `Close` in reach above the
  100% bar, and the whole frame on the screen after the render began at the lower edge.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   Position hunk reverted: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0, ctest **EXIT=8** (frame
   0,256 501x772, `test-8-red-placement.log`). Both product changes reverted: `git apply -R
   fix-base.patch` EXIT=0, rebuild EXIT=0, ctest **EXIT=8** (minimum 838 px,
   `test-9-red-base.log`). Restored: `git apply fix-base.patch` EXIT=0, rebuild EXIT=0, ctest
   **EXIT=0** (`test-10-green-final.log`). Both RED runs are assertion failures, not build failures:
   the test uses no test seam and compiles against either product state.
2. **The test is deterministic.** No sleep, no wall clock, no timer: it waits on the dialog's own
   title, which the production code sets when the render finished (`QTRY_VERIFY_WITH_TIMEOUT`, a
   condition poll), and every assertion is geometry or file existence. Inputs are the temp
   directory, the renderer's report text and the offscreen screen's geometry. The render is the
   product's real path, already driven by `ExportProjectDialogPresetTest` in this suite.
3. **The fix is at the cause and complete.** Three parts, each addressing one way the dialog could
   leave the screen: the report no longer decides the dialog's minimum (scroll area with its own
   1 px minimum), the dialog is no longer sized past the room the screen has (capped area +
   bounded `sizeHint`), and the grown dialog is no longer left at its old top-left (frame clamped
   into `availableGeometry()`). Callers/siblings: `onRenderFinished` is the only place that fills
   `m_loudnessResultLabel` (`grep m_loudnessResultLabel` in `src/` hits its construction at
   `:211-215` and its fill at `:618`), it serves both `Mode::ExportProject` and `Mode::ExportTracks` (same
   function), and `ExportProjectDialog` is the only GUI consumer of
   `RenderManager::loudnessReportText()`. Every target that includes the changed header was built:
   `ExportProjectDialog.cpp`, `MainWindow.cpp`, `AudioFileDevice.cpp` (in the `lmmsobjs` rebuild),
   the five test binaries and `zene` (table rows 2, 15).
4. **No collateral damage.** No project data, setting, command or serialisation changed; the only
   behaviour that changed is where this dialog puts itself after a report, and only when its frame
   would otherwise be off the screen. The area is hidden until a report exists, so a dialog that
   never shows one has its old size hint and layout. `AccessibilityWalkTest`, `ExportChannelsTest`,
   `ExportQualityControlsTest` and `ExportProjectDialogPresetTest` all pass (table row 16). The
   position clamp moves only the dialog; a dialog already inside the screen is not moved (the clamp
   returns its own coordinates).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the verdict is REAL, with the base-line code and
   both reverted measurements quoted above.

Realtime/undo: no audio-thread code touched (a modal dialog's constructor and its `finished` slot on
the GUI thread), nothing allocates or locks on the render path, no undo checkpoint is added or
removed, and no control command is added (`ControlCommandsSnapshot` untouched).

Unverified: no X display in this lane (`Xvfb`, `xdotool` absent), so the screenshot is the offscreen
render and the frame arithmetic is measured with the offscreen platform's 4-pixel frame, not a real
window manager's decorations. The 800x600 case is reasoned from the measured 550 px minimum
(`test-10-green-final.log`), not executed.

## Other findings

- `Testing/` is not present in the worktree (`git status --porcelain` is empty with the test change
  staged); the only `Testing/` directory is `build/tests/Testing`, inside the ignored build tree.
- A screen shorter than the dialog's own non-report content (543 px at this font) would still clip
  it: that is the base layout's minimum, not the report, and out of this finding's scope.
- No other dialog in `src/gui` sizes itself after long text with a bare `adjustSize()` (grep), so
  there is no sibling to keep consistent.
