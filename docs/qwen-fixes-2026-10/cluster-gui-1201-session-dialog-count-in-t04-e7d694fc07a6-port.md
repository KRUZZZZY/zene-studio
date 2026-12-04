FIXED

# Cluster gui-1201-session-dialog-count-in-t04 - the Count-In dialog spoke the control API

Luna's GUI sweep (heuristic T04, severity ugly): a person opens **Record > Count-In and Pre-Roll...** and the
form it shows reads like a command interface - the raw id `transport.record_options` at its foot, and
instructions that name the argument keys, the reply's wire keys and a follow-on command id.

## Verdict: REAL (reproduced this session)

Both causes are in the code at this branch's base (`e7d694fc0`) and both are reproduced by this session's RED
run, whose failure text prints the exact string the dialog showed.

- **The entry left the id footer on.** `src/gui/RecordLaunchMenus.cpp:133` (before the fix) ran the entry
  through the file's own `run()` helper, which builds `CommandCall{id, args, {}, QString(), ask}`
  (`src/gui/RecordLaunchMenus.cpp:49-52`) - five of the seven fields - so `showCommandId` stayed at its default
  `true` (`include/CommandForm.h:62-66`) and `src/gui/CommandForm.cpp:206-212` added the caption
  `Command ID: transport.record_options`. The empty `title` also left the window title to
  `commandName("transport.record_options")`, so the dialog named itself **Record Options** while the entry
  that opened it says **Count-In and Pre-Roll...**.
- **The instructions were the registry's own text.** `src/gui/CommandForm.cpp:103` fills the
  `commandFormAbout` label from `commandDescriptionInWords(id)`, which returns the registered description
  unless the id has an entry in `descriptionWordings()` (`src/gui/CommandMetadata.cpp:398-402`).
  `transport.record_options` had none, so the registry text
  (`src/core/ControlCommandsRecordingPass.cpp:150-159`) was shown, spaced but otherwise unchanged: the
  argument keys in quotes, `comp.take_select`, and "the reply's 'mode_scope', 'midi_scope' and
  'audio_scope'".

RED evidence - the new case with no product change, `logs/test-2-red.log`, EXIT=8:

```
FAIL!  : RecordModeMenuTest::theCountInFormReadsInWordsWithoutTheCommandId()
        '!about.contains(QStringLiteral("comp.take_select"))' returned FALSE.
        (How a recording pass starts and what it keeps: 'count in bars' (0..4 - the metronome clicks them
        before the play position, on or not), 'pre roll bars' (0..8 ...) ... the new pass active -
        comp.take_select chooses another; MIDI keeps notes as overdub does); the reply's 'mode scope',
        'midi scope' and 'audio scope' say so and 'modes' lists the choices. ...)
```

and, on the first version of the case that asserted the title first, `logs/test-1-red.log`, EXIT=8:

```
FAIL!  : RecordModeMenuTest::theCountInFormReadsInWordsWithoutTheCommandId() Compared values are not the same
   Actual   (form->windowTitle())                 : "Record Options"
   Expected (QObject::tr("Count-In and Pre-Roll")): "Count-In and Pre-Roll"
```

## Fix (committed with this report)

1. `src/gui/CommandMetadata.cpp:191-205` - one `descriptionWordings()` entry for `transport.record_options`,
   the mechanism gui-1129 added for the launcher's forms and the gui-1201 layer-rack/send fix reused. It says
   the edit in a musician's words: the count-in and pre-roll bars, Overdub / Replace / Keep History with what
   each does to MIDI and to audio ("Use take in the take lanes" for `comp.take_select`), and the undo. **The
   registry's own text is untouched**, so `control.commands_list`, MCP, the help centre and
   `commands_snapshot.json` keep the wire terms.
