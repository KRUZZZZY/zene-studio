FIXED

# Cluster gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181 - the Selected Track load form spoke the control API

Luna's GUI sweep (050/m0-train-57, severity ugly, chunk-07): selecting a track and opening
Project Tools > Selected Track > Load a Plug-in... opened the shared command form whose instructions said
`plugin.load`, `reversible:false` and `dev-<n>`, and whose foot printed `Command ID: plugin.selected_load`.

## Verdict: REAL

Both causes are still visible in the code at the base this branch forks from, and both are reproduced in
this session's RED run (the failure text names every term the sweep saw):

- **The instructions were the registry's own text.** `src/gui/CommandForm.cpp:100-104` fills the
  `commandFormAbout` label from `commandDescriptionInWords(id)`, and that function returns the registered
  description unless the id has an entry in `descriptionWordings()` (`src/gui/CommandMetadata.cpp:145-175`).
  `plugin.selected_load` had no entry, so its registered description - written for the control API - was
  shown verbatim: `src/gui/ControlCommandsPluginActions.cpp:205-210` ("Load a device onto what is selected:
  plugin.load with the selected track ... replacing an instrument reports reversible:false. 'device' is a
  dev-<n> or the stable key a binding stores. Needs an interface: the selection is one.").
- **The entry left the id footer on.** The old entry called
  `entry(selected, "Load a Plug-in...", "plugin.selected_load", {}, true)`, and `entry()`
  (`src/gui/LibraryCommandMenus.cpp:68-75`) builds `CommandCall{id, fixed, defaults, title, ask, showResult}`
  - six fields of seven, so `showCommandId` stayed at its default `true` (`include/CommandForm.h:60-66`) and
  the foot printed `src/gui/CommandForm.cpp:206-212`'s caption. The contract it violates is written on the
  flag itself: "Off for a dialog a person opened from a menu entry that already names the command in words -
  its title says it, and an id is not a name the interface speaks (gui-1129: the launcher's Grid Size...).
  Every other form keeps its id."

RED evidence, this session (`test-11-red-alias.log`, EXIT=8):

```
FAIL!  : CommandFormTest::theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms() 'problems.isEmpty()' returned FALSE.
   (the foot shows 'Command ID: plugin.selected_load' | Command ID: plugin.selected_load | 'plugin.load' in the
   instructions | 'reversible' in the instructions | 'dev-' in the instructions)
   Loc: [../../tests/src/gui/CommandFormTest.cpp(1029)]
```

## Fix (committed in f056e486ed, re-verified in full this session)

- `src/gui/LibraryCommandMenus.cpp:235-240` - the entry builds its own call and turns the id footer off,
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
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` keep the wire terms - the regression asserts
  they still contain `plugin.load` and `reversible:false`. No command was added or removed
  (`ControlCommandsSnapshot` passes, and the snapshot file is unmodified).

The undo sentence is the reversibility table's own reading: `plugin.load` is `RC::Snapshot, false` with the
effect branch an exact inverse and the instrument branch not reversible
(`src/core/ControlReversibilityTableSnapshot.cpp:113-124`), and `plugin.selected_load` is `RC::NotMutating`
with no write of its own (`src/core/ControlReversibilityTableCustomisation.cpp:71-74`) - so the form shows no
warning banner and the text says "may not be undone", never "cannot".

### Callers and siblings checked

| Producer | Form? | Id footer | Wording source | Why that is right |
|---|---|---|---|---|
| `src/gui/LibraryCommandMenus.cpp:235-240` Selected Track > Load a Plug-in... | yes (`ask`) | **now hidden** | **now the wording entry** | the finding; the entry names the command in words |
| `src/gui/LibraryCommandMenus.cpp:233-234` Open Editor / Open First Effect | no (`ask` false, `src/gui/CommandRun.cpp:133-137`) | never drawn | registry text | no form, unchanged |
| `src/gui/LibraryCommandMenus.cpp:68-75` - every other `entry()` caller | unchanged | default `true` | registry text | the contract keeps the id when the form is the command surface |
| `src/gui/CommandPalette.cpp:164, 390` | yes | shown | `commandDescriptionInWords` | the palette *is* the command surface; it now reads the same prose, still printing the id on purpose |
| `src/gui/CommandListDialog.cpp:86` | list rows | ids on purpose | - | unchanged |
| `src/gui/SessionGridMenus.cpp:313`, `src/gui/MenuBarExtras.cpp:111-116` | yes | hidden already | own wording entries | same contract, already done |
| `src/gui/ControlCommandsPluginActions.cpp:214` `shortcuts.bind_plugin` | its form names a *binding*, not the load | default `true` | registry text | a different command, not reported; left alone |
| Other paths into `plugin.selected_load`: a bound key (`src/gui/PanelShortcuts.cpp:163`) and the socket | no form | - | - | they run the command, they do not show it |

`plugin.selected_load` has exactly one interface route into its form: the grep for `"Load a Plug-in..."`
finds `src/gui/LibraryCommandMenus.cpp:236` only (the key binding renders as "Load Plug-in" in
`shortcuts.list`, `src/gui/PanelShortcuts.cpp:163`). No reversibility row, schema, result or command
registration changed.

## Regression test and the ctest entry the negative control can see

`tests/src/gui/CommandFormTest.cpp:1006-1043`,
`theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` (the file that already guards this footer/about
contract, including gui-1129's Grid Size case and gui-1201's Second Tool case above it), with the helper
`wireTermsOf` (`:249-265`). It builds the real Project menu with `LibraryCommandMenus::populateProject` on a
`QMenu`, finds the Selected Track entry by its label, checks it carries `plugin.selected_load` and is enabled,
**triggers that action**, and asserts on the form it opened:

- `windowTitle() == "Load a Plug-in"`;
- `wireTermsOf(form)` is empty: no `commandFormId` caption and no label with `plugin.selected_load`; and in the
  instructions no `plugin.load`, no `plugin.selected_load`, no `reversible`, no `dev-`, no `::`, no `()`, no
  backtick and no snake_case word;
- the registry's own description still contains `plugin.load` and `reversible:false` (the agent surface is not
  weakened);
- the instructions still say what the load does (`plug-in`) and what it costs (`undo`), and the form still has
  its one field, `device`;
- `ZENE_SELECTED_LOAD_FORM_SHOT` (env-gated, not an assertion) saves the dialog picture.

**Why this session changed `tests/CMakeLists.txt`.** The mechanical negative control (`qwen/negctl.py`) reads
the test names out of `ctest -N` with the pattern `Test #<n>: (\S+)`, and ctest right-aligns the number: the
`CommandFormTest` entry prints as `  Test  #630:` - two spaces, below 1000 - so the pattern does not match and
the control cannot judge the regression. Reproduced this session with the control's own code
(`logs/negctl-repro-1.log`): `matched ctest tests: ['ControlCommandsSnapshot']`, verdict
`ok: false, "ControlCommandsSnapshot PASS with the product change reverted - they do not prove the fix"` (the
only name it could read was the python snapshot test the previous report also mentions). The repository already
solves this by registering a judging ctest last (`tests/CMakeLists.txt:2211-2216`, "A test the control cannot
see is a test the control cannot judge"), so the end of `tests/CMakeLists.txt` now carries:

```cmake
add_test(NAME SelectedTrackLoadFormTest COMMAND CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms)
set_tests_properties(SelectedTrackLoadFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
```

It registers last, so ctest prints `  Test #1112: SelectedTrackLoadFormTest` (one space, visible to the
control), and the command names the function, so exactly this case runs - no second source file, no duplicated
setup, and no other test's number moves.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the entry's form | regression (`SelectedTrackLoadFormTest`): title, prose instructions, no id footer/label, field `device` |
| Normal path - other forms keep their id and their registry text | `CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (default `session.set_grid` form, `sample.generate` equal to its description), `theResultIsShownAndAnIrreversibleCommandWarns`, `MasteringChoicesGuiTest`, `DevicePanelTest`, `CommandPaletteTest` - all in the family run |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`); the regression reads the form the entry opens and does not run it. `plugin.selected_load`'s typed refusals stay `PluginShortcutsTest`'s and `tests/control-plugin-shortcuts.py`'s |
| Exhaustion | not applicable: static text and a bool flag, no count, bound or resource |
| Reconfiguration | not applicable: the wording is registration-time data and `showCommandId` is a property of the call; no config or project data is read |
| Audio-thread constraints | none: no render, process or play code touched; the changed code runs when a menu is built or a form is shown, on the GUI thread |
| Supported-platform build | Qt 5/6 neutral: `QStringLiteral`, `tr`, a `QHash` entry and an aggregate `CommandCall`; no Qt-6-only API, no platform branch |

## Commands and exit codes (all run this session, logs in `.../gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181.r1/logs/`)

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `cmake --build build --target zene CommandFormTest -- -j4` (reconfigure for the new ctest entry) | 0 | `build-7-reconfigure.log` |
| 2 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (GREEN, fix in place) | 0 | `test-10-green-alias.log` |
| 3 | `git diff 697aa92bb..HEAD -- src/gui/CommandMetadata.cpp src/gui/LibraryCommandMenus.cpp > .../logs/fix.patch` | 0 | `fix.patch` (35 lines) |
| 4 | `git apply -R .../logs/fix.patch` | 0 | - |
| 5 | `cmake --build build --target zene CommandFormTest -- -j4` (RED build) | 0 | `build-8-red.log` |
| 6 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (RED) | **8** | `test-11-red-alias.log` |
| 7 | `git apply .../logs/fix.patch` | 0 | - |
| 8 | `cmake --build build --target zene CommandFormTest -- -j4` (restored) | 0 | `build-9-restored.log` |
| 9 | `cd build/tests && ctest -R '^SelectedTrackLoadFormTest$' --output-on-failure` (GREEN) | 0 | `test-12-restored-alias.log` |
| 10 | `cd build/tests && ctest -R '^(CommandFormTest\|SelectedTrackLoadFormTest\|MasteringChoicesGuiTest\|DevicePanelTest\|CommandPaletteTest)$' --output-on-failure` | 0 | `test-13-family.log` (5/5 passed) |
| 11 | `cd build/tests && ctest -R '^ControlCommandsSnapshot$' --output-on-failure` | 0 | `test-14-snapshot.log` |
| 12 | `cd build/tests && ZENE_SELECTED_LOAD_FORM_SHOT=.../shots/selected-load-form-2.png ./CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms` | 0 | `test-15-form-shot.log` |
| 13 | `cd .../logs && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 gui-drive.py <wt>/build/zene <logs>/shots <wt>/tests` | 0 | `gui-2.log` (5/5 checks) |

The RED and GREEN runs are the same ctest command on the same binary with and without the product diff, so the
only variable is the fix: step 6 fails on `problems.isEmpty()` naming every wire term, step 9 passes.

## Self-check (answers to submit_check's ASK items)

- **The regression test FAILS with the product change reverted and PASSES with it.** Step 6 above:
  `ctest -R '^SelectedTrackLoadFormTest$'` EXIT=8 with `logs/fix.patch` reversed (the `FAIL!` text quoted
  under *Verdict*), step 9: EXIT=0 after `git apply logs/fix.patch`. Both builds are logged
  (`build-8-red.log`, `build-9-restored.log`, each EXIT=0) so the failure is a test failure, not a build
  failure.
- **The test is deterministic.** No clock, sleep, timer or thread: `QAction::trigger()` runs the connected slot
  synchronously and `runCommand` constructs and `show()`s the `CommandForm` inside it
  (`src/gui/CommandRun.cpp:133-141`), so `formOpenedBy` sees it without spinning an event loop. The only
  inputs are literals; the device combo is empty in this process and nothing depends on the catalogue. The
  picture is behind an env var and is not an assertion.
- **The fix is at the cause and complete.** Both producers are the ones the finding names: the entry's
  `showCommandId` (`:235-240`) and the form's wording (`CommandMetadata.cpp:166-171`). Every other `entry()`
  caller and every other `CommandCall` producer is listed above and keeps the documented default; the shared
  footer and the flag's type are untouched, so the palette and the Command Lists dialog still print ids. The
  entry has exactly one route into this form. This session added only the judging ctest entry, which changes no
  product code.
- **No collateral damage; old projects and saved data load exactly as before.** The product diff is a menu
  entry and a displayed string on the GUI thread: no project file, config key, save/load path, schema or
  reversibility row changed, so every project and every saved setting is read and written as it was. The
  command id, its args and its result are untouched, so `commands_snapshot.json` is byte-identical and
  `ControlCommandsSnapshot` still passes (`test-14-snapshot.log`, EXIT=0). Nothing added is a limit or a check,
  so no other caller can be rejected by it. The forms that must keep their id still show it in this session's
  family run (`test-13-family.log`, EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED logs above
  (`test-11-red-alias.log`, EXIT=8) are the reproduction on this branch.
- **Realtime, undo, commands.** Nothing new on the audio thread (no render, process or play code touched). No
  undo step is added or changed by this fix; the wording describes the pre-existing `plugin.load` record. No
  control command was added or removed, and `ControlCommandsSnapshot` is unaffected.
- **Registration.** Both product files are fork-new (`tests/fork-sources.txt`); the changed inherited test file
  has its reason line on the last line of `tests/upstream-modifications.txt` (file ends with a newline). The new
  ctest entry lives in `tests/CMakeLists.txt`, which the upstream-divergence gate admits as a file under
  `tests/`. `feature_check.py` passes all 8 gates (see below).

## GUI evidence for the changed entry point

- `shots/selected-load-form-2.png`, sha256 `a43513dbe7fa9f15cdd385b532ae6a7994f4b6c29ae960097246be641be33dbb` -
  the form the real `Selected Track > Load a Plug-in...` QAction leaves on screen, captured inside the
  regression run (step 12, EXIT=0) after `action->trigger()`, i.e. the driven interaction and the state it
  leaves. It is a `QWidget::grab()` rather than the socket's `window.screenshot` because that command refuses
  without a main window: its handler asks `mainWindow()` and returns `noInterface` when it is null
  (`src/gui/ControlCommandsShell.cpp:406-407`), and a widget test has no `MainWindow`.
- `shots/zene-selected-track-load.png`, sha256
  `9420d1d3f53e229911ec53edd55ed6ee42efd0546e732a812197ed453571b5a5` - the real `zene`, driven over the control
  socket by `gui-drive.py` (step 13, EXIT=0, 5/5 checks), captured by the socket's own `window.screenshot`: a
  track added and selected, then the command this entry runs (`plugin.selected_load`) loading a device onto it.
  No socket command clicks a menu, and adding one for a bug fix is forbidden, so the two pictures are the
  entry's own rendering and the app it lives in; the assertion that the form no longer speaks the control API
  is the regression itself.

## Gates and completion check

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `gates-4.log`,
  `GATE_EXIT=0`, `RESULT: PASS` (8 PASS, 0 FAIL: fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity, file-length).
- The mechanical negative control (`qwen/negctl.py` `prove()`, run with the check's own inputs at
  `7f208d09`) - `negctl-repro-2.log`: `ok: true`,
  `"ControlCommandsSnapshot, SelectedTrackLoadFormTest: they fail without it (rc 8) and pass with it"`,
  `status` clean before and after. The same driver on the state this session inherited returned `ok: false`
  because it could only see the python snapshot test (`negctl-repro-1.log`).
- `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1201-session-b-selected-track-load-plugin-t03-005dcb217181`
  - `submit-5.log`, `SUBMIT_EXIT=0`, `RESULT: PASS - submit` (5 PASS, 0 FAIL).

## Other findings

- `src/gui/ControlCommandsPluginActions.cpp:130` - `plugin.selected_load`'s `NotFound` refusal says
  "no device '%1' in this build's catalogue (plugin.list names them)". It only appears after a run, not in the
  form a person opens, so it is outside this finding; it names a command id in a refusal a person can read, and
  is worth a separate look.
- `src/gui/CommandFormFields.cpp:206` - the reference pickers' placeholder is "Choose from the list, or type an
  ID", which nudges a person toward identifiers in every form. Shared by many forms, not this finding.
- The harness's negative control (`qwen/negctl.py:listed_tests`) cannot read any ctest numbered below 1000 out
  of `ctest -N`, because ctest right-aligns the number. This worktree works around it with a judging entry
  registered last, as the repository already does elsewhere; the parser itself is outside the worktree and was
  not touched.
