FIXED

# Cluster new-p23-123-port: MIDI output channel selector stayed enabled when MIDI output was disabled

## Verdict: REAL

In the instrument window's MIDI tab (`InstrumentMidiIOView`), every field in a group is gated by
that group's LED - except the output CHAN selector:

- Input group (the pattern): `m_inputChannelSpinBox->setEnabled(false)` at construction
  (`src/gui/instrument/InstrumentMidiIOView.cpp:62`) and
  `ledButton toggled -> m_inputChannelSpinBox setEnabled` (`:74-75`); the fixed input velocity
  field does the same (`:70`, `:76-77`).
- Output group, siblings: fixed output velocity, program and fixed output note each start
  disabled (`:101`, `:108`, `:116`) and each is connected to the output LED's `toggled`
  (`:122-127`). Their models are bound in `modelChanged()` at `:173-177`.
- Output CHAN (the bug, pre-fix): `m_outputChannelSpinBox` was created at `:88` and labelled
  "CHAN" with **no** `setEnabled(false)` and **no** LED connection anywhere in the file, so it
  stayed enabled (and editable) while ENABLE MIDI OUTPUT was off, unlike every sibling field.

The writable flag is the LED's model: `MidiPort::m_writableModel` drives
`MidiPort::updateMidiPortMode()` (`src/core/midi/MidiPort.cpp:104-105`, `:449-457`), and
`GroupBox`'s LED is a checkable `PixmapButton` bound to that model
(`src/gui/widgets/GroupBox.cpp:65-68`, `src/gui/widgets/AutomatableButton.cpp:65-71`), whose
checked state emits `toggled`. Searched the other GUI hosts of an output-channel field:
`ControllerConnectionDialog` gates its channel spin box explicitly
(`src/gui/modals/ControllerConnectionDialog.cpp:378`); `InstrumentMidiIOView` is the only
unguarded one (`m_outputChannelSpinBox` has no other host).

## Fix (at the cause, mirroring the siblings)

- `src/gui/instrument/InstrumentMidiIOView.cpp:93` - `m_outputChannelSpinBox->setEnabled(false)`
  right after its label, exactly like `:62`, `:70`, `:101`, `:108`, `:116`.
- `src/gui/instrument/InstrumentMidiIOView.cpp:120-121` - connect the output LED's `toggled(bool)`
  to `m_outputChannelSpinBox setEnabled(bool)`, beside the three sibling connections
  (`:122-127`).

No model, save-format, command, undo or audio-path change: the port's output channel value and
its persistence (`MidiPort.cpp:233`, `:301`) are untouched, so old projects load exactly as
before; only the widget's enabled state now follows the LED. A view first opened on an
already-enabled port still gets an enabled CHAN selector, because binding the LED to a true
model calls `setChecked(true)` (`AutomatableButton.cpp:67-70`), which emits `toggled` - the
test's reconfiguration case proves this path.

## Regression test

`tests/src/gui/ExternalDeviceCardTest.cpp:321` `midiOutputChannelFollowsMidiOutputEnable`
(helpers `spinBoxNamed` `:89`, identified by model display name, and `midiOutputLed` `:100`,
the LED bound to the "Send MIDI-events" model):

- Disabled on open: a fresh view on a port with writable=false - CHAN disabled, and VELOC /
  PROG / NOTE disabled (siblings as sanity). RED here pre-fix.
- LED click on: `QTest::mouseClick` on the ENABLE MIDI OUTPUT LED itself turns output on
  (`port->isWritable()`) and CHAN (and siblings) become enabled.
- LED click off: clicking again disables CHAN (and siblings).
- Reconfiguration: a fresh view first opened on an already-enabled port has CHAN enabled at
  once; a fresh view on another disabled port has it disabled.

