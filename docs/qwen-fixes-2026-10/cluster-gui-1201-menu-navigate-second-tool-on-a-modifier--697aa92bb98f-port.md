FIXED

# Cluster gui-1201-menu-navigate-second-tool-on-a-modifier--697aa92bb98f-port - the Second Tool form printed an internal preference key

Luna's patrol on the port line (`Port: Modifier tool form exposes an internal preference key`). Main menu > Navigate >
Second Tool on a Modifier Key... opens the shared command form, and its About line read the registry's own text
verbatim, including `A preference (config ui/modifiertools); none by default.` The earlier round of this cluster
(commit `26039ca36e`, carried on this branch) took the raw `Command ID: arrangement.modifier_tools` caption off the
foot; the preference key stayed in the instructions.

This is the port of the fix that already exists in the source lane as commit `b736f5b25c`
(`fix(gui-1201): the Second Tool form says its bindings in words, not by config key`), whose report is
`docs/qwen-fixes-2026-10/cluster-gui-1201-menu-navigate-second-tool-on-a-modifier--697aa92bb98f.md` on that lane.
This branch did not have it: the RED run below is this branch's own reproduction, before any product edit.

## Verdict: REAL

- **The text the form shows is the registry's.** `src/gui/ModifierTools.cpp:167-173` registers
  `arrangement.modifier_tools`; the description at `:170` is
  `"... An empty name unbinds the key. A preference (config ui/modifiertools); none by default. Reports the bindings."`
  - and that key is real: the same file reads and writes it at `src/gui/ModifierTools.cpp:136` (`ConfigManager` `ui`
  / `modifiertools`) and `:149`.
- **The form prints that description without rewording it.** `src/gui/CommandForm.cpp:103` builds the
  `commandFormAbout` label from `commandDescriptionInWords(m_call.id)`, and `src/gui/CommandMetadata.cpp:388-391`
  returns the registered description unless the id has an entry in `descriptionWordings()`
  (`src/gui/CommandMetadata.cpp:145`). Before this change that hash had no entry for `arrangement.modifier_tools`.
- **The entry that opens it** is `src/gui/MenuBarExtras.cpp:111-116` (worded title, `ask` on, three free string
  fields), so `runCommand` opens a `CommandForm` - the dialog a person opened by name.
- **Reproduced in this session, before any product edit** (`logs/test-1-red.log`, EXIT=8):

  ```
  FAIL!  : CommandFormTest::theSecondToolFormNamesItselfWithoutTheRawCommandId() '!about.contains(QStringLiteral("ui/modifiertools"))' returned FALSE. (Bind a second arranger tool to a modifier key: ... An empty name unbinds the key. A preference (config ui/modifiertools); none by default. Reports the bindings.)
     Loc: [../../tests/src/gui/CommandFormTest.cpp(1051)]
  ```

## Fix (smallest change at the cause, ported from the source lane)

`src/gui/CommandMetadata.cpp`:

- `:141-144` - the doc comment of `descriptionWordings()` now names the third kind of script wording it carries:
  "... the id of the command that follows on, the preference key it is stored under."
- `:166-171` - one more entry, beside the three the source lane and the sibling gui-1201 clusters already added:

  ```cpp
  {QStringLiteral("arrangement.modifier_tools"), QT_TRANSLATE_NOOP("CommandMetadata",
      "Bind a second arranger tool to a modifier key: while Alt, Ctrl or Shift is held over the arranger, "
      "its tool is the one you name (draw, knife, select, range, audition, zoom, smart), and letting go "
      "puts the previous tool back. An empty name unbinds the key. The bindings are remembered as a "
      "preference, and none are bound until you set one. Reports the bindings.")},
  ```

The registry text is untouched, so `control.commands_list`, MCP, the help centre and
`tools/mcp-zene-control/zene_control/commands_snapshot.json:470` keep `ui/modifiertools` and the snapshot canary does
not move (asserted at `tests/src/gui/CommandFormTest.cpp:1049`).

### Callers and siblings checked

