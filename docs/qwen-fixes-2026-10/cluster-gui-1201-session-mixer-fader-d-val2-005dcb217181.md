FIXED

gui-1201-session-mixer-fader-d-val2-005dcb217181: FIXED

D-VAL2, master fader: the tooltip says the gain in dB and the right-click menu said the same gain as a
percentage. REAL, fixed at the cause: the fader's menu now writes the level through the same dB formatter
its tooltip, drag readout, ticks and edit dialog use.

## Evidence

The finding's own repro, read off this tree before any change (`test-1-red.log`):

    FAIL!  : theMasterFadersMenuWritesTheGainInTheUnitItsTooltipUses() 'labels.contains("Reset (0.00 dB)")'
             returned FALSE. (Reset (100%) |  | Copy value (50.1187%) | Paste value |  | Connect to controller...)
    FAIL!  : aFaderWhoseModelIsInDbWritesDbInItsMenuToo() 'labels.contains("Reset (-6.00 dB)")'
             returned FALSE. (Reset (-600%) |  | Copy value (-600%) | ...)

- `src/gui/widgets/Fader.cpp:556` (`modelValueChanged`) sets the tooltip to
  `getModelValueAsDbString()` -> `tr("Volume: %1 dB")` (`:559-562`); the accessible reading (`:566`) and the
  drag readout (`:544`) print the same dB text.
- `src/gui/widgets/Fader.cpp:98` (constructor) set `setHintText(tr("Volume:"), "%")` with
  `m_conversionFactor = 100.0` (`:100`), and `src/gui/AutomatableModelView.cpp:57-95` (`addDefaultActions`)
  wrote `&Reset (%1%2)` / `&Copy value (%1%2)` / `&Paste value (%1%2)` as `model value * m_conversionFactor`
  followed by `m_unit`: "Reset (100%)" over a fader whose tooltip says "0.00 dB".
- The mixer, the fader's ticks, its double-click dialog and its screen-reader text all use dB
  (`src/gui/MixerView.cpp` feeds, `Fader::adjustByDialog`, `Fader::accessibleValueText`), so the menu was the
  odd surface out.

## Fix

The fader answers its right-click menu in dB, the unit every other surface of it uses:

- `include/AutomatableModelView.h:83-92`: one protected virtual `menuValueNumber(float)` documented as "the
  number a right-click menu writes", so a control whose value is shown in another form can override it.
- `src/gui/AutomatableModelView.cpp:57-62`: the default implementation is
  `QStringLiteral("%1").arg(value)` - the exact text `QString::arg(float)` wrote at the three call sites
  (`:72`, `:79`, `:87`), so every other control's labels are byte-identical.
- `src/gui/widgets/Fader.cpp:582-593` (`dbTextFor`) is the dB number the tooltip already used (`dbValueText`
  is now `dbTextFor(model()->value())`, `:579`), and `:595-601` (`menuValueNumber`) answers it for the menu,
  taking the menu's own scale (`value / m_conversionFactor`) so the clipboard entry stays symmetric with
  `copyToClipboard`/`pasteFromClipboard`.
- `src/gui/widgets/Fader.cpp:98`: the hint unit is `" dB"`. Faders that set their own unit (EqFader dBFS/dBv,
  CrossoverEQ, Compressor, Delay: `plugins/*/*ControlDialog.cpp`) are unchanged; only the mixer/VCA faders,
  which display dB, take the default.
- `tests/upstream-modifications.txt`: four ledger rows (one per inherited file touched).

Not touched: no control command, no undo path, no audio-thread code, no save format. The menu labels are not
persisted, so old projects load exactly as before.

## Test matrix

