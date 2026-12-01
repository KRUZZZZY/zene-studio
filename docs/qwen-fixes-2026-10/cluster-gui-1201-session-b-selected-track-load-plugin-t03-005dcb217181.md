FIXED

# Cluster gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181 - the Selected Track load form spoke the control API

Luna's GUI sweep (050/m0-train-57, severity ugly, chunk-07): selecting a track and opening
Project Tools > Selected Track > Load a Plug-in... opened the shared command form whose instructions said
`plugin.load`, `reversible:false` and `dev-<n>`, and whose foot printed `Command ID: plugin.selected_load`.

## Verdict: REAL

Two causes, both in the producers of the dialog, both still present on this branch:

- **The instructions were the registry's own text.** `src/gui/CommandForm.cpp:103` fills the
  `commandFormAbout` label from `commandDescriptionInWords(id)`, and that function returns the registered
  description unless the id has an entry in `descriptionWordings()` (`src/gui/CommandMetadata.cpp:145-175`,
  three ids). `plugin.selected_load` had no entry, so its registered description - written for the control
  API - was shown verbatim: `src/gui/ControlCommandsPluginActions.cpp:205-210` (`"Load a device onto what is
  selected: plugin.load with the selected track ... replacing an instrument reports reversible:false.
  'device' is a dev-<n> or the stable key a binding stores. Needs an interface: the selection is one."`).
