FIXED

# Cluster gui-1202-menu-window-save-memory-location-t04-e7d694fc07a6 - Save Memory Location exposed the raw command ID

Luna's GUI sweep (050/m0-train-59, severity ugly, Screenshot 8): Main menu > Window > Zene > Save Memory
Location... opened the shared command form with `Command ID: location.save` printed under its fields. The
entry's own words are the form's title, so the id was the only code-looking line in a dialog a person opened
by name.

## Verdict: REAL

- The entry's helper builds a `CommandCall` with six of its seven fields and leaves the footer flag at its
  default: `src/gui/WorkspaceMenus.cpp:63-73` as found
  (`return addCommandAction(menu, label, id, [id, args, ask, show] { return CommandCall{id, args, {}, QString(), ask, show}; });`
  - the fifth field is `ask`, the sixth `showResult`, so `showCommandId` stayed `true`).
- The footer prints the id whenever that flag is true: `src/gui/CommandForm.cpp:206-209`
  (`if (m_call.showCommandId)`, caption `tr("Command ID: %1").arg(m_call.id)`, object name `commandFormId`).
- The contract that says it should not: `include/CommandForm.h:62-66` - `showCommandId = true` is documented as
  "Off for a dialog a person opened from a menu entry that already names the command in words - its title says
  it, and an id is not a name the interface speaks (gui-1129: the launcher's Grid Size...). Every other form
  keeps its id."
- The form really opens from that entry: `location.save` declares `name` (required), `tick` and `replace`
  (`src/gui/ControlCommandsViewMemory.cpp:410-416`); the entry fixes only `replace` (`WorkspaceMenus.cpp:143`),
  so `runCommand`'s `nothingToAsk` is false and it constructs the form (`src/gui/CommandRun.cpp:133-145`), which
  `addCommandAction` reaches (`src/gui/CommandRun.cpp:147-155`).
- Reproduced in the real form before the fix by the new test - RED run below: `FAIL! ...
  'footnoteOf(form).isEmpty()' returned FALSE. (Command ID: location.save)`,
  `Loc: [../../tests/src/gui/CommandFormTest.cpp(1081)]`.

## Fix (smallest change at the cause)

`src/gui/WorkspaceMenus.cpp:63-73`:

```cpp
QAction* run(QMenu* menu, const QString& label, const QString& id, const QJsonObject& args = {}, bool ask = false, bool show = false)
{
	// gui-1202: every entry here names its command in words, so the form it opens leaves the raw id off its foot
	// (gui-1129's contract: an id is not a name the interface speaks). The form's title is the command's own name;
	// the palette, the Command Lists dialog and the socket still speak ids, where that is the point.
	return addCommandAction(menu, label, id, [id, args, ask, show] {
		CommandCall call{id, args, {}, QString(), ask, show};
		call.showCommandId = false;
		return call;
	});
}
```

The producer opts out, exactly as gui-1129's launcher entry does (`src/gui/SessionGridMenus.cpp:312-313`) and
gui-1201's two entries do (`src/gui/MenuBarExtras.cpp:111-116`, `src/gui/LibraryCommandMenus.cpp:236-240`). The
shared footer (`src/gui/CommandForm.cpp:206-209`) and the type (`include/CommandForm.h:62-66`) are untouched, so
every other form keeps its id, and the socket/palette/list surfaces that speak ids are unchanged.

### Callers and siblings checked

| Producer | Form? | Id before | Why that is right |
|---|---|---|---|
| `WorkspaceMenus.cpp:150` Save Memory Location... (`location.save`; was `:143` as found) | yes, asks `name`/`tick` | **now hidden** | the menu entry names it in words; the finding |
| `WorkspaceMenus.cpp:158` Save the Selection... (`selection.save`; was `:151` as found) | yes | **now hidden** | the other path into the same helper - the same defect, character for character |
| `WorkspaceMenus.cpp:231-232` Theme > Export / Import Theme... | yes | **now hidden** | same helper, same words on the entry |
| `WorkspaceMenus.cpp:236-239` Settings > Find a Setting... / Back Up / Restore | yes | **now hidden** | same helper, same words on the entry |
| `WorkspaceMenus.cpp:79` `report()`, `:94` `list()`, `:106` `choices()`, `:121` `replaceMenu()` | no form (`ask` false, or their own dialog) | never drawn | no `CommandForm`, so the flag cannot show |
| `src/gui/CommandListsCustom.cpp:74` "Save Here..." (`location.save`), `include/CommandListBuild.h:57-60` | yes, from the Memory Locations list | shown | the Command Lists dialog is a command surface whose rows are ids (`src/gui/CommandListDialog.cpp:267` builds each call; the row's own words are its title). Left as it is - listed under Other findings |
| `src/gui/CommandPalette.cpp:257` | yes | shown | the palette is the command surface; its detail pane prints `Command ID:` deliberately |
| `src/gui/MenuBarExtras.cpp:111-116`, `LibraryCommandMenus.cpp:236-240`, `SessionGridMenus.cpp:312-313` | yes | hidden already | the same contract, fixed by gui-1201 / gui-1129 |

`location.save` reaches a form from exactly two places in the interface: `WorkspaceMenus.cpp:143` (fixed here)
and the list dialog's extra (`CommandListsCustom.cpp:74`, deliberately a command surface). No command file, no
reversibility row, no snapshot and no manual page changed.

## Regression test

`tests/src/gui/CommandFormTest.cpp` - the file that already guards this footer contract (it holds gui-1129's Grid
Size case and gui-1201's Second Tool case). Two slots and three helpers:

- `theSaveMemoryLocationFormLeavesOutTheRawCommandId` (`:1069-1103`, its comment from `:1066`) builds the product's Window menu with the
  product's own installer (`installWorkspaceMenus` over a bar holding a Help menu, `:271-280`), finds the entry
  by its label ("Save Memory Location..."), checks it declares `location.save` and is enabled, **triggers that
  action**, and asserts on the form it opened: the title is `commandName("location.save")`, `footnoteOf()`
  (the `commandFormId` label) is empty, no label in the form contains `location.save`, the fields are `name` and
  `tick`, and `setField("name","verse")` + `collect()` still send `name: "verse"` beside the entry's fixed
  `replace: false`. The env-gated `ZENE_SAVE_LOCATION_FORM_SHOT` saves the dialog picture for the evidence run.
- `everyWordedWorkspaceEntryLeavesTheRawIdOffItsForm` (`:1108-1130`, its comment from `:1105`) holds the other six entries of the same
  helper to the rule: each is found in the real Window / Customise menu (`populateCustomiseExtras`), its
  `controlCommand` is checked, and the form it opens must have no label with its id.
- helpers `workspaceWindowMenu` (`:271-280`), `WordedEntry`/`wordedWorkspaceEntries` (`:283`, `:291-302`),
  `workspaceEntry` (`:305-309`), `rawIdLeak` (`:313-325`).

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the entry's form | new slot: title in words, no id caption, no label with the id, fields `name`/`tick`, `collect()` sends the typed name and the fixed `replace:false` |
| Normal path - every sibling of the same helper | new slot over all seven entries, each triggered in its real menu |
| Normal path - other forms keep their id | existing `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (`:997`, a default `session.set_grid` form still shows `session.set_grid`), `theResultIsShownAndAnIrreversibleCommandWarns`, `MasteringReleaseGuiTest` - all pass in this session's runs |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`); the new slots only open forms and never run the command |
| Exhaustion | not applicable: a caption's presence, no limit, count or queue |
| Reconfiguration | not applicable: `showCommandId` is a property of the call, not of saved state; no config or project data is read |
| Audio thread | not touched: `WorkspaceMenus.cpp` and `CommandForm` are UI-thread only; no render, process or play path includes them |
| Platforms | no new API: a `bool` member assignment and a `CommandCall` local; Qt 5.15 and Qt 6 both compile it, no Qt-6-only call, nothing for MSVC or macOS |

## Commands (EXIT codes copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-menu-window-save-memory-location-t04-e7d694fc07a6.r1/logs/`
(`<wt>` is this worktree, `<L>` that folder.)

| Step | Command | EXIT |
|---|---|---|
| RED build (test added, no product change) | `cmake --build build --target CommandFormTest -j4 > <L>/build-1-red.log` | 0 |
| RED run | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-1-red.log` | **8** (39 passed, 2 failed: `Command ID: location.save`, and all seven entries named) |
| GREEN build 1 (fix + `zene`) | `cmake --build build --target zene CommandFormTest -j4 > <L>/build-2-green.log` | 0 |
| GREEN run 1 | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-2-green.log` | **8** - my own `fields()` assertion was wrong (`{name}` vs `{name,tick}`), the id assertion had already passed; corrected to `{name,tick}` |
| GREEN build 2 | `cmake --build build --target CommandFormTest -j4 > <L>/build-3-green.log` | 0 |
| GREEN run 2 | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-3-green.log` | **0** (`100% tests passed out of 1`) |
| Family targets built | `cmake --build build --target GrooveMenuTest TrackManagerCpuColumnCaptureTest UpdateCheckHiddenTest TouchLayoutTest TouchWorkspaceTest TrackGripContrastTest ToolMenuAtPointerTest -j4 > <L>/build-4-family.log` | 0 |
| GREEN family | `cd build/tests && ctest -R '^(CommandFormTest\|GrooveMenuTest\|TrackManagerCpuColumnCaptureTest\|UpdateCheckHiddenTest\|TouchLayoutTest\|TouchWorkspaceTest\|TrackGripContrastTest\|ToolMenuAtPointerTest)$' --output-on-failure > <L>/test-4-family.log` | **0** (`100% tests passed out of 8`) |
| 4b diff | `git diff -- src/gui/WorkspaceMenus.cpp > <L>/fix.patch` | DIFF_EXIT=0 (20 lines) |
| 4b revert | `git apply -R <L>/fix.patch` | REVERT_EXIT=0 |
| 4b build without the fix | `cmake --build build --target zene CommandFormTest -j4 > <L>/build-5-reverted.log` | 0 |
| 4b run without the fix | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-5-reverted.log` | **8** (`FAIL!` `footnoteOf(form).isEmpty()` - `Command ID: location.save`, plus the seven-entry slot; 39 passed, 2 failed) |
| 4b reapply | `git apply <L>/fix.patch` | APPLY_EXIT=0 |
| 4b build with the fix | `cmake --build build --target zene CommandFormTest -j4 > <L>/build-6-reapplied.log` | 0 |
| 4b run with the fix | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-6-reapplied.log` | **0** (`100% tests passed out of 1`) |
| The new case alone + its picture | `cd build/tests && ZENE_SAVE_LOCATION_FORM_SHOT=<L>/shots/save-memory-location-form.png ./CommandFormTest theSaveMemoryLocationFormLeavesOutTheRawCommandId > <L>/test-7-shot.log` | **0** (3 passed, 0 failed, 0 skipped; PNG 32668 bytes) |
| GUI harness (socket) | `cd <L> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 gui-drive.py <wt>/build/zene shots > <L>/gui-2.log` | **0** (4/4 checks ok) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <L>/gates-1.log` | 0, `RESULT: PASS` (8 PASS, 0 FAIL) |
| Final rerun on the committed tree | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure > <L>/test-8-final.log` | **0** (`100% tests passed out of 1`) |
| Pre-submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1202-... > <L>/submit-1.log` and again after the docs commit (`<L>/submit-2.log`) | 0 and 0, `RESULT: PASS - submit` (5 PASS, 0 FAIL, 5 ASK answered below) |

## GUI evidence

The entry has no socket command (adding one for a bug fix is forbidden) and the offscreen platform has no
pointer, so the picture of the entry in use is the one the test takes after triggering the real `QAction` - the
same seam gui-1129 and gui-1201 used for their menu entries.

- `shots/save-memory-location-form.png` - the form Window > Zene > Save Memory Location... leaves on screen:
  fields `Name *` and `Tick`, the fixed `Replace no` shown by name, `Run` / `Cancel`, and **no**
  `Command ID: location.save` line (the footer area is empty). Driver command and EXIT in `test-7-shot.log`.
  sha256 `b6bfdd0b3d8e3057eacb3b9372355c07941e454742f6ecd4d452c327c81c3439`.
- `shots/zene-window-menu-app.png` - the real `zene` over the control socket, by `window.screenshot`: the shell
  with the Window menu in its bar, `location.list` answering (the store the entry saves into), then
  `location.save {name:"Verse", replace:false}` answered `changed:true` and `location.list` holding `Verse`
  (driver `gui-2.log`, EXIT=0). sha256 `71cbae0708f1cc37b00b76eed63c15e7550af4c01707ba30465d21f9ec39b0ba`.
  The arrange view does not draw a memory location, so there is no second, different picture to take; the
  resulting state is asserted as data.

## Self-check

Answered against the pre-submit check (`submit_check.py <wt> gui-1202-... > <L>/submit-1.log`, EXIT=0,
`RESULT: PASS - submit`, every mechanical item PASS, the five ASK items below).

- **ASK: the regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  `test-5-reverted.log` EXIT=8 (`FAIL!` `CommandFormTest::theSaveMemoryLocationFormLeavesOutTheRawCommandId()`
  `'footnoteOf(form).isEmpty()' returned FALSE. (Command ID: location.save)`,
  `Loc: [../../tests/src/gui/CommandFormTest.cpp(1081)]`, and the seven-entry slot; `Totals: 39 passed, 2 failed`);
  `test-6-reapplied.log` EXIT=0 (`100% tests passed out of 1`). The RED-first run before any product edit
  (`test-1-red.log`, EXIT=8) shows the same two failures, so the test was red before the fix existed at all.
- **ASK: the test is deterministic - no wall-clock timing, sleeps or races (name the seam or injected values).**
  No clock, sleep, timer or thread: `QAction::trigger()` runs the connected slot synchronously and `runCommand`
  creates and `show()`s the `CommandForm` inside that call (`src/gui/CommandRun.cpp:139-142`), so `formOpenedBy`
  sees the form without spinning an event loop; the seam is the product's own `installWorkspaceMenus` /
  `populateCustomiseExtras` over a local `QMenuBar`. The only values are literals (`"verse"`) and the entries'
  declarations. The picture is behind an env var and is not an assertion. (The socket *driver* sleeps 0.3 s
  before its grab to let the paint settle; it is evidence tooling, not the test, and no assertion depends on it.)
- **ASK: the fix is at the cause and complete - every caller and sibling checked and consistent.**
  The cause is the helper leaving `showCommandId` at `true`, so the helper sets it false; nothing downstream
  changed. Every other producer of `CommandCall` was enumerated (table above): the palette and the Command Lists
  dialog show ids on purpose, three menu producers were already fixed by gui-1129/gui-1201, and the four
  producers inside this file (`report`, `list`, `choices`, `replaceMenu`) never open a form. `location.save` has
  two routes into a form; the second (the list dialog's "Save Here...") is a command surface whose rows are ids
  and is left, with evidence under Other findings.
- **ASK: no collateral damage - old projects and saved data load as before, and any limit or check added does
  not hit other callers.** Only the footer flag of the calls this helper builds changes, and a flag is interface
  state, not project state: no saved file, project format or config value is read or written differently, and no
  limit or check was added. The forms that keep their id still show it in this session's runs: `CommandFormTest`
  EXIT=0 (it includes a default `session.set_grid` form at `:997` and the `formtest.units` form),
  `GrooveMenuTest`, `TouchLayoutTest`, `TouchWorkspaceTest`, `TrackGripContrastTest`, `UpdateCheckHiddenTest`,
  `TrackManagerCpuColumnCaptureTest`, `ToolMenuAtPointerTest` - `test-4-family.log` EXIT=0, 8/8.
- **ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code (file:line) or the intended contract.**
  Not applicable - the verdict is FIXED and the RED logs above are the reproduction on this branch; the positive
  evidence for the fix is `src/gui/WorkspaceMenus.cpp:68-72` (`call.showCommandId = false;`) against the
  contract at `include/CommandForm.h:62-66` and the footer at `src/gui/CommandForm.cpp:206-209`.
- **Realtime, undo, commands:** nothing new on the audio thread (no render, process or play code touched; the
  diff is a UI-thread menu lambda and a test); no undo step is involved or added; no control command was added
  or changed, so `ControlCommandsSnapshot` does not move.
- **Registration and gates:** `src/gui/WorkspaceMenus.cpp` is a fork-new file (`tests/fork-sources.txt`); the
  changed test file is inherited and now has its reason line at the end of `tests/upstream-modifications.txt`
  (the file still ends with a newline). `feature_check.py` passes all 8 gates (`gates-1.log`, EXIT=0).

## Other findings

Not fixed here - different entry points, other clusters:

- `src/gui/LayoutMenu.cpp:152-154` - "Save Layout..." builds `CommandCall{..., QMenu::tr("Save Layout"), true}`
  and leaves `showCommandId` true, so its form shows `Command ID: window.layout_save`. The same defect, a
  different menu.
- `src/gui/HelpCenter.cpp:493-494` - "Appearance..." builds `CommandCall{"window.appearance", {}, {}, QString(), true}`,
  which shows `Command ID: window.appearance` under a form titled by the command's own name.
- `src/gui/CommandListsCustom.cpp:74` - the Memory Locations dialog's "Save Here..." extra opens the same
  `location.save` form with its id at the foot. Left deliberately: that dialog's rows are command ids
  (`src/gui/CommandListDialog.cpp:267`), and changing `include/CommandListBuild.h:57-60` would change every list
  surface's row actions, which is not this finding.