Deterministic: no wall-clock, sleeps, threads or races - the seams are the model's writable
value, a direct LED click and `QCoreApplication::processEvents()` after `show()`. The
`ZENE_UI_SHOT_DIR` grab (the pattern InstrumentSetupUiTest uses where no control command opens
the surface) is inert unless that variable is set; `initTestCase` registers the artwork search
paths (`GuiApplication.cpp:148-150`) before any widget is built, without which the LCD fields
size from a missing pixmap and collapse to nothing in the capture.

## GUI captures (the changed widget driven itself)

Driven by the test above with `ZENE_UI_SHOT_DIR=<logs>/gui`: the view is shown, captured with
output off, the ENABLE MIDI OUTPUT LED is clicked, and the view is captured again.

| Image | sha256 | Shows |
| --- | --- | --- |
| `gui/gui-midi-output-channel-disabled.png` | `1034dfecaef9906c62f66d291cc54004e5a402f2c82b09d1ea06519933e7e724` | ENABLE MIDI OUTPUT off: CHAN "1" dim grey (disabled colour, `LcdWidget.cpp:204`) like VELOC/PROG/NOTE |
| `gui/gui-midi-output-channel-enabled.png` | `6ab5dd490349becd78a7a6225048b48a888eaed8bdad071082d6bfed946604ac` | after clicking the LED (now green): CHAN "1" bright with its siblings |

The two captures differ only in the output group (287 pixels by pixel count this session).
No control-socket command opens the instrument window's MIDI tab (the `window.toggle` editors
are shell panels/floating windows, `src/gui/ControlCommandsWindow.cpp:64-93`, and
`plugin.editor_open` opens a plug-in's own editor), so - as in InstrumentSetupUiTest's
`captureInteraction` - the picture is grabbed where the interaction is driven, not via
`window.screenshot` of the main window, which would not show this tab at all.

## Test matrix

| Path | Case | Result |
| --- | --- | --- |
| Disabled on open | fresh view, writable=false | RED `EXIT=8` -> GREEN `EXIT=0` |
| Normal enable | LED click on -> CHAN + siblings enabled | GREEN `EXIT=0` |
| Disable again | LED click off -> CHAN + siblings disabled | GREEN `EXIT=0` |
| Reconfiguration | fresh view on already-enabled port -> CHAN enabled; fresh view on disabled port -> disabled | GREEN `EXIT=0` |
| Failure / exhaustion | none: no bounds, counts or fallible input in this widget enablement | n/a |
| Audio thread | GUI widget constructor only; no per-period code touched | n/a |
| Platform/build | Qt offscreen, `zene` + test rebuilt | `EXIT=0` (`build-2-green.log`, `build-6-restored-green.log`) |
| Neighbours | AccessibilityWalkTest (walks the instrument window), MidiControllerMenuTest, ExternalMidiDeviceTest, ExternalDeviceCardTest | 4/4 `EXIT=0` (`test-7-family.log`) |

## Commands and EXIT codes

Logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-123-port.r2/logs`.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ExternalDeviceCardTest -j4` (test, no fix) | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R '^ExternalDeviceCardTest$' --output-on-failure` (RED) | **8** | `test-1-red.log`: `output CHAN stayed enabled while MIDI output was off` |
| 3 | `cmake --build build --target zene ExternalDeviceCardTest -j4` (fix) | 0 | `build-2-green.log` |
| 4 | `cd build/tests && ctest -R '^ExternalDeviceCardTest$' --output-on-failure` (GREEN) | 0 | `test-2-green.log` |
| 5 | `cmake --build build --target ExternalDeviceCardTest -j4` (artwork paths for the capture, then LED-click driver) | 0 | `build-3-screenshot.log`, `build-4-ledclick.log` |
| 6 | `cd build/tests && ZENE_UI_SHOT_DIR=<logs>/gui ctest -R '^ExternalDeviceCardTest$' --output-on-failure` (GREEN, captures) | 0 | `test-3-green-shot.log`, `test-4-green-ledclick.log` |
| 7 | `git diff -- src/gui/instrument/InstrumentMidiIOView.cpp > <logs>/fix.patch` | 0 | `fix.patch` |
| 8 | `git apply -R <logs>/fix.patch`; rebuild `ExternalDeviceCardTest`; ctest (4b RED) | 0; 0; **8** | `build-5-reverted.log`, `test-5-reverted-red.log` |
| 9 | `git apply <logs>/fix.patch`; `cmake --build build --target zene ExternalDeviceCardTest -j4`; ctest with captures (4b GREEN) | 0; 0; 0 | `build-6-restored-green.log`, `test-6-restored-green.log` |
| 10 | `cmake --build build --target AccessibilityWalkTest MidiControllerMenuTest ExternalMidiDeviceTest -j4`; `cd build/tests && ctest -R '^(AccessibilityWalkTest\|MidiControllerMenuTest\|ExternalMidiDeviceTest\|ExternalDeviceCardTest)$' --output-on-failure` | 0; 0 (4/4) | `build-7-family.log`, `test-7-family.log` |
| 11 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gate-1.log`: all 8 rows PASS |

