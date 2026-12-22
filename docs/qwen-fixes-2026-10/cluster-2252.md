FIXED

# Cluster 2252: Render quality controls can change an active render

2252: FIXED

## Verdict and evidence (REAL)

- `src/gui/ExportQualityControls.cpp:63-65`: the Dither/Resampling combos invoke
  `export.set_dither` / `export.set_src_quality` the moment the index changes.
- `src/core/ControlCommandsExport.cpp:176` and `:243`: those handlers write the process-wide
  `ExportRenderSettings` (`src/core/ExportRenderSettings.cpp:58-61`, `:88-107`).
- `src/core/ProjectRenderer.cpp:157-161`: a render sets that same global state for its duration,
  and `:221-222` (the destructor) writes back the value it found at construction.
- `src/gui/modals/ExportProjectDialog.cpp:516` (before the fix): `onStartButtonClicked` disabled
  only the Start button, so the quality group stayed live for the whole render. A change made then
  altered the converter/dither part-way through the render, and the renderer's destructor then
  discarded the new selection. This contradicts the command's own contract
  (`ControlCommandsExport.cpp:210-211`: "a render already in flight keeps the converter it started with").

## Fix

- `include/ExportProjectDialog.h:126-128`: the dialog keeps the group as `m_qualityControls`.
- `src/gui/modals/ExportProjectDialog.cpp:234-235`: stores the group returned by `makeExportQualityControls`.
- `src/gui/modals/ExportProjectDialog.cpp:518-520`: `onStartButtonClicked` disables it right beside
  the Start button. This happens after the surround-refusal early return, so a refused Start leaves
  it enabled as before.

The group stays disabled for the rest of the dialog's life, the same as Start. The dialog never
starts a second render: it closes on finish, or it shows the loudness report with Start disabled
(`ExportProjectDialog.cpp:592`). In ExportTracks mode, each per-track `ProjectRenderer` is
created while the group is already disabled. Nothing touches the audio thread, no command was
added, and the undo behaviour of the commands is unchanged.

## Regression test

`tests/src/gui/ExportQualityControlsTest.cpp`, slot `theQualityControlsLockWhileRendering`. It
builds the real dialog with a destination in a `QTemporaryDir`, clicks the real Start button, and
records `isEnabled()` of the Dither and Resampling combos synchronously, since
`onStartButtonClicked` runs inside `click()`. It then aborts the render through `reject()`
(`ProjectRenderer::abortProcessing` joins the thread) and asserts both combos were disabled. There
are no sleeps, timers or waits.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/2252.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ExportQualityControlsTest -j4 > logs/build-red-1.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R ExportQualityControlsTest --output-on-failure > logs/test-red-1.log 2>&1` | 8 (FAIL `theQualityControlsLockWhileRendering`: `'!resamplingEnabled' returned FALSE. (the Resampling combo is still enabled while a render runs)`, ExportQualityControlsTest.cpp(150); 7 passed, 1 failed) |
| GREEN build | `cmake --build build --target zene ExportQualityControlsTest ExportProjectDialogPresetTest -j4 > logs/build-green-1.log 2>&1` | 0 |
| GREEN test | `ctest -R ExportQualityControlsTest --output-on-failure > logs/test-green-1.log 2>&1` | 0 (100% passed out of 1) |
| family | `ctest -R 'ExportQualityControls\|ExportProjectDialog' --output-on-failure > logs/test-family-1.log 2>&1` | 0 (100% passed out of 2) |
| other header users | `cmake --build build --target ExportChannelsTest AccessibilityWalkTest -j4 > logs/build-hdr-1.log 2>&1` | 0 |
| other header users | `ctest -R 'ExportChannelsTest\|AccessibilityWalkTest' --output-on-failure > logs/test-hdr-1.log 2>&1` | 0 (100% passed out of 2) |
| 4b revert | `git diff -- include/ExportProjectDialog.h src/gui/modals/ExportProjectDialog.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build --target ExportQualityControlsTest -j4 > logs/build-4b-red.log 2>&1` | 0 |
| 4b red test | `ctest -R ExportQualityControlsTest --output-on-failure > logs/test-4b-red.log 2>&1` | 8 (same FAIL line, ExportQualityControlsTest.cpp(150)) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build --target zene ExportQualityControlsTest -j4 > logs/build-4b-green.log 2>&1` | 0 |
| 4b green test | `ctest -R ExportQualityControlsTest --output-on-failure > logs/test-4b-green.log 2>&1` | 0 (100% passed out of 1) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 1. See "Gates" below |

I confirmed that the current product diff is byte-identical to `logs/fix.patch`.

## Gates

`feature_check.py` exits 1 and prints no table. Before printing it, it runs
`git -C /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/gate-baselines/tree checkout -q --detach 23cd3568d9...`
(feature_check.py:60), and this session's guard refuses that command:
`bunny-guard: '... checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2' is not allowed in a Bunny lane`
(exit 97, `logs/gates-1.log`). As the rules require, I did not work around the refusal. Gates
step: BLOCKED by the environment.

The individual gates that ran before the crash wrote their own logs in `build/feature-check/`
during this run (00:25-00:26):
- fork-sources: `PASS: every tracked source in scope is registered`
- all-sources-reproduce: `REPRODUCES`
- check-namespace: `0 errors.`
- no-tautology: `PASS`
- doc-figures: `RESULT: PASS`
- no-upstream-regression: completed, `3494 changed path(s) declared`

