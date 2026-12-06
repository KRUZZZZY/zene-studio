FIXED

# Cluster gui-1201-menu-navigate-second-tool-on-a-modifier--005dcb217181 - the Second Tool form exposed its raw command id

Luna's GUI sweep (050/m0-train-57, severity ugly, Image 7): Main menu > Navigate > Second Tool on a Modifier Key...
opens the generic command form with `Command ID: arrangement.modifier_tools` printed under its fields. The entry's own
words are the form's title, so the id is the only code-looking line in a dialog a person opened by name.

## Verdict: REAL

- The entry supplies a worded title and left the footer flag at its default:
  `src/gui/MenuBarExtras.cpp:111-113` before this change
  (`return CommandCall{QStringLiteral("arrangement.modifier_tools"), {}, {}, QObject::tr("Second Tool on a Modifier Key"), true};`
  - the fifth field is `ask`, so `showCommandId` stayed `true`).
- The footer prints the id whenever that flag is true: `src/gui/CommandForm.cpp:204-212` (`if (m_call.showCommandId)`,
  caption `tr("Command ID: %1")`, object name `commandFormId`).
- The contract that says it should not: `include/CommandForm.h:62-66` - `showCommandId` is "Off for a dialog a person
  opened from a menu entry that already names the command in words - its title says it, and an id is not a name the
  interface speaks (gui-1129: the launcher's Grid Size...). Every other form keeps its id."
- Reproduced in the real dialog by the new test before the fix: RED run below, `FAIL! ... 'form->findChild<QLabel*>(
  QStringLiteral("commandFormId")) == nullptr' returned FALSE. (the form exposes the raw command id
  'arrangement.modifier_tools')`, `Loc: [../../tests/src/gui/CommandFormTest.cpp(897)]`.
- The form does appear: `arrangement.modifier_tools` declares three optional string properties (`alt`, `ctrl`,
  `shift`; `src/gui/ModifierTools.cpp:167-172`), none fixed by the entry, so `runCommand` opens a `CommandForm`
  (`src/gui/CommandRun.cpp:115-131`) - the case `addCommandAction` reaches (`src/gui/CommandRun.cpp:133-141`).

## Fix (smallest change at the cause)

`src/gui/MenuBarExtras.cpp:111-116`:

```cpp
addCommandAction(menu, QObject::tr("Second Tool on a Modifier Key..."), QStringLiteral("arrangement.modifier_tools"), [] {  // ED-014
    CommandCall call{QStringLiteral("arrangement.modifier_tools"), {}, {}, QObject::tr("Second Tool on a Modifier Key")};
    // gui-1201: the entry names the command in words - its id is a wire detail, not a name to read.
    call.showCommandId = false;
    return call;
});
```

The producer opts out, exactly as gui-1129's launcher entry does (`src/gui/SessionGridMenus.cpp:312-313`). The shared
footer (`src/gui/CommandForm.cpp:204-212`) and the type (`include/CommandForm.h:62-66`) are untouched, so every other
form keeps its id, and the socket/palette surfaces that speak ids are unchanged. The redundant fifth positional `true`
(`ask`, already the default) went with the rewrite; the dialog still asks.

### Callers and siblings checked

| Producer | Form? | Id today | Why that is right |
|---|---|---|---|
| `src/gui/MenuBarExtras.cpp:111` (this entry) | yes, `ask` true, 3 free properties | **now hidden** | the menu entry names it in words; the finding |
| `src/gui/SessionGridMenus.cpp:309-313` (Grid Size...) | yes | hidden (gui-1129) | same contract, already done |
| `src/gui/CommandPalette.cpp:257`, id at `:389` | yes | shown | the palette is the command surface; its detail pane prints `Command ID:` deliberately |
| `src/gui/CommandListDialog.cpp:260` | yes | shown | the Command Lists dialog's rows *are* command ids |
| `src/gui/EffectDeviceMenu.cpp:107`, `src/gui/CrossfadeEditorDialog.cpp:301`, `src/gui/FollowActionEditor.cpp:280` | no worded title (`{}`), and `ask` false | command's own name | the contract keeps the id when the title is the command's name |
| `src/gui/AafImportMenu.cpp:54-60` | no (`ask` false, floats a result) | never drawn | no form |

`arrangement.modifier_tools` has one entry in the interface: the grep for "Second Tool on a Modifier Key" finds
`src/gui/MenuBarExtras.cpp:111` and `data/manual/index.html:210` only, so there is no second path to this form to keep
consistent. No command file, no reversibility row and no registration changed.

## Regression test

`tests/src/gui/CommandFormTest.cpp:882-922`, `theSecondToolFormNamesItselfWithoutTheRawCommandId` (the file that
already guards this footer contract, including the gui-1129 Grid Size case at `:860-868`). It builds the real Navigate
menu with `installNavigateMenu` on a `QMenuBar`, finds the entry by its label, checks the action carries
`arrangement.modifier_tools` and is enabled, **triggers that action**, and asserts on the form it opened:

- `windowTitle() == "Second Tool on a Modifier Key"`;
- no `commandFormId` label, and no label in the form contains `arrangement.modifier_tools`;
- the three modifier keys are still its fields, `setField("alt", "knife")` + `collect()` still send them;
- `ZENE_SECOND_TOOL_FORM_SHOT` (env-gated) saves the dialog picture for the evidence run.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the entry's form | new test: title in words, no id caption, no label with the id, fields `alt`/`ctrl`/`shift`, `collect()` sends the picked key |
| Normal path - every other form keeps its id | `CommandFormTest::theResultIsShownAndAnIrreversibleCommandWarns` (`:735`, `formtest.units` shows its id), `CommandFormTest::theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (`:860-868`, a default `session.set_grid` form shows it), `MasteringReleaseGuiTest:204` (`mastering.song_add`) - all in the family run |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`); the new test does not run the command, only reads the form it opened |
| Exhaustion | not applicable: a caption's presence and three string fields, no limit or count |
| Reconfiguration | not applicable: `showCommandId` is a property of the call, not of saved state; no config or project data is read |
| Audio thread | not touched: `MenuBarExtras.cpp` and `CommandForm` are UI-thread only; no audio path includes them, nothing was added to a render or process function |
| Platforms | no new API: a `bool` member assignment and a `CommandCall` local. Qt 5.15 and Qt 6 compile it (no Qt-6-only call; `qEnvironmentVariable` and `QWidget::grab` exist in both) |