| path | test | covers |
|---|---|---|
| normal, mixer master fader (linear amplitude model) | `MixerStripFeaturesTest::theMasterFadersMenuWritesTheGainInTheUnitItsTooltipUses` (`tests/src/gui/MixerStripFeaturesTest.cpp:495`) | Reset (init value = unity -> "0.00 dB"), Copy (current -6.00 dB), tooltip carries the same number, no `%` in any label |
| normal, dB model (the EqFader / CrossoverEQ shape) | `MixerStripFeaturesTest::aFaderWhoseModelIsInDbWritesDbInItsMenuToo` (`:536`) | the other branch of `dbTextFor` (`modelIsLinear() == false`) |
| clipboard / reconfiguration | first test, after triggering the menu's own Copy entry (`:518-524`) | Paste label reads the gain the clipboard holds, same dB number, same scale |
| exhaustion | first test, `setValue(0.f)` (`:529-531`) | `value <= 0` -> "-inf dB" in the menu, no NaN or stray unit |
| the finding's repro (unity) | first test, `setValue(1.f)` (`:526-528`) | the exact "0.00 dB versus 100%" pair |
| audio thread | none | `addDefaultActions`/`contextMenuEvent` run on the GUI thread only; the diff adds no audio-path code |
| supported platforms | none needed | `QStringLiteral("%1").arg(float)` and `.arg(float, field, 'f', 2)` exist in Qt 5.15 and Qt 6; no Qt-6-only API, no POSIX-only path |

## Commands and exit codes

LOG=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-mixer-fader-d-val2-005dcb217181.r1/logs