- **The entry left the id footer on.** `src/gui/LibraryCommandMenus.cpp:235` (before this change) called
  `entry(selected, "Load a Plug-in...", "plugin.selected_load", {}, true)`, and `entry()`
  (`src/gui/LibraryCommandMenus.cpp:68-75`) builds `CommandCall{id, fixed, defaults, title, ask, showResult}`
  - six fields of seven, so `showCommandId` stayed at its default `true` (`include/CommandForm.h:62-66`) and
  the foot printed `src/gui/CommandForm.cpp:204-212`'s caption. The contract it violates is written on the
  flag itself: "Off for a dialog a person opened from a menu entry that already names the command in words -
  its title says it, and an id is not a name the interface speaks (gui-1129: the launcher's Grid Size...).
  Every other form keeps its id."

Reproduced in the real dialog by the new test before any product edit - the RED run prints every term the
sweep saw:

```
FAIL!  : CommandFormTest::theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms() 'problems.isEmpty()' returned FALSE.
   (the foot shows 'Command ID: plugin.selected_load' | Command ID: plugin.selected_load | 'plugin.load' in the
   instructions | 'reversible' in the instructions | 'dev-' in the instructions)
   Loc: [../../tests/src/gui/CommandFormTest.cpp(1029)]
```

## Fix (two producers, no shared surface touched)

- `src/gui/LibraryCommandMenus.cpp:235-241` - the entry builds its own call and turns the id footer off,
  exactly as gui-1129's launcher entry (`src/gui/SessionGridMenus.cpp:313`) and gui-1201's Navigate entry
  (`src/gui/MenuBarExtras.cpp:111-116`) do:

  ```cpp
  // gui-1201: the entry names the command in words, so its form leaves the raw id off its foot (gui-1129).
  addCommandAction(selected, tr("Load a Plug-in..."), QStringLiteral("plugin.selected_load"), [] {
      CommandCall call{QStringLiteral("plugin.selected_load"), {}, {}, tr("Load a Plug-in")};
      call.showCommandId = false;
      return call;
  });
  ```

  The title stays `Load a Plug-in` (what `entry()`'s `tr(label).remove("...")` produced), the entry still
  asks, and it is still enabled by the same `hasCommand` test inside `addCommandAction`
  (`src/gui/CommandRun.cpp:147-155`).
- `src/gui/CommandMetadata.cpp:166-171` - a fourth `descriptionWordings()` entry for `plugin.selected_load`,
  the mechanism gui-1129 added for the launcher's forms: "Load a plug-in onto what is selected: an instrument
  onto the selected track, or an effect onto the selected track or mixer channel. The list beside the field
  is this build's own catalogue, by name, so nothing has to be recalled from elsewhere. A load that does not
  fit is refused with its reason. Adding an effect is one undo step; replacing an instrument may not be
  undone, and its parameter values go with it."

  The registered description is untouched, so `control.commands_list`, the MCP tool list, the help centre and
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` keep the wire terms - the test asserts that
  they still contain `plugin.load` and `reversible:false`. No command was added or removed
  (`ControlCommandsSnapshot` compares ids, and the snapshot file is unmodified).

The undo sentence is the table's own reading: `plugin.load` is `RC::Snapshot, false` with the effect branch
an exact inverse and the instrument branch not reversible (`src/core/ControlReversibilityTableSnapshot.cpp:113-124`),
and `plugin.selected_load` is `RC::NotMutating` with no write of its own
(`src/core/ControlReversibilityTableCustomisation.cpp:71-74`) - so the form shows no warning banner and the
text says "may not be undone", never "cannot".

### Callers and siblings checked

| Producer | Form? | Id footer | Wording source | Why that is right |
|---|---|---|---|---|
| `src/gui/LibraryCommandMenus.cpp:229-241` Selected Track > Load a Plug-in... | yes (`ask`) | **now hidden** | **now the wording entry** | the finding; the entry names the command in words |
| `src/gui/LibraryCommandMenus.cpp:233-234` Open Editor / Open First Effect | no (`ask` false, `src/gui/CommandRun.cpp:133-137`) | never drawn | registry text | no form, unchanged |
| `src/gui/LibraryCommandMenus.cpp:68-75` - every other `entry()` caller | unchanged | default `true` | registry text | the contract keeps the id when the form is the command surface |
| `src/gui/CommandPalette.cpp:164, 390` | yes | shown | `commandDescriptionInWords` | the palette *is* the command surface; it now reads the same prose, still printing the id on purpose |
| `src/gui/CommandListDialog.cpp:86` | list rows | ids on purpose | - | unchanged |
| `src/gui/SessionGridMenus.cpp:313`, `src/gui/MenuBarExtras.cpp:111-116` | yes | hidden already | own wording entries | same contract, already done |
| `src/gui/ControlCommandsPluginActions.cpp:214` `shortcuts.bind_plugin` | its form names a *binding*, not the load | default `true` | registry text | a different command, not reported; left alone |
| Other paths into `plugin.selected_load`: a bound key (`src/gui/PanelShortcuts.cpp:163`) and the socket | no form | - | - | they run the command, they do not show it |

`plugin.selected_load` has exactly one interface route into its form: the grep for `"Load a Plug-in..."` finds
`src/gui/LibraryCommandMenus.cpp:236` only (the key binding renders as "Load Plug-in" in `shortcuts.list`,
`src/gui/PanelShortcuts.cpp:163`). No reversibility row, schema, result or command registration changed.

## Regression test

`tests/src/gui/CommandFormTest.cpp:1006-1043`, `theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` (the
file that already guards this footer/about contract, including gui-1129's Grid Size case and gui-1201's Second
Tool case above it), with the helper `wireTermsOf` (`:249-265`).

It builds the real Project menu with `LibraryCommandMenus::populateProject` on a `QMenu`, finds the Selected
Track entry by its label, checks it carries `plugin.selected_load` and is enabled, **triggers that action**, and
asserts on the form it opened:

- `windowTitle() == "Load a Plug-in"`;
- `wireTermsOf(form)` is empty: no `commandFormId` caption and no label with `plugin.selected_load`; and in the
  instructions no `plugin.load`, no `plugin.selected_load`, no `reversible`, no `dev-`, no `::`, no `()`, no
  backtick and no snake_case word;
- the registry's own description still contains `plugin.load` and `reversible:false` (the agent surface is not
  weakened);
- the instructions still say what the load does (`plug-in`) and what it costs (`undo`), and the form still has
  its one field, `device`;
- `ZENE_SELECTED_LOAD_FORM_SHOT` (env-gated, not an assertion) saves the dialog picture.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the entry's form | new test: title, prose instructions, no id footer/label, field `device` |
| Normal path - other forms keep their id and their registry text | `CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (default `session.set_grid` form, `sample.generate` equal to its description), `theResultIsShownAndAnIrreversibleCommandWarns`, `MasteringChoicesGuiTest`, `DevicePanelTest` - all in the family run |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`); the new test reads the form the entry opens and does not run it. `plugin.selected_load`'s typed refusals stay `PluginShortcutsTest`'s and `tests/control-plugin-shortcuts.py`'s |
| Exhaustion | not applicable: static text and a bool flag, no count, bound or resource |
| Reconfiguration | not applicable: the wording is registration-time data and `showCommandId` is a property of the call; no config or project data is read |
| Audio thread | not touched: both files are GUI-thread menu/metadata code; nothing was added to a render, process or play path |
| Platforms | no new API: a `QHash` entry of `QT_TRANSLATE_NOOP` strings and a `CommandCall` local with a `bool` assignment. Qt 5.15 and Qt 6 compile it (no Qt-6-only call) |

## Commands (EXIT codes copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181.r1/logs/`

| Step | Command | EXIT | log |
|---|---|---:|---|
| RED build (test only, product unfixed) | `cmake --build build --target CommandFormTest -j4` | 0 | `build-1-red.log` |
| RED run, first form of the test | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | **8** | `test-1-red.log` |
| RED build after the test was restructured to report every term at once | `cmake --build build --target CommandFormTest -j4` | 0 | `build-2-red.log` |
| RED run | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | **8** | `test-2-red.log` |
| GREEN build | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-3-green.log` |
| GREEN run | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | **0** | `test-3-green.log` |
| the new case alone + its picture | `cd build/tests && ZENE_SELECTED_LOAD_FORM_SHOT=<logs>/shots/selected-load-form.png ./CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` | **0** (3 passed, 0 failed, 0 skipped) | `test-4-newcase-shot.log` |
| family build | `cmake --build build --target LibraryMenusTest CommandPaletteTest PluginShortcutsTest MasteringChoicesGuiTest DevicePanelTest -j4` | 0 | `build-4-family.log` |
| family run | `cd build/tests && ctest -R '^(CommandFormTest\|LibraryMenusTest\|CommandPaletteTest\|PluginShortcutsTest\|MasteringChoicesGuiTest\|DevicePanelTest)$' --output-on-failure` | **0** (6/6) | `test-5-family.log` |
| 4b diff | `git diff -- src/gui/CommandMetadata.cpp src/gui/LibraryCommandMenus.cpp > <logs>/fix.patch` | 0 | `fix.patch` |
| 4b revert | `git apply -R <logs>/fix.patch` | 0 | `step4b.log` |
| 4b build without the fix | `cmake --build build --target zene CommandFormTest -j4` | 0 (rebuilt both objects) | `build-5-reverted.log` |
| 4b run without the fix | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | **8** (same `FAIL!`, all five terms, `CommandFormTest.cpp(1029)`) | `test-6-reverted.log` |
| 4b reapply | `git apply <logs>/fix.patch` | 0 | `step4b.log` |
| 4b build with the fix | `cmake --build build --target zene CommandFormTest -j4` | 0 | `build-6-reapplied.log` |
| 4b run with the fix | `cd build/tests && ctest -R '^CommandFormTest$' --output-on-failure` | **0** | `test-7-reapplied.log` |
| 4b the case alone | `cd build/tests && ./CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` | **0** (3 passed) | `test-8-reapplied-case.log` |
| the command id surface | `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure` | **0** (1/1) | `test-9-snapshot.log` |
| GUI harness (socket) | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 <logs>/gui-drive.py <wt>/build/zene <logs>/shots <wt>/tests` | **0** (5/5 checks ok) | `gui-1.log` |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py .` | 0, `RESULT: PASS` (8 PASS, 0 FAIL) | `gates-1.log`, then `gates-2.log` after the registration line |

`<wt>` is this worktree; `<logs>` is the log folder above.

## GUI evidence

The entry has no socket command (adding one for a bug fix is forbidden) and the offscreen platform has no
pointer, so the picture of the entry in use is the one the test takes after triggering the real `QAction` -
the seam gui-1129 and the Second Tool fix used.

- `logs/shots/selected-load-form.png` (24497 bytes, sha256
  `a43513dbe7fa9f15cdd385b532ae6a7994f4b6c29ae960097246be641be33dbb`) - the form the Selected Track entry
  opens, driven by `QAction::trigger()` in `test-4-newcase-shot.log` (EXIT=0): the prose instructions, the
  `Device *` catalogue picker, `Required.`, `Run`/`Cancel`, and **no** `Command ID: plugin.selected_load` foot.
- `logs/shots/zene-selected-track-load.png` (155049 bytes, sha256
  `9420d1d3f53e229911ec53edd55ed6ee42efd0546e732a812197ed453571b5a5`) - the real `zene` over the control
  socket (`gui-1.log`, EXIT=0), screenshot by `window.screenshot`: the arrange shell the Selected Track menu
  lives in, with a track added and selected (`window.select`), after the command the entry runs
  (`plugin.selected_load`, reply `target == the selected track`) loaded a device onto it.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `test-6-reverted.log`
  EXIT=8 (`FAIL!` at `CommandFormTest.cpp(1029)`, `Totals: 38 passed, 1 failed, 0 skipped`);
  `test-7-reapplied.log` EXIT=0, and the case alone EXIT=0 (`test-8-reapplied-case.log`, 3 passed). The
  RED-first runs before any product edit (`test-1-red.log` EXIT=8, `test-2-red.log` EXIT=8) show the same
  failure.
- **The test is deterministic.** No clock, sleep, timer or thread: `QAction::trigger()` runs the connected
  slot synchronously and `runCommand` constructs and `show()`s the `CommandForm` inside it
  (`src/gui/CommandRun.cpp:133-141`), so `formOpenedBy` sees it without spinning an event loop. The only
  inputs are literals; the device combo is empty in this process (`plugin-scan: 0 plugin(s)` in the log) and
  nothing depends on the catalogue. The picture is behind an env var and is not an assertion.
- **The fix is at the cause and complete.** Both producers are the ones the finding names: the entry's
  `showCommandId` (`:235-241`) and the form's wording (`CommandMetadata.cpp:166-171`). Every other `entry()`
  caller and every other `CommandCall` producer is listed above and keeps the documented default; the shared
  footer and the flag's type are untouched, so the palette and the Command Lists dialog still print ids. The
  entry has exactly one route into this form.
- **No collateral damage; old projects and saved data load exactly as before.** The diff is a menu entry and a
  displayed string on the GUI thread: no project file, config key, save/load path, schema or reversibility row
  changed, so every project and every saved setting is read and written as it was. The command id, its args and its
  result are untouched, so `commands_snapshot.json` is byte-identical and `ControlCommandsSnapshot` still passes
  (`test-9-snapshot.log`, EXIT=0, 1/1).
  Nothing added is a limit or a check, so no other caller can be rejected by it. `git status` after the commit lists
  nothing; the commit holds exactly five files (the two product files, the test, the registration list, this report).
  The forms that must keep their id still show it in this session's family run: `CommandFormTest` EXIT=0,
  `MasteringChoicesGuiTest` EXIT=0, `DevicePanelTest` EXIT=0, `CommandPaletteTest` EXIT=0 (`test-5-family.log`).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED logs above
  (`test-1-red.log`, `test-2-red.log`, `test-6-reverted.log`, each EXIT=8) are the reproduction on this branch.
- **Realtime, undo, commands.** Nothing new on the audio thread (no render, process or play code touched).
  No undo step is added or changed by this fix; the wording describes the pre-existing `plugin.load` record.
  No control command was added or removed, and `ControlCommandsSnapshot` is unaffected (ids only; the file is
  unmodified).
- **Registration.** Both product files are fork-new (`tests/fork-sources.txt`); the changed inherited test file
  has its reason line on the last line of `tests/upstream-modifications.txt` (file ends with a newline).
  `feature_check.py` passes all 8 gates: `gates-1.log` and `gates-2.log`, EXIT=0, `RESULT: PASS`.

## Other findings

- `src/gui/ControlCommandsPluginActions.cpp:130` - `plugin.selected_load`'s `NotFound` refusal says
  "no device '%1' in this build's catalogue (plugin.list names them)". It only appears after a run, not in the
  form a person opens, so it is outside this finding; it names a command id in a refusal a person can read, and
  is worth a separate look.
- `src/gui/CommandFormFields.cpp:206` - the reference pickers' placeholder is "Choose from the list, or
  type an ID", which nudges a person toward identifiers in every form. Shared by many forms, not this finding.
