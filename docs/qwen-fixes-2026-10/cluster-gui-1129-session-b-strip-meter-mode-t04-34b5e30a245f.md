FIXED

# cluster gui-1129-session-b-strip-meter-mode-t04-34b5e30a245f - "Meter Mode submenu shows the raw enum key"

## Verdict

**REAL, fixed at the cause.** The finding is exact: every enum/boolean choice submenu built by
`addCommandChoices` labelled its entries with `valueText`, which returns a string value unchanged,
so the Strip > Meter Mode submenu read `pre_fader` where a person expects "Pre fader". The
human-facing formatter for a choice already existed and was already used by the command form's own
choice box; the menu was the one place not using it.

## Evidence (file:line, this tree)

| Claim | Where |
| --- | --- |
| The defect: the menu action's text came from `valueText` for every non-boolean value. | `src/gui/CommandRun.cpp:159` before the fix: `const QString text = flag ? (value.toBool() ? QObject::tr("On") : QObject::tr("Off")) : valueText(value);` |
| `valueText` returns a string as it is - the raw wire value, underscore and all. | `src/gui/CommandMetadata.cpp:397` `if (value.isString()) { return value.toString(); }` |
| The formatter that exists for a *choice*, and its documented contract. | `src/gui/CommandMetadata.cpp:385-393` `choiceLabel`; `include/CommandMetadata.h:90-91` "How a choice reads: \"to_grid\" -> \"To grid\", true -> \"On\"" |
| The sibling that already used it: the command form's choice box, which keeps the raw value only in its tooltip. | `src/gui/CommandFormFields.cpp:189` `box->addItem(choiceLabel(value), QVariant::fromValue(value));` and `:190` `setItemData(..., valueText(value), Qt::ToolTipRole)` |
| The enum the sweep saw: `default, peak, rms, pre_fader, vu, lufs`. | `src/core/StripMeters.cpp:119-124` (`stripmeters::modeNames()`), the enum of `mixer.set_strip`'s `meter_mode` (`src/core/ControlCommandsMixerStrip.cpp:370`) |
| The menu the sweep opened is that command's submenu. | `src/gui/shell/ShellMenuEntries.cpp:230` `choices(strip, "Meter Mode", "mixer.set_strip", "meter_mode", self)` -> `src/gui/shell/ShellMenuParts.cpp:52` -> `addCommandChoices` |
| The fix. | `src/gui/CommandRun.cpp:161` now: `QAction* action = sub->addAction(choiceLabel(value));` (the reason is the comment at `:159-160`) - booleans still read On/Off (`choiceLabel`, `CommandMetadata.cpp:387`), the value the action sends is untouched (the closure at `:163` still captures `value`) |

## Test matrix

| path | what is exercised | where |
| --- | --- | --- |
| normal | the real Strip > Meter Mode submenu of channel 2 lists `Default, Peak, RMS, Pre fader, Vu, LUFS`, no label carries `_`, and the "Pre fader" entry sets that strip's meter to `PreFader` and reads back `pre_fader` | new `MixerStripFeaturesTest::theStripMeterModeChoicesReadInWords` |
| refusal / nothing offered | a property that is a free string still offers no choices and stays disabled; a boolean still reads On/Off | existing `CommandFormTest::choicesOfferEveryEnumValueAndOnOffForABoolean` (label of its enum entry updated to "B") |
| exhaustion | the submenu is built from the schema's fixed `enum` array (six values here); no loop over external input, no resource to exhaust | code path `CommandRun.cpp:154-156` |
| reconfiguration | every menu is rebuilt on each populate (`ShellCommandMenus::populateChannel` etc.); the label is derived from the schema each time and nothing is cached | `addCommandChoices` is stateless |
| audio thread | `addCommandChoices` builds a `QMenu` on the GUI thread; the fix adds one string format there. No process/render/play-handle code touched; nothing new allocates, frees, locks, waits or logs on the audio thread | diff touches `src/gui/CommandRun.cpp` only |
| platforms | only `QString`/`QLatin1Char`/`QJsonValue` APIs already in the file; no Qt 6-only call; the Qt 6 build here compiles and passes | build logs below |

## Commands and exit codes (logs in the run's log folder)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-b-strip-meter-mode-t04-34b5e30a245f.r1/logs`