| what | command | exit |
|---|---|---|
| RED build | `cmake --build build --target MixerStripFeaturesTest -j4 > $LOG/build-1-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ./MixerStripFeaturesTest theMasterFadersMenuWritesTheGainInTheUnitItsTooltipUses aFaderWhoseModelIsInDbWritesDbInItsMenuToo > $LOG/test-1-red.log 2>&1` | 2 |
| GREEN build (header changed: `zene` + test) | `cmake --build build --target zene MixerStripFeaturesTest -j4 > $LOG/build-2-green.log 2>&1` | 0 |
| GREEN run | same two cases `> $LOG/test-2-green.log 2>&1` | 0 |
| test extended (unity/silence/clipboard) | `cmake --build build --target MixerStripFeaturesTest -j4 > $LOG/build-3-green.log 2>&1`; same two cases `> $LOG/test-3-green.log 2>&1` | 0 / 0 |
| whole binary, first try | `./MixerStripFeaturesTest > $LOG/test-4-whole-binary.log 2>&1` | 1 |
| order dependency fixed in the test | `cmake --build ... > $LOG/build-4-green.log 2>&1`; `./MixerStripFeaturesTest > $LOG/test-5-whole-binary.log 2>&1` | 0 / 0 (11 passed) |
| family build, first try | `cmake --build build --target ... KnobAccessibleTargetSizingTest ... -j4 > $LOG/build-5-family.log 2>&1` | 2 (`No rule to make target 'KnobAccessibleTargetSizingTest'`) |
| family, first try | `ctest -R '<the eight>' --output-on-failure > $LOG/test-6-family.log 2>&1` | 8 |
| family build with the instrument fixture | `cmake --build build --target MixerSendsOnFadersTest MixerModesTest MixerMeteringTest PluginControlDialogsTest tripleoscillator -j4 > $LOG/build-6-family-missing.log 2>&1` | 0 |
| family, green | `cd build/tests && ctest -R '^(MixerStripFeaturesTest\|AutomationModeMenuTest\|MidiControllerMenuTest\|KnobKeyboardTest\|MixerModesTest\|MixerMeteringTest\|MixerSendsOnFadersTest\|PluginControlDialogsTest)$' --output-on-failure > $LOG/test-7-family.log 2>&1` | 0 (8/8) |
| 4b write patch | `git diff -- src/gui/AutomatableModelView.cpp include/AutomatableModelView.h include/Fader.h src/gui/widgets/Fader.cpp > $LOG/fix.patch` | 0 |
| 4b revert | `git apply -R $LOG/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target MixerStripFeaturesTest -j4 > $LOG/build-7-red-reverted.log 2>&1` | 0 |
| 4b RED run | same two cases `> $LOG/test-8-red-reverted.log 2>&1` | 2 (both fail: "Reset (100%)", "Reset (-600%)") |
| 4b restore | `git apply $LOG/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target zene MixerStripFeaturesTest -j4 > $LOG/build-8-green-restored.log 2>&1` | 0 |
| 4b GREEN run | same two cases `> $LOG/test-9-green-restored.log 2>&1` | 0 (4 passed) |
| gates | `FEATURE_CHECK_LOG_DIR=$LOG/feature-check-dry python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-1-dry.log 2>&1` | 0 (`RESULT: PASS`, all eight rows PASS) |
| gates, final tree | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $LOG/gates-3-final-headed.log 2>&1` | 0 (`RESULT: PASS`, seven changed files) |
| GUI, the fader's own menu rendered | `cd build/tests && MIXER_MENU_PROOF_PNG=$LOG/gui/master-fader-menu.png ./MixerStripFeaturesTest theMasterFadersMenuWritesTheGainInTheUnitItsTooltipUses > $LOG/test-10-menu-proof.log 2>&1` | 0 |
| GUI harness, real binary over the control socket | `cd tests && QT_QPA_PLATFORM=offscreen python3 $LOG/gui-drive.py ../build/zene $LOG/gui > $LOG/gui-drive-5.log 2>&1` | 0 |
| family, final | same `ctest -R` family `> $LOG/test-13-family-final-2.log 2>&1` | 0 (8/8) |

Running the family once more immediately before it (`test-11-family-final.log`) failed one *pre-existing*
case, `theStripMenuSetsThatStripsMeterMode` ("VU -0.1" where "VU 0.0" is expected); that same binary passed
it 2 of 3 standalone runs (`test-12-metercase-1.log` 0, `-2.log` 1, `-3.log` 0) and it is a documented load
flake (see Other findings). My two cases passed in every run, green and red-as-expected.

Artifacts, seen this session:

- `$LOG/gui/master-fader-menu.png` (sha256 `00afb33ce3d42f2e3a6465de33aec81d72df00140f72d3ab6b446bc8be78ae82`):
  the master fader's own right-click menu after the fix - "Reset (0.00 dB)", "Copy value (-6.00 dB)",
  "Paste value", "Connect to controller...". No percentage anywhere.
- `$LOG/gui/master-fader-gain.png` (sha256 `729165f0da9b4c3ce421abc36934860e738d8a77652e3ab6c288d9828a86e842`):
  the REAL `zene` binary, MIX view, the master fader driven through `mixer.set_volume` to 0.501187
  (`mixer.get_state` returns `0.5011870265007019`, i.e. -6.00 dB) - the state a user hovers and right-clicks.
  The control surface has no pointer-injection command (`window.*` offers screenshot/focus_panel/set_view and
  no right-click), so a popup menu cannot be captured through the socket; the menu render above comes from
  the widget's own menu path, not from a mock.

## Test matrix notes on the RED/GREEN cycle

One thing the first whole-binary run taught me, and the test now handles: the preceding D-VAL1 case leaves the
meter line in the master fader's tooltip and leaves the value it set. The test therefore asserts the fader's
own reading (`accessibleValueText()`) and that the tooltip *carries* it, instead of the tooltip's whole text,
and it drives unity and silence explicitly. Nothing in the test depends on time, threads or sleeps: it sets
model values and reads the menu the widget builds.

## Self-check

1. *The regression test FAILS with your product change reverted and PASSES with it (exit codes).* Reverted
   (`git apply -R $LOG/fix.patch` EXIT 0, `build-7-red-reverted.log` EXIT 0): `test-8-red-reverted.log`
   EXIT 2, both cases fail on the percentage labels. Restored (`git apply $LOG/fix.patch` EXIT 0,
   `build-8-green-restored.log` EXIT 0): `test-9-green-restored.log` EXIT 0, 4 passed. The same pair of
   cases also failed before any product change (`test-1-red.log` EXIT 2) and passed after it
   (`test-2-green.log`, EXIT 0).
2. *The test is deterministic: no wall-clock timing, sleeps or races.* It injects the values it needs
   (`m_volumeModel.setValue(10^(-6/20))`, `1.f`, `0.f`; `FloatModel gain(-6.f, ...)` for the dB-model fader),
   sets the clipboard by triggering the menu's own Copy entry, and reads the labels of the menu
   `addDefaultActions` builds. No timer, no `QTest::qWait`, no thread. The only event-loop touch is the
   existing `saveMenuProof` helper when `MIXER_MENU_PROOF_PNG` is set; it feeds no assertion.
3. *The fix is at the cause and complete: every caller and sibling checked.* One hook in the shared menu
   builder covers all three value labels (Reset, Copy, Paste); the fader's number now comes from the same
   formatter as its tooltip and accessible text; the dB-model sibling (EqFader, CrossoverEQ, Compressor,
   Delay) is covered by the second case and keeps its own unit ("dBFS"/"dBv"); every other control that
   calls `addDefaultActions` (Knob/FloatModelEditorBase, AutomatableSlider, AutomatableButton, ComboBox,
   LcdSpinBox, LcdFloatSpinBox, MixerChannelLcdSpinBox, TempoSyncKnob, PianoView) gets the previous text
   unchanged from the default implementation - `AutomationModeMenuTest`, `MidiControllerMenuTest` and
   `PluginControlDialogsTest` pass in the family run (`test-13-family-final-2.log`, exit 0).
4. *No collateral damage.* No model value, range, default or save format changes; menu labels are not
   persisted, so old projects load and render as before. The change is visible only in a fader's right-click
   menu, whose unit is now the dB its other surfaces print. The tooltip, the drag readout, the clipboard
   numbers and the paste conversion are untouched (`copyToClipboard` still writes
   `value * m_conversionFactor`; the label only renders that number as dB).
5. *Verdict evidence (REAL).* `src/gui/widgets/Fader.cpp:98` and `:100` (percent unit, factor 100) with
   `src/gui/AutomatableModelView.cpp:57-95` (labels = value x factor + unit) against
   `src/gui/widgets/Fader.cpp:556-566` (tooltip and accessible text in dB): the same gain, two units, as the
   finding says; reproduced in `test-1-red.log` before the change.

## Other findings

- Pre-existing load flake, not mine and not fixed here: `MixerStripFeaturesTest::theStripMenuSetsThatStripsMeterMode`
  fails intermittently with "VU -0.1" where "VU 0.0" is expected (`test-11-family-final.log`; 2 of 3
  standalone runs pass on the same binary, `test-12-metercase-1..3.log`). Already recorded as a load flake in
  `docs/qwen-fixes-2026-10/cluster-gui-1030-tab-mixer-density-expanded.md:186-189`.
- The configured build tree had never built an instrument plugin module, so `AutomationModeMenuTest`'s two
  instrument cases failed with "no instrument to drive (LMMS_TEST_PLUGIN_DIR)" (`test-6-family.log`) until
  `cmake --build build --target tripleoscillator` (`build-6-family-missing.log`, exit 0). Same prerequisite
  as `docs/qwen-fixes-2026-10/cluster-review-427cc1f30.md:41-48`. Worth stating in the lane's start note.
- `tests/CMakeLists.txt` has no `KnobAccessibleTargetSizingTest` target although an earlier lane's recipe
  names it; a `--target` list containing it aborts the whole build (`build-5-family.log`, exit 2).
- The control surface has no pointer-injection command, so any fix whose evidence is a popup menu has to
  render that menu from the widget (as `MIXER_MENU_PROOF_PNG` does here) instead of from `window.screenshot`.
