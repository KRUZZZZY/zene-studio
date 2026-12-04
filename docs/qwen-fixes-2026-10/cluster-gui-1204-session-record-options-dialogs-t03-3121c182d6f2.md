FIXED

# Cluster gui-1204-session-record-options-dialogs-t03-3121c182d6f2 — the two Record settings dialogs speak to a musician

Luna's GUI sweep (050/m0-train-62, severity ugly, UX T03) opened Record > Count-In and Pre-Roll... and
Record > Metronome Sound and Level... and saw `Command ID: transport.record_options` /
`Command ID: transport.metronome_options` at the foot of each dialog, and instructions written in the control
API's terms: quoted argument keys (`'count_in_bars'`, `'level'`), the reply's scope fields, and "a preference in
the config file". Both symptoms are real on this branch, and both are fixed at the cause they come from.

## What was wrong (read this session, before the fix)

| Symptom | Cause in the code | Fix |
|---|---|---|
| The foot prints `Command ID: transport.record_options` / `…transport.metronome_options` | `src/gui/RecordLaunchMenus.cpp:133-134` (before) opened both forms through the file's local `run()` helper, which builds `CommandCall{id, args, {}, QString(), ask}` — five of the struct's six fields — so `showCommandId` stayed at its default `true` (`include/CommandForm.h:66`), which is exactly the flag the footer is drawn under (`src/gui/CommandForm.cpp:206-212`). The contract says the id is off "for a dialog a person opened from a menu entry that already names the command in words" (`include/CommandForm.h:62-65`). | `src/gui/RecordLaunchMenus.cpp:57-64` — a `settingsDialog()` helper that builds the call and sets `call.showCommandId = false`; `fillRecord()` uses it for the two entries (`:145-146`). |
| The instructions talk of argument keys, replies and the config file | `commandDescriptionInWords()` falls back to the registered description when the map has no entry: `src/gui/CommandMetadata.cpp:402-406` (`descriptionWordings().find(id)` … else `commandDescription(id)`). The two registry texts are the script's own words (`src/core/ControlCommandsRecordingPass.cpp:150-159`, `src/core/ControlCommandsRecordTools.cpp:285-288`). | `src/gui/CommandMetadata.cpp:191-209` — a `descriptionWordings()` entry for each command, in the words a musician reads (count-in, pre-roll, what each record mode keeps, the metronome's level, accent, sound and Record Only), ending on the undo. |

The registered descriptions are untouched on purpose: `control.commands_list`, MCP and the committed snapshot
must keep saying `count_in_bars`, `mode_scope` and the config file, and the test asserts that they still do
(`ControlCommandsSnapshot` passes, `test-5-family.log`).

Nothing in the audio path, the undo stack or the command registry is touched: this is wording and one flag on
two menu entries. No command was added, so the control-canary snapshot is unchanged.

## The regression and what it drives

`tests/src/gui/RecordModeMenuTest.cpp:293` — `theRecordSettingsDialogsReadInWordsWithoutTheCommandIds`. It
installs the real Record menu (`installRecordLaunchMenus`), finds the two entries by their labels, checks each
carries `controlCommand` = the command it runs, **triggers the QAction** (not the command) and takes the
`CommandForm` the entry opened. On that form it asserts:

- the fields it asks for are unchanged (`count_in_bars`, `mode`, `pre_roll_bars`; `accent`, `level`,
  `record_only`, `sound`), so only the words changed;
- the registered description still holds the wire word (`count_in_bars` / `record_only`);
- `apiTermsOf()` is empty: no `commandFormId` caption and no command id in any label, and in the instructions
  no single or double quote (a quoted key or wire value), no "reply", no "config file", no "with no
  arguments", no "reads them", no `transport.` (another command id) and no snake_case word;
- the instructions do say the settings in words (`count-in`, `pre-roll`, `Overdub`, `Undo`; `metronome`,
  `accent`, `Undo`).

Both dialogs are also captured from that same driven state when
`ZENE_RECORD_SETTINGS_FORM_SHOT_DIR` is set (`form->grab()`), which is how the two pictures below were made.
There is no display on this box and the control socket has no menu-trigger command (see
`cluster-gui-1203-session-a-dawproject-import-export-b17`), so the dialog is grabbed from the test that drives
the action.

## Test matrix