## Registration

- `tests/upstream-modifications.txt`: one appended line for
  `src/gui/instrument/InstrumentMidiIOView.cpp` (an inherited file); the file ends with a newline.
- No new product file, so `tests/fork-sources.txt` is unchanged;
  `tests/src/gui/ExternalDeviceCardTest.cpp` is already listed there (375 lines after this
  change, under the 500-line gate). No header changed, so no extra rebuild set is owed beyond
  `zene` + the test targets built above.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.**
  `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (`build-5-reverted.log`), ctest EXIT=**8**
  (`test-5-reverted-red.log`, the disabled-CHAN assertion); `git apply fix.patch` EXIT=0,
  rebuild EXIT=0 (`build-6-restored-green.log`), ctest EXIT=**0**
  (`test-6-restored-green.log`). The pre-fix RED is the same assertion (`test-1-red.log`, EXIT=8).
- **Deterministic: no wall-clock timing, sleeps or races.** The seams are the writable model
  value, a direct `QTest::mouseClick` on the LED and one `processEvents()` after `show()`;
  fields are found by their models' display names, not by child order or timing.
- **The fix is at the cause and complete.** The cause was the missing `setEnabled(false)` +
  LED connection for this one field; both halves are added in the constructor beside their
  siblings (`InstrumentMidiIOView.cpp:93`, `:120-121`). Callers/siblings checked: the input
  CHAN and fixed input velocity (`:62`, `:70`, `:74-77`), the three output siblings
  (`:101/:108/:116`, `:122-127`), `ControllerConnectionDialog`'s gated channel
  (`ControllerConnectionDialog.cpp:378`), and the model bind in `modelChanged()` (`:173-177`),
  which is unchanged. No other host of `m_outputChannelSpinBox` exists.
- **No collateral damage.** Only the widget's enabled state changed: no model, save format,
  journal/undo or command change, so old projects load and save exactly as before, and an
  enabled output's CHAN field behaves exactly as before (asserted). No limit or check was
  added. Neighbouring binaries pass 4/4 (`test-7-family.log`), including AccessibilityWalkTest,
  which walks the instrument window.
- **ALREADY-FIXED / FALSE-POSITIVE?** No: the verdict is FIXED; the defect reproduced on the
  unmodified code (rows 2 and 8, EXIT=8).
- **GUI change evidence.** The changed widget itself is driven (shown, captured, its LED
  clicked, captured again) in rows 6 and 9; the two grabs in the table above differ only in
  the output group, CHAN dim-disabled versus bright-enabled.

## Other findings

- None in scope changed. The input-group VELOC field and the three output siblings already
  follow their LEDs; only CHAN on the output side was missing its connection. The base-velocity
  field (`m_baseVelocitySpinBox`) is intentionally always enabled (its group has no LED,
  `InstrumentMidiIOView.cpp:145-156`), so it is not a sibling of this bug.
