FIXED

# Cluster gui-1201-session-c-midi-clock-source-menus-t03-005dcb217181 - the Follow MIDI Clock form spoke the control API

Luna's GUI sweep (050/m0-train-57, severity ugly): Project tools > Sync > Follow MIDI Clock... opened a form whose
instructions named command and documentation identifiers and whose foot printed `Command ID: clock.slave_set`.

## Verdict: REAL

Both causes were still in the code at the base this branch forks from, and the RED run reproduces every term:

- **Instructions were the registry's own text.** `src/gui/CommandForm.cpp:105` fills `commandFormAbout` from
  `commandDescriptionInWords(id)`, which returns the registered description unless `descriptionWordings()` has an
  entry (`src/gui/CommandMetadata.cpp:145`). `clock.slave_set` had none, so the control-API text at
  `src/core/ControlCommandsClock.cpp:313-333` was shown (`midi.device_list`, `clock.get_state`, `control.undo`,
  `docs/KNOWN-LIMITATIONS.md`, `invalid_args`). The sibling `clock.master_set` (`ControlCommandsClock.cpp:280-287`)
  had the same problem (`midi.device_list`, `control.undo`, "audio thread").
- **The entry left the id footer on.** `entry()` in `src/gui/LibraryCommandMenus.cpp` built a `CommandCall` with
  `showCommandId` at its default `true` (`include/CommandForm.h:60-66`), so the foot printed `Command ID: ...`
  (`src/gui/CommandForm.cpp:204-212`) although the menu entry already names the action in words.

RED (`test-1-red.log`, EXIT=8):
`FAIL!  : CommandFormTest::theSyncClockFormsReadInWordsWithoutTheWireTerms() 'problems.isEmpty()' returned FALSE.`
listing `the foot shows 'Command ID: clock.slave_set'`, `'clock.'`, `'midi.'`, `'control.'`, `'docs/'`, `'.md'` in the
Follow form, and the same family for Send MIDI Clock...

## Fix

- `src/gui/CommandMetadata.cpp:172-193` - two `descriptionWordings()` entries, `clock.slave_set` and
  `clock.master_set`, in musician wording (source port, tempo following, drift bound, undo; no ids, no paths, no
  wire error name, no thread names). The registered descriptions are untouched, so `control.commands_list`, MCP, the
  help centre and `commands_snapshot.json` keep the wire terms. No command was added or changed.
- `src/gui/LibraryCommandMenus.cpp` - `entryNamesCommandInWords(id)` (true for the two clock ids) and `entry()` sets
  `call.showCommandId = !entryNamesCommandInWords(call.id)`. The two entry lines themselves are unchanged
  (`entry(sync, "Follow MIDI Clock...", "clock.slave_set", {}, true)`), because `tests/midi-clock-docs-gate.py:63-66`
  matches that source text and must not be re-anchored. Every other `entry()` keeps its id footer.

## Callers and siblings checked

| Producer | Form? | Id footer | Wording | Why |
|---|---|---|---|---|
| Sync > Follow MIDI Clock... (`LibraryCommandMenus.cpp` syncMenu) | yes | now hidden | now prose | the finding |
| Sync > Send MIDI Clock... | yes | now hidden | now prose | sibling, same defect (test covers it) |
| Sync > Clock Status | no (`ask` false, result shown) | never drawn | registry | unchanged |
| `src/gui/MidiClockMenu.cpp:112,122` Edit > MIDI Clock > Clock Source | no form, invokes the command directly | n/a | n/a | unchanged |
| Command palette / Command Lists / `control.commands_list` | forms by id | keep id | the palette detail reads `commandDescriptionInWords`, so it now reads the prose too | the id is the point there |

## Tests

`tests/src/gui/CommandFormTest.cpp` `theSyncClockFormsReadInWordsWithoutTheWireTerms` (helper `clockWireTermsOf`),
registered as ctest `SyncClockFormsTest` in `tests/CMakeLists.txt` (end of file, the way the neighbouring
gui-1201 entries are). It opens both real menu entries, checks the registry description still holds the wire terms,
that the foot is empty, no label has the id, and the instructions have none of `clock.`, `midi.`, `control.`, `docs/`,
`.md`, `invalid_args`, `audio thread`, a backtick or a snake_case word. No timing, no sleeps, no event-loop waits.

Test matrix: normal path (both forms open and read as prose); failure (an unregistered command would leave the entry
disabled, asserted `isEnabled`); exhaustion and reconfiguration (not applicable: registration-time wording and a flag
on the call, no saved or configured data is read); audio thread (nothing touched, GUI thread only); platforms (no
new Qt API: `QMenu`, `QLabel`, `QWidget::grab`, `qEnvironmentVariable`, all in Qt 5.15 and Qt 6).