| Surface | Reads | Why it is right |
|---|---|---|
| the form's About line, `src/gui/CommandForm.cpp:103` | `commandDescriptionInWords` | the finding: a person's dialog reads in words |
| the command palette's detail line, `src/gui/CommandPalette.cpp:164` | `commandDescriptionInWords` | same seam, same words - the test asserts the two strings are equal (`CommandFormTest.cpp:1055`), so a palette search cannot show the key either |
| `control.commands_list`, MCP, the help centre | `ControlCommand::description` (`src/gui/CommandMetadata.cpp:377-381`) | the agent surface keeps the key and the route; asserted unchanged |
| the footer caption, `src/gui/CommandForm.cpp:206-212` | `CommandCall::showCommandId` | untouched; the earlier round already turned it off for this entry (`src/gui/MenuBarExtras.cpp:112-115`) |
| the four existing wordings (`session.set_scene`, `session.set_slot`, `session.set_grid`, `plugin.selected_load`, `rack.layer_zone_set`, `mixer.send_to`) | `descriptionWordings()` | untouched, and their own forms still read as before (`CommandFormTest` 41/41, `InstrumentSetupUiTest`, `MasteringReleaseGuiTest` in the family run) |
| `data/manual/index.html:210` | hand-written manual text | it already describes the feature without naming the key, so nothing to change |

No other route to this form exists: `Second Tool on a Modifier Key` appears only in `src/gui/MenuBarExtras.cpp:111`
and `data/manual/index.html:210`, and no command opens a command form (`window.command_form` does not exist - making
forms drivable is a product decision with its own canary update).

## Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| normal path - the entry's form | `CommandFormTest::theSecondToolFormNamesItselfWithoutTheRawCommandId`: triggers the real Navigate `QAction`, then asserts the About line has no `ui/modifiertools` and no `config `, still says `preference`, and equals `commandDescriptionInWords()` |
| normal path - the agent text keeps the key | same test: `command->description.contains("ui/modifiertools")` |
| normal path - the other forms keep their text | family run: `CommandFormTest` (its `session.*`, `plugin.selected_load` and default-form cases), `CommandPaletteTest`, `InstrumentSetupUiTest`, `MasteringReleaseGuiTest` |
| failure path | not applicable: a wording lookup has no refusal path; a command that refuses still keeps its form open (`CommandForm::accept`, untouched) |
| exhaustion | not applicable: a `QHash` lookup of one id, no limit or count |
| reconfiguration | a wording is a compile-time table, not saved state; no config or project data is read or written by the change |
| audio thread | not touched: `CommandMetadata.cpp` and the test are UI-thread only; the diff adds no code inside any render, process or play function |
| supported platforms | no new API: a `QT_TRANSLATE_NOOP` table entry and `QString` comparisons; Qt 5.15 and Qt 6 both compile it (the same macro and shape as the neighbouring entries) |

## Regression test

`tests/src/gui/CommandFormTest.cpp:1045-1055` extends the file's existing footer test (the same case the earlier round
of this cluster added, and the one the source-lane fix extended): after it has triggered the real Navigate action and
checked the foot, it asserts the About text is the worded one and that the registry text still names the key:

```cpp
const ControlCommand* command = ControlRegistry::instance()->command(QStringLiteral("arrangement.modifier_tools"));
QVERIFY(command != nullptr);
QVERIFY2(command->description.contains(QStringLiteral("ui/modifiertools")), qPrintable(command->description));
const QString about = aboutOf(form);
QVERIFY2(!about.contains(QStringLiteral("ui/modifiertools")), qPrintable(about));
QVERIFY2(!about.contains(QStringLiteral("config ")), qPrintable(about));
QVERIFY2(about.contains(QStringLiteral("preference")), qPrintable(about));
QCOMPARE(commandDescriptionInWords(QStringLiteral("arrangement.modifier_tools")), about);
```

Deterministic: `QAction::trigger()` runs the connected slot synchronously and `runCommand` creates and `show()`s the
`CommandForm` inside that call (`src/gui/CommandRun.cpp:144-147`), so no event loop is spun and no clock, sleep or
thread is involved. The only values are literals.