| step | command | log | EXIT |
| --- | --- | --- | --- |
| RED build | `cmake --build build --target MixerStripFeaturesTest -j4` | `01-build-red.log` | 0 |
| RED test | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` (from `build/tests`) | `02-test-red.log` | 8 |
| RED, single case | `./MixerStripFeaturesTest theStripMeterModeChoicesReadInWords` (from `build/tests`) | `03-test-red-case.log` | 1 (`Actual "default"` vs `Expected "Default"`) |
| GREEN build | `cmake --build build --target MixerStripFeaturesTest CommandFormTest SessionGridViewTest DevicePanelTest TouchWorkspaceTest TrackGripContrastTest GrooveMenuTest NoteEditorTest NoteMelodyTest LibraryMenusTest ControllerMappingEditorTest OscServerMenuTest SessionCellPlaybackMenuTest ToolMenuAtPointerTest -j4` | `04-build-green.log` | 0 |
| GREEN family | `ctest -R '^(MixerStripFeaturesTest|CommandFormTest|SessionGridViewTest|DevicePanelTest|TouchWorkspaceTest|TrackGripContrastTest|GrooveMenuTest|NoteEditorTest|NoteMelodyTest|LibraryMenusTest|ControllerMappingEditorTest|OscServerMenuTest|SessionCellPlaybackMenuTest|ToolMenuAtPointerTest)$' --output-on-failure` | `05-test-family-green.log` | 0 (14/14) |
| wider family build | `cmake --build build --target zene MixerZonesTest MixerWindowsTest PatcherCanvasTest InstrumentSetupUiTest PresetBindingsGuiTest ExternalDeviceCardTest MidiTakeMenuTest CrossfadeEditorTest MasteringChoicesGuiTest MasteringReleaseGuiTest SessionGridRecordTest ArrangerZoomBoundTest RecordModeMenuTest MenuRefusalNoticeTest RealtimeExportMenuTest -j4` | `06-build-family2.log` | 0 |
| wider family test | `ctest -R '^(MixerZonesTest|MixerWindowsTest|PatcherCanvasTest|InstrumentSetupUiTest|PresetBindingsGuiTest|ExternalDeviceCardTest|MidiTakeMenuTest|CrossfadeEditorTest|MasteringChoicesGuiTest|MasteringReleaseGuiTest|SessionGridRecordTest|ArrangerZoomBoundTest|RecordModeMenuTest|MenuRefusalNoticeTest|RealtimeExportMenuTest)$' --output-on-failure` | `07-test-family2-green.log` | 0 (15/15) |
| 4b patch | `git diff -- src/gui/CommandRun.cpp > logs/fix.patch` | `fix.patch`, `08a-fix-patch.exit` | 0 |
| 4b revert | `git apply -R logs/fix.patch` | `08b-apply-reverse.exit` | 0 |
| 4b RED build | `cmake --build build --target MixerStripFeaturesTest -j4` | `09-build-reverted.log` | 0 |
| 4b RED case | `./MixerStripFeaturesTest theStripMeterModeChoicesReadInWords` | `10-test-reverted-case.log` | **1** (`Actual "default"`, `Expected "Default"`) |
| 4b RED ctest | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | `11-test-reverted-ctest.log` | **1** |
| 4b restore | `git apply logs/fix.patch` | `12-apply-forward.exit` | 0 |
| 4b GREEN build | `cmake --build build --target MixerStripFeaturesTest zene -j4` | `13-build-restored.log` | 0 |
| 4b GREEN case | `./MixerStripFeaturesTest theStripMeterModeChoicesReadInWords` | `14-test-restored-case.log` | **0** (`Totals: 3 passed, 0 failed`) |
| 4b GREEN ctest | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | `15-test-restored-ctest.log` | **0** |
| submenu render | `MIXER_MENU_PROOF_PNG=logs/gui/meter-mode-submenu.png ./MixerStripFeaturesTest theStripMeterModeChoicesReadInWords` | `16-test-proof-png.log` | 0 |
| GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 logs/gui-meter-mode.py ../build/zene logs/gui` | `20-gui-harness.log` | 0 (`PASS: meter mode control-surface driver (every check held)`) |
| evidence hashes | `sha256sum gui/*.png` | `19-sha256.log` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `21-gates.log` | 0 (`RESULT: PASS`, 8 rows PASS) |

Note on `15-...`: the first attempt put the `ctest` call after another `cd build/tests` in the same
shell line, so the second `cd` failed and ctest never ran (no log; that attempt's exit file was
overwritten). The recorded run above is the re-run from the worktree root, `EXIT=0`. The same
`window.screenshot`/harness driver first ran as `17-gui-harness.log` with `EXIT=1`
(`ModuleNotFoundError: control_socket_harness`) before `ZENE_TESTS_DIR` was passed; the record
above is the clean run `20-gui-harness.log`, `EXIT=0`.

Evidence images (both in `logs/gui/`, `window.screenshot`/`QMenu::grab` output):

- `mixer-meter-mode-submenu.png` - the open Strip > Meter Mode submenu, 107 x 194 px, sha256
  `277eb3c4c403de6f079d7be2b2e580c99f41885e6a67c186ead917283e96623e`, grabbed by the regression
  test with `MIXER_MENU_PROOF_PNG` set (`16-test-proof-png.log`, EXIT=0).