The complexity and file-length ratchets never ran, so they are unverified. By hand:
- The new test slot has CCN about 4 (one loop, one `if`).
- `tests/src/gui/ExportQualityControlsTest.cpp` is 263 lines.
- `src/gui/modals/ExportProjectDialog.cpp` grew from 598 to 602 lines. It was already over 500 on
  the base, so it is not a new over-length file.

## GUI evidence

The control socket cannot reach this dialog. `MainWindow::exportProject` opens a modal file chooser
before the dialog (`src/gui/MainWindow.cpp:1996`, then `epd.exec()` at `:2031`). No control command
opens the export dialog or accepts the chooser, and `window.screenshot`
(`src/gui/ControlCommandsShell.cpp:393-428`) only grabs the main or the active window. A
`window.screenshot` capture of this interaction was therefore not possible.

Instead, I captured the real dialog after the real Start click. I added one temporary `dialog.grab()`
line to the regression slot, built and ran it (`logs/build-shot-1.log` EXIT 0, `logs/test-shot-1.log`
EXIT 0), then restored the file (`cmp` EXIT 0) and rebuilt it (`logs/build-shot-2.log` EXIT 0):
`logs/export-dialog-rendering-2252.png`, 497x543, sha256
`f89a1e00946a3b6b2b5011a76cdc67705444febad3e5e722f117f3b2e7aca0b9`. It shows "Render quality",
Dither and Resampling greyed out, and Start disabled, with the render under way.

## Self-check

- The regression test FAILS with the product change reverted (4b: `git apply -R logs/fix.patch`
  EXIT 0, rebuild EXIT 0, `ctest -R ExportQualityControlsTest` EXIT 8) and PASSES with it restored
  (`git apply logs/fix.patch` EXIT 0, rebuild EXIT 0, ctest EXIT 0).
- Deterministic: no wall-clock timing, sleeps or races. The seam is that `QAbstractButton::click()`
  runs `onStartButtonClicked` synchronously, so the combos' enabled state is read before any event
  loop or render-thread signal can run. The render is then stopped through `reject()`, and
  `ProjectRenderer::abortProcessing` sets `m_abort` and `wait()`s for the thread
  (`ProjectRenderer.cpp:393-397`) before anything is asserted. The test ran 1.57 s red and 0.85 s
  green.
- ALREADY-FIXED / FALSE-POSITIVE: not applicable. The verdict is FIXED (REAL; evidence above).
- The fix is at the cause. Neither the dialog's widgets nor the commands guarded against a change
  during the render. The GUI entry point that produces the change is now closed for the render's
  duration.
- Siblings: both combos (Dither and Resampling) come from the same `choiceBox`, and disabling the
  group covers both. `makeExportQualityControls` has exactly one caller
  (`ExportProjectDialog.cpp:234`). The render-preset picker sets rate/depth/format/channels, never
  dither or SRC quality, and the active render's `OutputSettings` are copied at Start
  (`RenderManager` member), so the picker cannot change an active render's quality. The control
  socket path is covered under Other findings.
- Every target that includes `include/ExportProjectDialog.h` was rebuilt and its test run: zene,
  ExportQualityControlsTest, ExportProjectDialogPresetTest, ExportChannelsTest and
  AccessibilityWalkTest, all EXIT 0.
- Collateral: no saved data or project format is touched. Before Start the dialog behaves exactly
  as before, and so does a refused Start (surround refusal). No realtime code, command or undo
  path changed.
- The GUI test clicks the real Start button (`start->click()`).
- Gates: BLOCKED by the environment guard (see Gates). The six gates that ran all passed. The
  complexity and file-length ratchets were not run.
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 2252`
  gave EXIT 1 (`logs/submit-check-1.log`). Its only FAIL is "gates (feature_check.py)", which is the
  guard refusal above. The other items are PASS: commits on the branch, working tree clean, report
  present, tests added or changed.

Delegation: Sonnet wrote the regression test and ran the RED build/test. Haiku ran the GREEN
build, the test family and the step-4b revert/reapply proof, and a second Haiku looked for the
proof schema and the submit-check rules (no schema file found). DeepSeek built and ran the other
header consumers and captured the dialog screenshot. Its sandbox could not write the log folder or
run the gates, so I copied its logs over and ran the gates myself. I wrote the product fix
(5 lines) and the registrations myself.

## Other findings

- `export.set_src_quality` / `export.set_dither` over the control socket can still change the
  process-wide selection while a render is in flight. The render then changes converter part-way
  through, and `ProjectRenderer::~ProjectRenderer` (`ProjectRenderer.cpp:221-222`) discards the
  change. That contradicts the command description (`ControlCommandsExport.cpp:205-211`). Fixing
  it needs a design decision: either refuse the commands with Busy during a render, or keep the
  active render's settings separate from the next-render selection (the resampler reads the
  global at `AudioResampler.cpp:647`). This GUI fix does not cover it: NEEDS-CONTEXT for that path.
- `feature_check.py:60` cannot run inside a guarded lane, because the guard refuses its baseline
  checkout.