## Commands and EXIT codes (copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-menu-navigate-second-tool-on-a-modifier--697aa92bb98f-port.r2/logs/`

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build <wt>/build --target CommandFormTest -j4 > logs/build-1-red.log` | 0 |
| RED run | `cd <wt>/build/tests && ctest -R '^CommandFormTest$' --output-on-failure > logs/test-1-red.log` | **8** (41 passed, 1 failed: `ui/modifiertools` in the About text, `CommandFormTest.cpp(1051)`) |
| GREEN build | `cmake --build <wt>/build --target zene CommandFormTest -j4 > logs/build-2-green.log` | 0 |
| GREEN run | `cd <wt>/build/tests && ctest -R '^CommandFormTest$' --output-on-failure > logs/test-2-green.log` | **0** (1/1) |
| family build | `cmake --build <wt>/build --target CommandPaletteTest InstrumentSetupUiTest MasteringReleaseGuiTest SessionGridViewTest ToolMenuAtPointerTest -j4 > logs/build-3-family.log` | 0 |
| family run | `cd <wt>/build/tests && ctest -R '^(CommandFormTest\|InstrumentSetupUiTest\|MasteringReleaseGuiTest\|SessionGridViewTest\|ToolMenuAtPointerTest\|CommandPaletteTest)$' --output-on-failure > logs/test-3-family.log` | **0** (6/6) |
| 4b diff | `git diff -- src/gui/CommandMetadata.cpp > logs/fix.patch` | DIFF_EXIT=0 (29 lines) |
| 4b revert | `git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| 4b build without the fix | `cmake --build <wt>/build --target zene CommandFormTest -j4 > logs/build-4-reverted.log` | 0 |
| 4b run without the fix | `cd <wt>/build/tests && ctest -R '^CommandFormTest$' --output-on-failure > logs/test-4-reverted.log` | **8** (41 passed, 1 failed: same `FAIL!`, `CommandFormTest.cpp(1051)`) |
| 4b reapply | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| 4b build with the fix | `cmake --build <wt>/build --target zene CommandFormTest -j4 > logs/build-5-reapplied.log` | 0 |
| 4b run with the fix | `cd <wt>/build/tests && ctest -R '^CommandFormTest$' --output-on-failure > logs/test-5-reapplied.log` | **0** (1/1) |
| the new case alone + the picture | `cd <wt>/build/tests && ZENE_SECOND_TOOL_FORM_SHOT=<logs>/shots/second-tool-form.png ./CommandFormTest theSecondToolFormNamesItselfWithoutTheRawCommandId > logs/test-6-shot.log` | **0** (3 passed, 0 failed, 0 skipped; PNG 28884 bytes) |
| GUI harness (control socket) | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 <logs>/gui-drive.py <wt>/build/zene <logs>/shots <wt>/tests > logs/gui-1.log` | **0** (2/2 checks) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > logs/gates-1.log` | 0, `RESULT: PASS` (8 PASS, 0 FAIL) |
| Completion check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <wt> gui-1201-menu-navigate-second-tool-on-a-modifier--697aa92bb98f-port > logs/submit-1.log` | 0, `RESULT: PASS - submit` (5 PASS, 0 FAIL, 5 ASK answered below) |

`<wt>` is this worktree, `<logs>` the log folder above.

## GUI evidence

The entry has no socket command (adding one for a bug fix is forbidden) and no command opens a command form, so the
form is driven the way a person opens it - the real `QAction` from the real Navigate menu, triggered in-process - and
then photographed by the test's own env-gated grab. The running app is photographed separately over the control socket.

- `logs/shots/second-tool-form.png`, 560x420, sha256
  `13f4a6bb18d1499db219d604a6044e79e6a33fb5c34276a9aa3d79f9c30c2c4f` - the form the Navigate entry opens, after the
  entry was triggered: the About line now reads "Bind a second arranger tool to a modifier key: while Alt, Ctrl or
  Shift is held over the arranger, its tool is the one you name (draw, knife, select, range, audition, zoom, smart),
  and letting go puts the previous tool back. An empty name unbinds the key. **The bindings are remembered as a
  preference, and none are bound until you set one.** Reports the bindings." - no `config ui/modifiertools`, and no
  `Command ID:` line at the foot. Driver: the `test-6-shot.log` row above (EXIT=0).
- `logs/shots/zene-navigate-shell.png`, 1600x1000, sha256
  `bf9e7f3dd4457aeacc248e487cfa903d79f7cd808a68043e64273540a0f39861` - the real `zene` over the control socket, the
  shell whose Navigate menu carries the entry, with `arrangement.modifier_tools` answering in that same app
  (`logs/gui-1.log`, EXIT=0).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `logs/test-4-reverted.log`
  EXIT=8 (`FAIL!` at `CommandFormTest.cpp(1051)`, "Totals: 41 passed, 1 failed"); `logs/test-5-reapplied.log` EXIT=0
  ("100% tests passed out of 1"). The RED-first run before any product edit (`logs/test-1-red.log`) shows the same
  failure, so the test was written against the defect, not the fix.
- **The test is deterministic.** No wall-clock timing, sleeps, timers or threads: `QAction::trigger()` invokes the
  connected slot synchronously and `runCommand` builds and shows the `CommandForm` inside it
  (`src/gui/CommandRun.cpp:144-147`). Every value it compares is a literal (`"ui/modifiertools"`, `"config "`,
  `"preference"`), and the picture is behind an env var, not an assertion.
- **The fix is at the cause and complete.** The cause is the missing wording for one id, so one entry is added to
  `descriptionWordings()` - the seam every form and the palette read (`src/gui/CommandForm.cpp:103`,
  `src/gui/CommandPalette.cpp:164`). Both surfaces therefore say the same words (asserted equal at
  `CommandFormTest.cpp:1055`); the registry text and every other wording are untouched, so `control.commands_list`,
  MCP, the help centre and the commands snapshot keep the key (asserted at `:1049`). The entry has exactly one route
  into the form, and no command file, reversibility row or snapshot changed.
- **No collateral damage.** No project, config or saved data changes: the wording is a compile-time table and the
  command still reads and writes the same `ConfigManager` `ui/modifiertools` value with the same format. No limit or
  check was added, so no caller can be newly rejected. The other forms still read as before in this session's family
  run (`CommandFormTest`, `CommandPaletteTest`, `InstrumentSetupUiTest`, `MasteringReleaseGuiTest`,
  `SessionGridViewTest`, `ToolMenuAtPointerTest`: 6/6, EXIT=0).
- **Realtime, undo, commands.** Nothing runs on the audio thread: the diff is a static hash entry, its doc comment and
  test assertions; no render, process or play function is touched and nothing allocates, frees, locks, waits or logs
  there. No undo step is added or changed (the command is `NotMutating` and writes only a preference). No control
  command was added or changed, so `ControlCommandsSnapshot` does not move.
- **Registration and gates.** `src/gui/CommandMetadata.cpp` is fork-new (`tests/fork-sources.txt`), so it needs no
  registration line; the inherited test file is recorded with its reason in `tests/upstream-modifications.txt` (one
  new line, the file ends with a newline). `feature_check.py` on this worktree: `RESULT: PASS`, 8 PASS / 0 FAIL
  (`logs/gates-1.log`, EXIT=0).
- **Completion check.** `logs/submit-1.log` (EXIT=0) reads `RESULT: PASS - submit`: commits on the branch PASS,
  working tree clean PASS, the report PASS, tests added or changed PASS, `feature_check.py` PASS. All five ASK
  items are the five bullets above; the last (ALREADY-FIXED / FALSE-POSITIVE evidence) does not apply to a FIXED
  verdict, which is itself backed by the RED run cited in the first bullet. The check was run again after this
  report was committed (`logs/submit-2.log`, EXIT=0, same `RESULT: PASS - submit`), and `git status --porcelain`
  is empty at the commit the proof manifest names.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and `logs/test-1-red.log` is the
  reproduction on this branch before any product edit.
- **Port note.** The ported commit is `b736f5b25c` on the source lane; this branch's tree differs around it (three
  further `descriptionWordings()` entries from `f056e486ed` and `5de89ffc1a`), so the entry was placed after
  `session.set_grid` where the source lane put it, and the test asserts the same three things the source lane's test
  asserts.

## Other findings

None noticed in the code this change touches.
