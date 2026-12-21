FIXED

# new-p16-267: WaveShaper dialog buttons overlap and obstruct each other

## Verdict: REAL (fixed)

The finding's static reading pointed at the transposed `resize(13, 46)` / `resize(13, 29)`
calls in `plugins/WaveShaper/WaveShaperControlDialog.cpp:77,84,91,98`. Those calls are in
fact dead: `PixmapButton::setActiveGraphic` resizes to the pixmap's logical size
(`src/gui/widgets/PixmapButton.cpp:105-109`), overwriting them with the correct bitmap
sizes (46x13 for reset/smooth, 29x13 for add/subtract — the PNG dimensions measured in
`plugins/WaveShaper/*.png`). The obstruction is nevertheless real at runtime, with a
different mechanism, measured by the regression test's geometry dump (logs/test-2.log):

- reset   QRect(162,221 46x30), smooth QRect(162,237 46x30) — overlap y237-250
- addOne  QRect(131,221 29x30), subOne QRect(131,237 29x30) — overlap y237-250
- clip    LedCheckBox QRect(131,252 75x30) — bottom 281, past the 274px dialog, and it
  covers the centres of smooth and subOne (created last, so stacked on top)

The cause is the zene theme's generic push-button rule (`data/themes/zene/zene.qss:122-130`:
`padding: 5px 14px; min-height: 18px` plus a 1px border), which stretches every
`QPushButton`-derived hand-placed pixmap control to a 30px minimum height. This is the
same mechanism (and the same 30px, and stylesheet-overrides-`setFixedSize` behaviour)
documented for the effects-chain LED in cluster gui-1106. The dialogs place their buttons
16px apart (`WaveShaperControlDialog.cpp:76,83,90,97,104`), sized for the 13px bitmaps,
so the stretched rectangles stack over each other and over the Clip toggle.

## Fix

- `data/themes/zene/zene.qss` (after the gui-1106 GroupBox rule at :159-166): a scoped
  exemption for this dialog's hand-placed controls and its identical sibling:
  `lmms--gui--WaveShaperControlDialog > lmms--gui--PixmapButton`,
  `lmms--gui--WaveShaperControlDialog > lmms--gui--LedCheckBox` and
  `lmms--gui--DynProcControlDialog > lmms--gui--PixmapButton` get
  `padding: 0px; border: none; min-height: 0px`. `PixmapButton::paintEvent` draws only the
  pixmap (`PixmapButton.cpp:53-63`) and `LedCheckBox` paints its own indicator and text, so
  the removed padding/border were never painted — only the geometry changes, back to the
  coded bitmap sizes the layout's 16px spacing was designed for.
- `plugins/WaveShaper/WaveShaperControlDialog.cpp`: the four transposed `resize()` calls
  corrected to the bitmap sizes (46x13 / 29x13). Intent only (still overwritten by
  `setActiveGraphic` to the same values), but the misleading values that invited the
  static misreading are gone.
- `plugins/DynamicsProcessor/DynamicsProcessorControlDialog.cpp`: sibling of the above —
  the same copied wavegraph block (reset/smooth at y223/239, add/subtract at y223/239,
  plus three stereo-mode rows at y257/274/290), with the same transposed resizes and the
  same 30px stretch measured in the test. Same resize correction; the QSS rule above
  covers its buttons. Registered in `tests/upstream-modifications.txt` (both dialog files;
  `zene.qss` was already registered there).
- `tests/CMakeLists.txt`: `dynamicsprocessor` added as a dependency of
  `GraphWaveformEditorGuiTest` beside the existing `waveshaper` dependency (:3665), so the
  sibling slot's module is built beside the test.

No model, save-data, undo, command or audio code changed: stylesheet geometry only, plus
the no-op resize corrections. No control commands added.

## Regression test

`tests/src/gui/GraphWaveformEditorGuiTest.cpp` gains two slots (the file already drives
the real Wave Shaper dialog):

- `theControlButtonsDoNotCoverEachOther` — shows the real dialog and checks each of the
  four PixmapButtons keeps its bitmap size (46x13 / 29x13), the Clip `LedCheckBox` is
  inside the fixed 224x274 dialog, every control (buttons, clip, both knobs) is the widget
  hit at its own centre (`QWidget::childAt`), and no two control rectangles intersect.
- `theDynamicsProcessorButtonsDoNotCoverEachOther` — the same contract over the sibling
  dialog's seven buttons (46x13, 29x13, and the 78x17/78x16/78x17 stereo rows) and knobs.

Deterministic: pure geometry/`childAt` reads on a shown window; no sleeps, timers or
wall-clock waits (the only wait is the file's existing `qWaitForWindowExposed`
synchronisation hook). No new test carries a skip: a missing module fails the slot.