| Path | Case | Result |
|---|---|---|
| Normal | Both entries, opened and inspected as a person opens them | PASS (`test-3-green.log`, `test-5-family.log`) |
| Failure | Reverted product patch: the form shows the raw id and the registry's terms | FAIL as designed, EXIT=8 (`test-7-red-after-revert.log`) |
| Exhaustion | Not applicable to wording: no list, count or limit is involved; the two commands' own argument bounds (count-in 0..4, pre-roll 0..8, level 0..2) are covered by `RecordingPassTest` / `RecordToolsTest`, both PASS (`test-5-family.log`) | n/a |
| Reconfiguration | No saved state is read or written by this change; the preferences themselves are unchanged and `RecordingPassTest`, `RecordToolsTest` PASS | PASS |
| Audio thread | Nothing added runs per period: two string tables read on the GUI thread and one aggregate field on a menu action | n/a |
| Supported platforms | QString/QJsonObject/QAction only, no Qt-6-only API, no path or threading change; the same code compiles for Qt 5.15 and MSVC (nothing platform-specific added) | n/a |

## Commands and EXIT codes (all logs in the run's log folder)

| # | Command | EXIT | Log |
|---|---|---|---|
| 1 | `cmake --build build --target RecordModeMenuTest -j4` (first RED compile) | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` — FAILED on field order, so the test was corrected before the fix went in | 8 | `test-1-red.log` |
| 3 | `cmake --build build --target RecordModeMenuTest -j4` | 0 | `build-2.log` |
| 4 | `cd build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` — RED on the reported defect: `FAIL! … 'problems.isEmpty()' returned FALSE. (Count-In and Pre-Roll...: the foot shows 'Command ID: transport.record_options' … 'reply' in the instructions … 'config file' in the instructions …)` | 8 | `test-2-red.log` |
| 5 | `cmake --build build --target zene RecordModeMenuTest CommandFormTest CommandPaletteTest -j4` | 0 | `build-3.log` |
| 6 | `cd build/tests && ctest -R '^(RecordModeMenuTest\|CommandFormTest\|CommandPaletteTest)$'` — 3/3 passed (GREEN) | 0 | `test-3-green.log` |
| 7 | `cmake --build build --target RecordingPassTest RecordToolsTest SessionGridViewTest AgentSurfaceReportTest -j4` | 0 | `build-4.log` |
| 8 | `cd build/tests && ctest -R '^(RecordModeMenuTest\|CommandFormTest\|CommandPaletteTest\|RecordingPassTest\|RecordToolsTest\|ControlCommandsSnapshot\|AgentSurfaceReportTest\|SessionGridViewTest)$'` — 8/8 passed | 0 | `test-5-family.log` |
| 9 | `ZENE_RECORD_SETTINGS_FORM_SHOT_DIR=<logs>/shots ./RecordModeMenuTest theRecordSettingsDialogsReadInWordsWithoutTheCommandIds` — the two pictures | 0 | `test-6-shot.log` |
| 10 | `git diff -- src/gui/CommandMetadata.cpp src/gui/RecordLaunchMenus.cpp > logs/fix.patch` | 0 | `step4b.exit` (`DIFF=0`) |
| 11 | `git apply -R logs/fix.patch` | 0 | `step4b.exit` (`REVERSE_APPLY=0`) |
| 12 | `cmake --build build --target RecordModeMenuTest -j4` (product fix reverted) | 0 | `build-5.log`, `step4b.exit` (`BUILD_REVERTED=0`) |
| 13 | `cd build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` — the test FAILS without the fix | 8 | `test-7-red-after-revert.log`, `step4b.exit` (`TEST_REVERTED=8`) |
| 14 | `git apply logs/fix.patch` (restore) | 0 | `step4b.exit` (`RESTORE=0`) |
| 15 | `cmake --build build --target zene RecordModeMenuTest -j4` | 0 | `build-6.log`, `step4b.exit` (`BUILD_RESTORED=0`) |
| 16 | `cd build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` — PASSES with the fix | 0 | `test-8-green-after-restore.log`, `step4b.exit` (`TEST_RESTORED=0`) |
| 17 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` — 8/8 PASS, `RESULT: PASS` | 0 | `gates-1.log` |
| 18 | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1204-session-record-options-dialogs-t03-3121c182d6f2` — 5/5 PASS, `RESULT: PASS - submit` | 0 | `submit-2-final.log`, `submit-2-final.exit` |

Proof manifest for the mechanical reviewer: `<logs>/proof.json` (unit, this branch's fix commit, the regression
test with its RED/GREEN exit codes, the two pictures with their sha256, and the gates log).

The two captures, made by the driven entry and read back before being named here:

- `logs/shots/transport.record_options.png`, sha256 `94275164c4ff8cf5f1d969c42d5f48c315e7cf490fdf04076936e24005f5dd33` — the Count-In and Pre-Roll dialog: the recording-pass instructions in prose ("A recording pass can start before the play position: a count-in clicks that many bars first…"), the Count In / Mode / Pre Roll fields, and **no** `Command ID:` line.
- `logs/shots/transport.metronome_options.png`, sha256 `d035dffd724ec9e9d8dd2ab4faa4bccef1854443812bd67bff17ca24bc6f0172` — the Metronome Sound and Level dialog: the click described in words, the Accent / Level / Record Only / Sound fields, and no `Command ID:` line.

A picture of the *unfixed* state was not kept: the RED runs (`test-2-red.log`, `test-7-red-after-revert.log`)
carry the same terms in their failure line.

## Self-check

`submit_check.py`'s ASK list, answered in its order:

- **A1 — The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R` of `logs/fix.patch` (product files only), rebuild `BUILD_REVERTED=0`, `ctest -R '^RecordModeMenuTest$'` → **EXIT=8**, `FAIL! … 'problems.isEmpty()' returned FALSE. (… the foot shows 'Command ID: transport.record_options' … 'reply' in the instructions …)`; restore, rebuild `BUILD_RESTORED=0`, same ctest → **EXIT=0** (`step4b.exit`, `test-7-red-after-revert.log`, `test-8-green-after-restore.log`). The test was also red before any fix (step 4, `test-2-red.log`) and green after (step 6).
- **A2 — Deterministic, no wall clock.** No timer, sleep, thread or event-loop wait: the test installs the menu synchronously, triggers the QAction, and reads the widget tree the action created in the same turn (`formOpenedBy` compares `QApplication::topLevelWidgets()` before and after the trigger). Field order is compared after `sort()` so the assertion does not depend on key order.
- **A3 — At the cause and complete.** Both symptoms have one cause each, and the command family the finding names (the two Record settings dialogs) is fixed on both: `record_options` **and** `metronome_options` get a wording entry, and both menu entries get `showCommandId = false`. Every caller of what changed was checked: `commandDescriptionInWords()` is called from the form's about label (`src/gui/CommandForm.cpp:103`), from the palette's detail line (`src/gui/CommandPalette.cpp:164`) and asserted by `MasteringChoicesGuiTest` — all three read the same function, so the palette now shows the same prose for these two commands, which is what it does for every other worded command. The footer flag is read only in `src/gui/CommandForm.cpp:206`; `CommandListDialog.cpp:278` builds its own `CommandCall` from the command-list spec and keeps the id, which is the point of that dialog. The registry text is untouched (`RecordingPassTest`, `RecordToolsTest`, `ControlCommandsSnapshot` pass). The sibling menu entries in the same menu (`run(…, true)`: Record From the Master or a Channel..., Record What I Played Into a Cell..., the Launcher's Controller bindings) are other commands with their own registry descriptions and their own sweep entries; widening `showCommandId` to them would change dialogs outside this finding (see Other findings).
- **A4 — No collateral damage.** No file format, load path, saved data, command, undo step or check is touched: the diff is two string-map entries, one flag on two menu actions and a test. Nothing was added that could reject another caller. `ControlCommandsSnapshot` (the command canary) and the eight-test family pass; `feature_check.py` is 8/8 PASS.
- **A5 — The verdict is REAL**, not ALREADY-FIXED or FALSE-POSITIVE, so there is no "already fixed" claim to prove: the RED runs above are the unfixed tree producing exactly Luna's text (`Command ID: transport.record_options`, quoted keys, "reply", "config file"), taken before the product change existed in the working tree, and the branch head at the time was the base `8e48d6bd3`.

## Other findings

- The two siblings in the same menu are the same class of defect and are not fixed here because they are not
  this finding: `Record From the Master or a Channel...` (`record.route_source`, `src/gui/RecordLaunchMenus.cpp:149`)
  and `Record What I Played Into a Cell...` (`session.capture_to_slot`), plus the Launcher > Controller binder
  dialogs, still open forms through `run(..., true)` and so still print `Command ID: …` and fall back to their
  registry descriptions. Each needs its own wording entry, as gui-1129, gui-1201 and this unit did.
- The shared field guidance under every argument is `Range: … Optional: leave it blank and the command uses its
  own default.` — the word "command" there is generic to every form (`fieldHelp`, `src/gui/CommandMetadata.cpp`)
  and was left alone; it is not specific to these dialogs.
- `test-1-red.log` records a first RED that failed on field *order* (`QCOMPARE(form->fields(), …)`), not on the
  defect. That was my test's fault, not the product's; it was corrected (sorted comparison) before the fix was
  written, and the RED quoted above is the corrected test against the unfixed tree.