## Commands and EXIT codes (logs in `.../gui-1201-session-c-midi-clock-source-menus-t03-005dcb217181.r1/logs/`)

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build | `cmake --build build --target CommandFormTest -j4` | 0 | `build-1-red.log` |
| RED test | `cd build/tests && ctest -R SyncClockFormsTest --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-2-green.log` |
| GREEN test | `ctest -R SyncClockFormsTest --output-on-failure` | 0 | `test-2-green.log` |
| family build | `cmake --build build --target MidiClockMenuTest MidiClockSourceTest CommandPaletteTest MidiClockTest SessionSyncActionTest -j4` | 0 | `build-3-family.log` |
| family test | `ctest -R '^(MidiClockMenuTest\|MidiClockSourceTest\|CommandPaletteTest\|MidiClockTest\|SessionSyncActionTest\|CommandFormTest\|SyncClockFormsTest\|SelectedTrackLoadFormTest\|MidiClockDocsGate)$'` | 0 (9/9) | `test-5-family.log` |
| 4b patch | `git diff -- src/gui/CommandMetadata.cpp src/gui/LibraryCommandMenus.cpp > .../fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R .../fix.patch` | 0 | |
| 4b build reverted | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-4-reverted.log` |
| 4b test reverted | `ctest -R SyncClockFormsTest --output-on-failure` | **8** (red, `FAIL!` at CommandFormTest.cpp:1229) | `test-6-reverted-red.log` |
| 4b re-apply | `git apply .../fix.patch` | 0 | |
| 4b build restored | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-5-restored.log` |
| 4b test restored | `ctest -R 'SyncClockFormsTest\|^CommandFormTest$\|MidiClockDocsGate$\|MidiClockMenuTest\|CommandPaletteTest'` | 0 (5/5) | `test-7-restored-green.log` |
| screenshots | `ZENE_SYNC_CLOCK_FORM_SHOT=.../shots/sync-clock ./CommandFormTest theSyncClockFormsReadInWordsWithoutTheWireTerms` | 0 | `test-8-shot.log` |
| gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS (all 8 rows PASS) | `gate-1.log` |

Screenshots (the real form each menu entry opens, offscreen): `shots/sync-clock-clock.slave_set.png`
sha256 `0009f95e824dfbf3e2388e469f277967e6e0fcf7e60fb7ff5f38f561bc2a7baf`; `shots/sync-clock-clock.master_set.png`
sha256 `e9f9f94de2ebddcb74a18b09cc6e33785bda186c9f964d8246cbe2c4a0e31221`. I viewed an earlier render of the
slave form (before one wording tweak, "Follow Tempo" -> "tempo following"): prose instructions, no `Command ID`
foot; I did not re-view the final PNGs.

Unverified: `MacosSyncAvailabilityCheck` failed in the family run with `ModulationAudioViewTest.moc: No such file or
directory` (test targets not built in this tree); I did not investigate it and it does not involve these files.

## Self-check

- **Red with the product change reverted, green with it:** `ctest -R SyncClockFormsTest` EXIT=8 with
  `src/gui/CommandMetadata.cpp` and `src/gui/LibraryCommandMenus.cpp` reverted (`test-6-reverted-red.log`), EXIT=0
  with them applied (`test-2-green.log`, and 5/5 in `test-7-restored-green.log`). The reverted build succeeded
  (EXIT=0, `build-4-reverted.log`): the test uses only code present at the base, and fails on its behaviour assertion.
- **Deterministic:** no timers, sleeps or event-loop waits. It reads the real menu actions, triggers them
  synchronously (`formOpenedBy`), and reads label text; the only inputs are registration-time strings.
- **Fix at the cause and complete:** the causes are the missing wording entry and the footer flag left at its
  default; both are fixed for the two clock entries of the Sync menu (Follow and its sibling Send). Other callers
  of `entry()` are unchanged (`entryNamesCommandInWords` is false for every other id), `MidiClockMenu.cpp` invokes
  the command with no form, and the palette/Command Lists keep the id on purpose (table above).
  `MidiClockDocsGate` still passes because the two entry source lines are untouched.
- **No collateral damage:** no saved data, project format, command, schema or registry text changed
  (`ControlCommandsClock.cpp` is untouched, so `commands_snapshot.json` and the canary do not move); no limit added;
  nothing on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.

## Other findings

- The form labels `follow_tempo` as "Follow (BPM)" (visible in the screenshot): the unit-suffix heuristic reads the
  word "tempo" as a unit. Not fixed here.

Delegation: Haiku ran the RED build+test, the GREEN build/test/screenshot run, the wider family build+test, and the
4b revert/rebuild/re-apply sequence, and read back the exit codes and hashes; I checked the logs and diffs myself.