Screenshot (logs/waveshaper-dialog.png): captured by a temporary, since-removed
env-gated grab in the slot after clicking the smooth button's centre *through the
window* (`QTest::mouseClick` on the dialog's `windowHandle()`), so whatever is stacked on
top receives the click as a user's would. It shows the fixed dialog: RESET/SMOOTH,
+1dB/-1dB and the Clip toggle all fully inside the dialog, and the Clip LED still off —
the click at smooth's centre reached smooth, not the clip toggle stacked over it before
the fix.

## Evidence

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-267.r1/logs/` (numbered).
All builds `-j4`; ctest run from `build/tests`. `QT_QPA_PLATFORM` was not touched and
`LMMS_PLUGIN_DIR` was never set by me (the test harness sets its own).

| Step | Command | EXIT |
|---|---|---|
| RED (final test, unfixed product) | `cmake --build build --target GraphWaveformEditorGuiTest -j4` (build-3.log), then `ctest -R '^GraphWaveformEditorGuiTest$' --output-on-failure` (test-3.log) | build 0, test **8**: `Actual (button->size()): QSize(29x30) Expected: QSize(29x13)`; the exploratory dump behind it is test-2.log (all controls 30px tall, clip bottom 281 > 274) |
| GREEN | build GraphWaveformEditorGuiTest (build-5.log), then same ctest (test-5.log) | build 0, test **0** |
| 4b revert | `git diff -- data/themes/zene/zene.qss plugins/WaveShaper/WaveShaperControlDialog.cpp plugins/DynamicsProcessor/DynamicsProcessorControlDialog.cpp > logs/fix.patch` (EXIT 0) and `git apply -R logs/fix.patch` (EXIT 0), rebuild (build-7-revert.log, EXIT 0), ctest (test-7-red.log) | test **8** (fails without the product change) |
| 4b reapply | `git apply logs/fix.patch` (EXIT 0), rebuild (build-8-green.log, EXIT 0), ctest (test-8-green.log) | test **0** (passes with it) |
| Screenshot drive | rebuild with the temporary grab (build-9-shot.log, EXIT 0), then `ZENE_SCREENSHOT_DIR=<logs> ./GraphWaveformEditorGuiTest theControlButtonsDoNotCoverEachOther` from build/tests (test-9-shot.log) | **0**; PNG inspected and shows the non-overlapping dialog described above |
| Family (final tree) | `cmake --build build --target zene GraphWaveformEditorGuiTest PluginControlDialogsTest EffectRackAddTest DesignTokensTest GraphWaveformLoadTest -j4` (build-10-final.log), then `ctest -R '^(GraphWaveformEditorGuiTest\|PluginControlDialogsTest\|EffectRackAddTest\|DesignTokensTest\|GraphWaveformLoadTest)$' --output-on-failure` (test-10-family-final.log) | build 0, ctest **0**: 5/5 passed |
| Gates | `feature_check.py` (gates-1.log) | **0**: all 8 rows PASS, `RESULT: PASS` |

## Self-check

- **Fails reverted / passes restored:** yes. With only the three product files reverted
  (`git apply -R`, EXIT 0; rebuild EXIT 0) the test fails (ctest EXIT 8, test-7-red.log);
  reapplied (`git apply`, EXIT 0; rebuild EXIT 0) it passes (ctest EXIT 0, test-8-green.log).
- **Deterministic:** yes. Geometry and `childAt` assertions only; no timing, sleeps or
  races, and no injected wall-clock values needed — the seam is the shown real dialog
  under the real zene theme, synchronised by `qWaitForWindowExposed` as in the file's
  existing slots.
- **At the cause and complete:** the cause is the theme's generic `QPushButton`
  padding/min-height stretching hand-placed, bitmap-sized controls to 30px (the gui-1106
  mechanism). The fix exempts exactly the two dialogs that place this copied wavegraph
  button block 16px apart — WaveShaper (all four buttons plus its Clip LED) and its
  sibling DynamicsProcessor (all seven buttons) — and both are covered by tests above.
  The transposed `resize()` values in both dialogs are corrected to match. No other
  dialog shares this copied block (searched `resetButton` placements: only these two),
  and buttons outside these dialogs keep the theme sizing, per the gui-1106 scoping.
- **No collateral damage:** stylesheet-only geometry for two dialogs' direct children.
  `PixmapButton` and `LedCheckBox` paint their own content, so no painted pixels change;
  hit rectangles return to the sizes the code already asked for (`setActiveGraphic`
  bitmap size; the Clip toggle's own `setFixedSize`). No limits or checks were added, no
  data/save/undo/command/audio behaviour changed, so old projects load exactly as before.
  The family run (test-10-family-final.log, EXIT 0) covers the theme-adjacent tests
  (`DesignTokensTest`, `EffectRackAddTest` incl. the gui-1106 LED slot,
  `PluginControlDialogsTest`, `GraphWaveformLoadTest`).
- **Not-real verdict:** n/a — REAL, measured at runtime (30px-tall controls, pairwise
  overlaps, clip extending past the dialog bottom), not only from the static reading.
- **Audio thread / undo / commands:** nothing added runs on the audio thread; the diff
  touches no `src/core` audio, undo, transport or record code and adds no commands, so
  there is no new undo step and the ControlCommandsSnapshot canary is untouched (also
  verified: `git diff` names no command files).
- **Portability:** the product change is QSS plus two numeric `resize()` arguments — no
  Qt-6-only API, no OS-specific code. The test uses `childAt`/`findChildren`/`QTest`,
  all available in Qt 5.15; it adds no skip.

## Other findings

- The same 30px stretch applies to any other hand-placed `PixmapButton` whose coded
  spacing assumes its bitmap height. I verified only the copied wavegraph block shared by
  the WaveShaper and Dynamics Processor dialogs; a sweep of other effect dialogs for
  sub-30px button spacing under the zene theme is a worthwhile follow-up, scoped per
  dialog as in gui-1106 (not fixed here).