2. `src/gui/RecordLaunchMenus.cpp:133-140` - the **Count-In and Pre-Roll...** entry builds its own
   `CommandCall` with `showCommandId = false` (as the launcher's Grid Size..., Navigate's Second Tool on a
   Modifier Key... and the chain's Add Insert... do) and `title = tr("Count-In and Pre-Roll")`, so the dialog
   is named by the entry that opened it. The file's shared `run()` helper is **unchanged**: flipping it would
   change ~20 other entries' forms at once.

No control command, schema, result shape, reversibility row, undo step, save/load path or audio-path code
changed; `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` still passes.

## Callers and siblings checked

| Path into the same form | Where | Effect of this fix |
|---|---|---|
| **Record > Count-In and Pre-Roll...** | `src/gui/RecordLaunchMenus.cpp:136-140` | the reported surface: title in the entry's words, instructions in words, no id foot |
| The same command from the command palette | `src/gui/CommandPalette.cpp:164` | reads the new wording (the prose fix is shared); the palette **is** the command surface and keeps printing ids on purpose |
| The same command from the socket, MCP, `control.commands_list`, the manual | `src/core/ControlCommandsRecordingPass.cpp:150-159` | untouched: `commandDescription()` still returns the registry text |
| **Record > Record Mode** (Overdub / Replace / Keep History) | `src/gui/RecordLaunchMenus.cpp:99-118` | untouched: each runs `transport.record_options` at once (`ask` false), so no form and no footer |
| **Record > Metronome Sound and Level...** | `src/gui/RecordLaunchMenus.cpp:141` | untouched: a different command (`transport.metronome_options`) with its own registry text - see Other findings |
| Every other entry of the Record and Launcher menus | `src/gui/RecordLaunchMenus.cpp:49-52` (`run()`) | untouched: `showCommandId` default `true`, empty title, byte-for-byte what it was |
| Every other `CommandCall` producer | `include/CommandForm.h:62-66` | untouched |

## Regression test

`tests/src/gui/RecordModeMenuTest.cpp:239-287`, `theCountInFormReadsInWordsWithoutTheCommandId` - the file
that already installs the real Record menu on a `QMenuBar` exactly as the shell does and triggers its actions.
It asserts the registry keeps its text (the description still contains `count_in_bars` and `comp.take_select`),
builds the menu, finds the entry by its label, checks `controlCommand` is `transport.record_options` and that it
is enabled, **triggers that action** (not the command), then reads the form the entry opened: no `count_in`,
`pre_roll`, `comp.take_select`, `_scope` or backtick in the `commandFormAbout` line; Overdub, Replace, Keep
History and Undo said; no `commandFormId` label and no label containing `transport.record_options`; the three
fields still there (`count_in_bars`, `pre_roll_bars`, `mode`); and the title is `Count-In and Pre-Roll`.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the count-in dialog opened from the Record menu | the new case: entry triggered, form read (title, instructions in words, no id foot, three fields) |
| Normal path - the other forms keep their text and their id foot | `CommandFormTest::theSceneFormSaysItsFollowActionsInWords`, `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText`, `theSecondToolFormNamesItselfWithoutTheRawCommandId`; `CommandPaletteTest`; `HelpAccessTest` - all in the family run |
| Normal path - the registry still speaks the keys | asserted in the new case; `ControlCommandsSnapshot` (the snapshot is byte-identical) |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`), and the new case never runs the form. The command's own refusal (`count_in_bars` 9 -> InvalidArgs) is `RecordingPassTest`'s, still green |
| Exhaustion | not applicable: a static string and one bool; no count, bound or resource |
| Reconfiguration | not applicable: the wording is registration-time data and `showCommandId` is a property of the call; no config, project or saved data is read |
| Audio-thread constraints | none: no render, process or play code touched; the changed code runs when a form is shown, on the GUI thread |
| Supported-platform build | Qt 5/6 neutral: `QT_TRANSLATE_NOOP`, one `QHash` entry, `addCommandAction`, a `CommandCall` aggregate and one bool; no Qt-6-only API, no platform branch, no `windows.h` name |

## Commands and exit codes (all run this session)

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-dialog-count-in-t04-e7d694fc07a6-port.r2/logs`.
`<wt>` = the worktree. No command below was piped, and each wrote its own `EXIT=` line into its log.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build <wt>/build --target zene RecordModeMenuTest -- -j4` (RED, no product change) | 0 | `build-1-red.log` |
| 2 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` (RED, title first) | **8** | `test-1-red.log` |
| 3 | `cmake --build <wt>/build --target RecordModeMenuTest -- -j4` (RED, symptom asserted first) | 0 | `build-2-red.log` |
| 4 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` (RED) | **8** | `test-2-red.log` |
| 5 | `cmake --build <wt>/build --target zene RecordModeMenuTest -- -j4` (GREEN) | 0 | `build-3-green.log` |
| 6 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` (GREEN) | 0 | `test-3-green.log` |
| 7 | `cmake --build <wt>/build --target zene CommandFormTest ... ControlCommandsSnapshot -- -j4` | **2** | `build-4-family.log` |
| 8 | `cd <wt>/build/tests && ctest -R '^(RecordModeMenuTest\|CommandFormTest\|CommandPaletteTest\|HelpAccessTest\|RecordingPassTest\|RecordToolsTest\|ControlCommandsSnapshot)$' --output-on-failure` | 0 (7/7) | `test-4-family.log` |
| 9 | `cmake --build <wt>/build --target zene CommandFormTest CommandPaletteTest HelpAccessTest RecordingPassTest RecordToolsTest -- -j4` | 0 | `build-5-family.log` |
| 10 | the same family `ctest -R` as step 8 | 0 (7/7) | `test-5-family.log` |
| 11 | `cmake --build <wt>/build --target RecordModeMenuTest -- -j4` | 0 | `build-6-shot.log` |
| 12 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` | 0 | `test-6-green.log` |
| 13 | `cd <wt>/build/tests && ZENE_COUNT_IN_FORM_SHOT=<logs>/shots/count-in-form.png ./RecordModeMenuTest theCountInFormReadsInWordsWithoutTheCommandId` | 0 | `test-7-shot.log` |
| 14 | `git diff -- src/gui/CommandMetadata.cpp src/gui/RecordLaunchMenus.cpp > <logs>/fix.patch` | 0 (46 lines) | - |
| 15 | `git apply -R <logs>/fix.patch` | 0 | - |
| 16 | `cmake --build <wt>/build --target zene RecordModeMenuTest -- -j4` (reverted build) | 0 | `build-8-reverted.log` |
| 17 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` (RED again) | **8** | `test-8-red-after-revert.log` |
| 18 | `git apply <logs>/fix.patch` | 0 | - |
| 19 | `cmake --build <wt>/build --target zene RecordModeMenuTest -- -j4` (restored build) | 0 | `build-9-restored.log` |
| 20 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` (GREEN again) | 0 | `test-9-green-restored.log` |
| 21 | `cmake --build <wt>/build --target RecordModeMenuTest -- -j4` (after the capture helper) | 0 | `build-10-shot.log` |
| 22 | `cd <wt>/build/tests && ctest -R '^RecordModeMenuTest$' --output-on-failure` | 0 | `test-10-green.log` |
| 23 | `cd <wt>/build/tests && ZENE_COUNT_IN_FORM_SHOT=<logs>/shots/count-in-form.png ./RecordModeMenuTest theCountInFormReadsInWordsWithoutTheCommandId` (final) | 0 | `test-11-shot.log` |
| 24 | `cmake --build <wt>/build --target zene CommandFormTest CommandPaletteTest HelpAccessTest RecordingPassTest RecordToolsTest RecordModeMenuTest -- -j4` (final) | 0 | `build-12-family-final.log` |
| 25 | the same family `ctest -R` as step 8 (final) | 0 (7/7) | `test-12-family-final.log` |
| 26 | `cd <wt>/tests && QT_QPA_PLATFORM=offscreen python3 control-shell.py <wt>/build/zene <logs>/shots` (the GUI harness, real `zene` over the control socket) | 0 (every check held) | `gui-1-shell.log` |
| 27 | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>` | 0 (`RESULT: PASS`, 8 PASS / 0 FAIL) | `gates-1.log` |
| 28 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1201-session-dialog-count-in-t04-e7d694fc07a6-port` | 0 (`RESULT: PASS - submit`, 5 PASS / 0 FAIL) | `submit-2.log` |

Step 7 is an incident, for honesty: I named `ControlCommandsSnapshot` as a build target in the first family
build, but it is a ctest (a Python driver), not a CMake target, so that build stopped with `make: *** No rule to
make target 'ControlCommandsSnapshot'` and EXIT=2 **after** every real target had been built. No result in this
report comes from that run: the family was rebuilt with valid targets only (step 9, EXIT=0) and re-run
(step 10) and again at the end (steps 24-25).

### 4b - the test catches the bug (RED then GREEN, product hunks only)

Steps 14-17 and 18-20: `git apply -R` (EXIT=0), rebuild (EXIT=0), `ctest -R '^RecordModeMenuTest$'`
**EXIT=8** with the same `comp.take_select` message; `git apply` (EXIT=0), rebuild (EXIT=0), the same ctest
**EXIT=0** (`100% tests passed out of 1`). Steps 1-4 are the same RED before the fix existed.

## GUI evidence for the changed entry point

The dialog has no control command that opens it (adding one for a bug fix is forbidden), so the picture of it
comes from the test that drives the real menu entry, and the socket's own `window.screenshot` shows the app it
lives in:

- `shots/count-in-form.png` sha256 `8992d9138fb1c4924bc55bddae171f0dec7789edeea52f98b9dd21258f9988bf`
  (step 23, EXIT=0) - the form **Record > Count-In and Pre-Roll...** leaves on screen: instructions in words
  (count-in, pre-roll, Overdub / Replace / Keep History, "Use take in the take lanes", "Undo reverses a change in
  one step"), the fields Count in (bars) / Mode / Pre roll (bars), and **no `Command ID:` line**. Captured with
  the product's own `window.screenshot window=active` where the platform reports the form active; under
  `QT_QPA_PLATFORM=offscreen` it names no active window, so the form's own `grab()` rendered it - the test logs
  which mechanism produced the file (`logs/test-11-shot.log`: "captured the count-in form with its own grab()
  (no active window on this platform)"), the same fallback `ChannelPickDialogTest::captureDialog` uses.
  I opened the PNG and checked it shows the fixed state before naming it here.
- `shots/shell-arrange.png` sha256 `9d550e5d0dd838066c555b67f1bdc92031bf366b7c565fed1e329a59510ff3e4`
  (step 26, EXIT=0) - the control socket's `window.screenshot` of the real `zene` at the working size, the
  shell whose Record menu carries the entry.

## Self-check (answers to submit_check's ASK items)

1. **The regression test FAILS with the product change reverted and PASSES with it.** Steps 14-17:
   `git apply -R <logs>/fix.patch` EXIT=0, rebuild EXIT=0, `ctest -R '^RecordModeMenuTest$'` **EXIT=8**
   (`logs/test-8-red-after-revert.log`, message quoted above). Steps 18-20: `git apply` EXIT=0, rebuild EXIT=0,
   the same ctest **EXIT=0** (`logs/test-9-green-restored.log`). Steps 1-4 are the same failure before the fix
   existed. The product patch is the three product hunks only (`fix.patch`: 46 lines, two files).
2. **The test is deterministic.** No clock, sleep, timer, thread or event-loop wait: `QAction::trigger()` on
   the real menu entry runs `runCommand`, which constructs and `show()`s the `CommandForm` inside the call
   (`src/gui/CommandRun.cpp:144-149`), and the form is read straight after; the only inputs are literals. The
   one `QCoreApplication::processEvents()` is inside the optional picture helper (off unless
   `ZENE_COUNT_IN_FORM_SHOT` is set) and is not an assertion.
3. **The fix is at the cause and complete.** The cause is the missing `descriptionWordings()` entry (the
   registry text was shown verbatim) plus the producer leaving `showCommandId` at `true` with an empty title.
   Every path into the form is in the callers table: the shared wording also reaches the palette, while the
   socket, MCP and `control.commands_list` still read the registry text; every other entry of the Record and
   Launcher menus keeps the documented default id foot because the shared `run()` helper is untouched. The one
   sibling flagged but not changed - **Metronome Sound and Level...** - is named under Other findings with the
   reason (a different command, a different finding).
4. **No collateral damage.** The product diff is two displayed strings and one bool on the GUI thread: no
   project file, config key, save/load path, schema, result or reversibility row changed, so every project and
   saved setting is read and written exactly as before. Nothing added is a limit or a check, so no other caller
   can be rejected by it. `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` passes
   (`logs/test-12-family-final.log`); the forms that must keep their id still show it in the same run
   (`CommandFormTest`, `CommandPaletteTest`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED runs above
   are the reproduction on this branch.
6. **Realtime, undo, commands.** Nothing new on the audio thread (no render, process or play code touched; the
   changed code runs when a form is shown, on the GUI thread). No undo step is added or changed - the wording
   and the flag are display-only, and `transport.record_options` keeps its single `addUndoStep` in
   `src/core/ControlCommandsRecordingPass.cpp:65-68`. No control command was added, removed or renamed, so
   `ControlCommandsSnapshot` is unaffected.
7. **Registration.** All three changed files are fork-new and already in `tests/fork-sources.txt`
   (`src/gui/CommandMetadata.cpp:2387`, `src/gui/RecordLaunchMenus.cpp:2461`,
   `tests/src/gui/RecordModeMenuTest.cpp:3239`); nothing was added to a manifest and no inherited file was
   changed, so `tests/upstream-modifications.txt` is untouched. `feature_check.py` passes all eight gates
   (`logs/gates-1.log`, EXIT=0, `RESULT: PASS`), including complexity and file-length ("no new item in your
   files").

## Other findings

- **Record > Metronome Sound and Level...** (`src/gui/RecordLaunchMenus.cpp:141`, command
  `transport.metronome_options`) is the same class of defect: its form keeps the `Command ID:` footer and its
  registry text (`src/core/ControlCommandsRecordTools.cpp:285-291`) names the argument keys and the dotted id
  `transport.set_metronome`. It is a different command with its own wording and was not the row the sweep
  reported, so it is left for its own fix.
- The Record menu's other form entries (**Record From the Master or a Channel...**, **Record a Workflow**'s
  siblings in the Launcher menu) also keep their id foot through the shared `run()` helper. Flipping that
  helper would change ~20 unrelated forms, so it is not done here.