- `mixer-meter-mode-pre-fader.png` - the Mixer view after the same command the menu entry runs,
  1600 x 1000 px, sha256 `48b02db2819782f9246756cea33e1e1c70b2b1b181ac0c3522cf52823c65f89e`,
  rendered by `window.screenshot` in the control-surface driver (`20-gui-harness.log`, EXIT=0).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Proven twice. First RED, before any product change: `02-test-red.log` EXIT=8 and
  `03-test-red-case.log` EXIT=1 (`Actual "default"`, `Expected "Default"`). Step 4b, after
  `git apply -R logs/fix.patch` (EXIT=0) and a rebuild (EXIT=0): `10-test-reverted-case.log`
  EXIT=1 with the same mismatch and `11-test-reverted-ctest.log` EXIT=1. Restored with
  `git apply logs/fix.patch` (EXIT=0), rebuilt (EXIT=0): `14-test-restored-case.log` EXIT=0
  (`Totals: 3 passed, 0 failed`) and `15-test-restored-ctest.log` EXIT=0.
- **The test is deterministic.** It builds the real `QMenu` from the registry's schema
  (`ShellCommandMenus::populateChannel`), compares the action texts to literal words, triggers
  the "Pre fader" action and reads the engine's own state back (`stripmeters::mode`,
  `mixerviewoptions::meterModeOf`, `mixer.set_strip` to restore). No wall clock, no sleep, no
  timers, no threads, no random values. The only event processing is inside `saveMenuProof`, which
  runs one `QApplication::processEvents()` pass for the optional PNG grab and is skipped unless
  `MIXER_MENU_PROOF_PNG` is set; it does not feed any assertion.
- **The fix is at the cause and complete.** One builder makes every command's enum/boolean
  submenu: `ShellMenuParts.cpp:52` (shell menus - `ShellCommandMenus.cpp:185,194,195,200,211,345,
  391-396`, `ShellMenuEntries.cpp:229-230`), `LibraryCommandMenus.cpp:207-216`,
  `MenuBarExtras.cpp:102-118`, `SessionGridMenus.cpp:153-154,215-219,314-316`,
  `WorkspaceMenus.cpp:151-194`, `NoteEditorMenus.cpp:274-279`. All of them now read in words, and
  the form's choice box (`CommandFormFields.cpp:189`) already did, so menu and form agree. No
  other site formats an enum choice: `choiceLabel`'s only other users are that box and the
  field-help "Default: %1" line (`CommandMetadata.cpp:352`).
- **No collateral damage.** No command id, schema, undo class, save format, engine or project
  file changed; the `QJsonValue` each action sends is the same object as before (the new test
  proves the value still lands: `mixer.strip_get` answers `pre_fader` after the "Pre fader"
  entry). Old projects load as before (no persistence touched). No limit or check was added.
  The GUI tests that found actions by their old raw label were updated to the words a person now
  sees, and both family runs pass: 14/14 (`05`) and 15/15 (`07`).
- **ALREADY-FIXED / FALSE-POSITIVE item:** not applicable - the verdict is FIXED, with the
  before/after code at `src/gui/CommandRun.cpp:159` and the RED/GREEN runs above.
- **Realtime, undo and commands.** No control command added, so `ControlCommandsSnapshot` is
  unmoved (gates PASS). Nothing new allocates, frees, locks, waits or logs on the audio thread:
  the change is a string format in `src/gui/CommandRun.cpp`, run when a menu is built. Undo is
  untouched.
- **Gates.** `21-gates.log` EXIT=0, `RESULT: PASS`; fork-sources, all-sources-reproduce,
  no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity ("no new item in
  your files") and file-length ("no new item in your files") all PASS. `src/gui/CommandRun.cpp`
  and `tests/src/gui/MixerStripFeaturesTest.cpp` are already listed in `tests/fork-sources.txt`
  (lines 2371 and 3322), so no registration file changed.

## Files in the commit

- `src/gui/CommandRun.cpp` - the fix (choice labels through `choiceLabel`).
- `tests/src/gui/MixerStripFeaturesTest.cpp` - the regression test, `submenu`/`labelsOf` helpers,
  and its "Vu"/"LUFS" lookups updated to the new labels.
- `tests/src/gui/CommandFormTest.cpp`, `tests/src/gui/SessionGridViewTest.cpp`,
  `tests/src/gui/DevicePanelTest.cpp`, `tests/src/gui/TouchWorkspaceTest.cpp`,
  `tests/src/gui/TrackGripContrastTest.cpp` - the same menu entries found by the label a person
  now reads.
- this report.

## Other findings

- The menu entries no longer show the wire value anywhere (the form's choice box keeps it in a
  tooltip, `CommandFormFields.cpp:190`). Giving menu actions the same tooltip would need
  `QMenu::setToolTipsVisible(true)`, a menu behaviour change outside this bug; not done.
- Under the same formatter the meter-scales submenu now reads "Db42"/"Db60"/"Db24" (from `db42`
  ...): `db42` is one word, not the unit word `db`, so `choiceLabel` capitalises it. The form's
  combo shows the same words, so the two agree; naming them "42 dB" is a separate product
  decision, not attempted here.