## Commands (EXIT codes copied from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-menu-navigate-second-tool-on-a-modifier--005dcb217181.r1/logs/`

| Step | Command | EXIT |
|---|---|---|
| Gates baseline (clean tree) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py . > logs/gates-0-baseline.log` | 0, `RESULT: PASS` |
| RED build | `cmake --build build --target CommandFormTest -j4 > logs/build-1-red.log` | 0 |
| RED run | `cd build/tests && ctest -R "^CommandFormTest$" --output-on-failure > logs/test-1-red.log` | **8** (34 passed, 1 failed: `commandFormId` present, `CommandFormTest.cpp(897)`) |
| GREEN build | `cmake --build build --target zene CommandFormTest -j4 > logs/build-2-green.log` | 0 |
| GREEN run | `cd build/tests && ctest -R "^CommandFormTest$" --output-on-failure > logs/test-2-green.log` | **0** (1/1) |
| Family targets built | `cmake --build build --target MasteringReleaseGuiTest ArrangerZoomBoundTest ToolMenuAtPointerTest RenderMenuQueueTest GrooveMenuTest RackMenuTest SessionGridViewTest -j4 > logs/build-3-family.log` | 0 |
| GREEN family | `cd build/tests && ctest -R "^(CommandFormTest\|ToolMenuAtPointerTest\|GrooveMenuTest\|RenderMenuQueueTest\|ArrangerZoomBoundTest\|RackMenuTest\|MasteringReleaseGuiTest\|SessionGridViewTest)$" --output-on-failure > logs/test-3-green-family.log` | **0** (8/8) |
| 4b diff | `git diff -- src/gui/MenuBarExtras.cpp > logs/fix.patch` | DIFF_EXIT=0 |
| 4b revert | `git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| 4b build without the fix | `cmake --build build --target zene CommandFormTest -j4 > logs/build-4-reverted.log` | 0 |
| 4b run without the fix | `cd build/tests && ctest -R "^CommandFormTest$" --output-on-failure > logs/test-4-reverted.log` | **8** (same `FAIL!`, `CommandFormTest.cpp(897)`, 34 passed / 1 failed) |
| 4b reapply | `git apply logs/fix.patch` | APPLY_EXIT=0 |
| 4b build with the fix | `cmake --build build --target zene CommandFormTest -j4 > logs/build-5-reapplied.log` | 0 |
| 4b run with the fix | `cd build/tests && ctest -R "^CommandFormTest$" --output-on-failure > logs/test-5-reapplied.log` | **0** (1/1) |
| The new case alone + its picture | `cd build/tests && ZENE_SECOND_TOOL_FORM_SHOT=<logs>/shots/second-tool-form.png ./CommandFormTest theSecondToolFormNamesItselfWithoutTheRawCommandId > logs/test-6-shot.log` | **0** (3 passed, 0 failed, 0 skipped; PNG 27990 bytes) |
| GUI harness (socket) | `cd <logs> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 <logs>/gui-drive.py <wt>/build/zene <logs>/shots <wt>/tests > logs/gui-1.log` | **0** (3/3 checks ok) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py . > logs/gates-1.log` | 0, `RESULT: PASS` (8 PASS, 0 FAIL) |

`<wt>` is this worktree; `<logs>` is the log folder above.

## GUI evidence

The entry has no socket command (adding one for a bug fix is forbidden) and the offscreen platform has no pointer, so
the picture of the entry in use is the one the test takes after triggering the real `QAction` - the same seam gui-1129
used for the Grid Size dialog.

- `logs/shots/second-tool-form.png` - the form the Navigate entry opens: title `Second Tool on a Modifier Key` (asserted
  by the test; a widget grab has no title bar), Alt / Ctrl / Shift fields, `Run` and `Cancel`, and **no**
  `Command ID: arrangement.modifier_tools` line. Driver command in `logs/test-6-shot.log`, EXIT=0.
  sha256 `3c528ef29e9b8fcc95e77cc62f25e69ce68b6443002d74cc7a968a4be98de611`.
- `logs/shots/zene-navigate-entry.png` - the real `zene` over the control socket, screenshot by
  `window.screenshot`: the shell the Navigate menu belongs to, plus
  `arrangement.modifier_tools` answering in that app (driver `logs/gui-1.log`, EXIT=0).
  sha256 `ae063aedc3c9ceca65c100d6c85d3577c7e290341629456c03714a33a1974b60`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `logs/test-4-reverted.log`
  EXIT=8 (`FAIL!` at `CommandFormTest.cpp(897)`, `Totals: 34 passed, 1 failed`); `logs/test-5-reapplied.log` EXIT=0
  (`100% tests passed out of 1`). The RED-first run before any product edit (`logs/test-1-red.log`) shows the same
  failure.
- **The test is deterministic.** No clock, sleep, timer or thread: `QAction::trigger()` runs the connected slot
  synchronously and `runCommand` creates and `show()`s the `CommandForm` inside that call
  (`src/gui/CommandRun.cpp:129-131`), so `formOpenedBy` sees it without spinning an event loop. The only values are
  literals (`"knife"`, the three keys). The picture is behind an env var and is not an assertion.
- **The fix is at the cause and complete.** The cause is the producer leaving `showCommandId` at `true`, so the
  producer sets it false (`src/gui/MenuBarExtras.cpp:112-115`) and nothing downstream changes. Every other producer of
  `CommandCall` was enumerated and listed above; the palette and the Command Lists dialog show ids on purpose, the
  no-title producers keep the documented default, the Grid Size entry was already fixed. The entry has exactly one
  route into the form. No command, reversibility row, snapshot or manual text changed.
- **No collateral damage.** Only the footer flag of this one call changes. Old projects and saved data are untouched
  (the flag is interface state, not project state; `arrangement.modifier_tools` writes only
  `ConfigManager` `ui/modifiertools`, with the same values as before). No limit or check was added. The forms that keep
  their id still show it in this session's family run: `CommandFormTest` EXIT=0 (includes `formtest.units` and a
  default `session.set_grid` form) and `MasteringReleaseGuiTest` EXIT=0 (`mastering.song_add`). Behaviour outside the
  reported form is byte-for-byte what it was.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the RED log above is the
  reproduction on this branch.
- **Realtime, undo, commands:** nothing new on the audio thread (no render, process or play code touched; the diff is a
  UI-thread menu lambda and a test); no undo step is involved or added; no control command was added or changed.
- **Registration:** `src/gui/MenuBarExtras.cpp` is a fork-new file (`tests/fork-sources.txt:2421`); the changed test
  file is inherited and now has its reason line in `tests/upstream-modifications.txt` (last line, file ends with a
  newline). `feature_check.py` passes all 8 gates (`logs/gates-1.log`, EXIT=0).

## Other findings

None noticed in the code this change touches.
