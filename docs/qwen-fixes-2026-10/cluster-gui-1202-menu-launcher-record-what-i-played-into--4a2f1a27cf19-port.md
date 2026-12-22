FIXED

# Cluster gui-1202-menu-launcher-record-what-i-played-into--4a2f1a27cf19-port - the Launcher's capture dialog printed the raw session command ID

Finding (Luna's patrol, no line numbers carried over): "Port: Launcher capture dialog shows the raw session
command ID". Launcher > Record What I Played Into a Cell... opened the shared command form with
`Command ID: session.capture_to_slot` printed under its fields, while the entry itself names the action in words.

Round 3 is a port, not a re-implementation. The r2 branch was based on train-62 and collided with orphan
sibling ports (`bbf7f89fae` gui-1201 and `fe8ed028a5` gui-1203, both adding a slot/helper named
`theLauncherCaptureFormLeavesOutTheRawCommandId` to the same `CommandFormTest.cpp`). This round starts from
the `050/m0-train-76` tip (`b0a1ed68be`), grafts only the product hunk from `89a0949288`, adapts the test
blocks to train-76's `CommandFormTest.cpp`, and re-registers `LauncherCaptureFormTest` after
`SyncClockFormsTest` at the very end of train-76's `tests/CMakeLists.txt`.

## Verdict: REAL

- The entry is built by the Record/Launcher menu's own helper, which builds a five-field `CommandCall` and leaves
  the footer flag at its default: train-76 `src/gui/RecordLaunchMenus.cpp:49-52` (as found: one line,
  `return addCommandAction(menu, label, id, [id, args, ask] { return CommandCall{id, args, {}, QString(), ask}; });` -
  the fifth field is `ask`, the sixth `showResult`, so `showCommandId` stayed `true`).
- The entry that opens the capture dialog: `src/gui/RecordLaunchMenus.cpp:207`
  (`run(menu, tr("Record What I Played Into a Cell..."), "session.capture_to_slot", {}, true)`). `ask` is true and
  the command asks for four arguments the entry fixes none of (`track`, `scene` required, `instrument`, `bars` -
  `src/core/ControlCommandsSessionCapture.cpp:171-173`), so `runCommand` opens a form rather than dispatching
  (`src/gui/CommandRun.cpp:129-149`).
- The footer prints the id whenever that flag is true: `src/gui/CommandForm.cpp:209-215`
  (`if (m_call.showCommandId)`, caption `tr("Command ID: %1").arg(m_call.id)`, object name `commandFormId`).
- The contract that says it should not: `include/CommandForm.h:62-66` - `showCommandId = true` documented as
  "Off for a dialog a person opened from a menu entry that already names the command in words - its title says
  it, and an id is not a name the interface speaks (gui-1129: the launcher's Grid Size...). Every other form
  keeps its id."
- Reproduced in the real form before the fix by the new test, RED run below (r3, train-76):
  `FAIL!  : CommandFormTest::theLauncherCaptureFormLeavesOutTheRawCommandId() 'footnoteOf(form).isEmpty()'
  returned FALSE. (Command ID: session.capture_to_slot)`.

## Fix (smallest change at the cause)

`src/gui/RecordLaunchMenus.cpp:49-59` (identical hunk to `89a0949288`):

```cpp
QAction* run(QMenu* menu, const QString& label, const QString& id, const QJsonObject& args = {}, bool ask = false)
{
	// gui-1202: every entry here names its command in words, so the form it opens leaves the raw id off its
	// foot (gui-1129's contract: an id is not a name the interface speaks). The palette, the Command Lists
	// dialog and the socket still speak ids, where that is the point.
	return addCommandAction(menu, label, id, [id, args, ask] {
		CommandCall call{id, args, {}, QString(), ask};
		call.showCommandId = false;
		return call;
	});
}
```

The producer opts out, exactly as gui-1129's launcher entry does (`src/gui/SessionGridMenus.cpp`). The shared
footer (`src/gui/CommandForm.cpp:209-215`) and the type (`include/CommandForm.h:62-66`) are untouched, so every
form that does not come from these two menus keeps its id - the palette, the Command Lists dialog, the Command
Palette's detail pane and the socket still speak ids, where that is the point.

### Callers and siblings checked

| Producer | Form? | Id before | Now | Why |
|---|---|---|---|---|
| `RecordLaunchMenus.cpp:207` Record What I Played Into a Cell... (`session.capture_to_slot`) | yes, asks `track`/`scene`/`instrument`/`bars` | shown | **hidden** | the finding |
| `RecordLaunchMenus.cpp:140,141,144` Count-In and Pre-Roll... / Metronome Sound and Level... / Record From the Master or a Channel... | yes | shown | **hidden** | the same helper, the same words on the entry |
| `RecordLaunchMenus.cpp:212-215,220-221` Launcher > Controller > Connect..., Bind the Next Note..., Bind a Note..., Unbind a Note..., Bind a Command to a Note or Control Change..., Unbind a Command... | yes | shown | **hidden** | the same helper (`run(..., true)`) |
| `RecordLaunchMenus.cpp:139,145-146,150,206,209` Record, Punch In Here, Punch Out Here, Disarm All Tracks, Stop All Clips, Launch Scene 1-8, Perform Mode | no form (`ask` false: dispatched at once) | never drawn | unchanged | a direct run opens no `CommandForm`, so the flag cannot show |
| `RecordLaunchMenus.cpp:61-71` `cycleEntry` (Next/Previous Take Here, `comp.cycle`) | yes, when no track is selected | shown | unchanged | a different producer and command family; the same class of defect, listed under Other findings. Deliberately left alone per the checkpoint: graft only the product hunk. |
| `CommandRun.cpp` `addCommandAction` | - | - | unchanged | the shared producer; only the call's flag changed |
| `CommandListDialog.cpp`, `CommandPalette.cpp` | yes | shown | unchanged | command surfaces whose rows are ids; deliberate (theme 4) |

`session.capture_to_slot` reaches a form from exactly one place in the interface - the Launcher entry above.
No command file, reversibility row, snapshot, manual page or translation changed; `showCommandId` is read only
in `CommandForm::addFooter`, and no control command was added (the ControlCommandsSnapshot canary is untouched).

### Orphan-sibling reconciliation (checkpoint)

Checked against train-76 (`050/m0-train-76`): train-76's `CommandFormTest.cpp` (1355 lines) contains none of
the gui-1202 names (`recordLaunchMenus`, `menuEntryIn`, `wordedRecordLaunchEntries`,
`everyWordedRecordAndLauncherEntryLeavesTheRawIdOffItsForm`,
`theLauncherCaptureFormLeavesOutTheRawCommandId` - 0 occurrences each), and train-76's `RecordLaunchMenus.cpp`
has 0 `showCommandId = false`. The orphan siblings are on other branches, not on train-76: `bbf7f89fae`
(gui-1201) uses `launcherEntry`/`labelPrinting` for the same slot name (1 occurrence); `fe8ed028a5` (gui-1203)
uses `footerLeak`/`collectLauncherLeaks`/`wordedEmptyCellEntries` etc. but no capture slot. This round grafts
`89a0949288`'s helpers (`recordLaunchMenus`, `menuEntryIn`, `wordedRecordLaunchEntries`) which do not collide
with either sibling's helper names, and train-76's own `rawIdLeak`/`WordedEntry` are reused unchanged. The
helpers are inserted after train-76's `rawIdLeak` (line 349) and before `trackNamedForTheFixedRow`; the slots
are appended after train-76's last slot `aFixedTargetNameIsShownAsPlainText` (new-p15-298), before `};`.

## Regression test

`tests/src/gui/CommandFormTest.cpp` - the file that already guards this footer contract. Train-76 line numbers:

- `theLauncherCaptureFormLeavesOutTheRawCommandId` (`:1400-1438` approx.) installs the product's Record and
  Launcher menus with the product's own installer (`installRecordLaunchMenus`), finds the entry by its label,
  checks it declares `session.capture_to_slot` and is enabled, **triggers that action**, and asserts on the
  form it opened: the title is `commandName("session.capture_to_slot")`, `footnoteOf()` (the `commandFormId`
  label) is empty, no label in the form contains `session.capture_to_slot`, the four fields are still asked
  for, and `setField("track",1)`/`setField("scene",0)` still collect `track: 1, scene: 0`. The env-gated
  `ZENE_LAUNCHER_CAPTURE_FORM_SHOT` saves the dialog picture for the evidence run.
- `everyWordedRecordAndLauncherEntryLeavesTheRawIdOffItsForm` holds all ten entries of the same helper to
  the rule, each triggered in its real menu.
- helpers `recordLaunchMenus`, `menuEntryIn`, `wordedRecordLaunchEntries`; it reuses the file's existing
  `rawIdLeak` and `WordedEntry`.

`tests/CMakeLists.txt` (end of file, after `SyncClockFormsTest`) registers `LauncherCaptureFormTest`, one
ctest entry running exactly that case; on train-76 it is `Test #1213: LauncherCaptureFormTest`. The entry is
listed in `tests/upstream-modifications.txt`.

### Test matrix (written before the edit)

| Path | Covered by |
|---|---|
| Normal path - the entry's form | new slot: title in words, no id caption, no label with the id, four fields, `collect()` sends the typed cell |
| Normal path - every sibling of the same helper | new sweep slot over all ten entries, each triggered in its real menu |
| Normal path - other forms keep their id | existing `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` (a default `session.set_grid` form still shows `session.set_grid`), the gui-1129/1201/1202 cases - all pass in this session's runs |
| Failure path | untouched: a refused run keeps the form open with its reason (`CommandForm::accept`); the new slots only open forms, never run the command |
| Exhaustion | not applicable: a caption's presence; no limit, count or queue |
| Reconfiguration | not applicable: `showCommandId` is a property of the call, not of saved state; no project or config data is read |
| Audio thread | not touched: `RecordLaunchMenus.cpp` and `CommandForm` are UI-thread only; no render, process or play path includes them |
| Platforms | no new API: a `bool` assignment and a `CommandCall` local; Qt 5.15 and Qt 6 both compile it, no Qt-6-only call, nothing for MSVC or macOS |

## Commands (EXIT codes copied from this session's r3 logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-menu-launcher-record-what-i-played-into--4a2f1a27cf19-port.r3/logs/`
(`<wt>` is this worktree, `<L>` that folder.) The first build attempt (`build-1-red-product-reverted.log`,
EXIT 2) was against a stale train-62-configured build tree: train-76's `tests/CMakeLists.txt` references 74
test files absent from the train-62 worktree. The lane was rebased onto the train-76 tip (HEAD =
`b0a1ed68be`), the graft re-applied, and the existing build tree reconfigured by cmake; that failed attempt is
not counted below.

| Step | Command | EXIT |
|---|---|---|
| GREEN first build (fix present, train-76 reconfigure) | `cmake --build build --target CommandFormTest -j4 > <L>/build-1.log` | 0 |
| GREEN first run | `cd build/tests && ctest -R '^(LauncherCaptureFormTest\|CommandFormTest)$' --output-on-failure > <L>/test-1-green-first.log` | 0 (`100% tests passed out of 2`, `#687` + `#1213`) |
| 4b diff | `git diff -- src/gui/RecordLaunchMenus.cpp > <L>/fix.patch` | DIFF_EXIT=0 (20 lines) |
| 4b revert | `git apply -R <L>/fix.patch` | REVERT_EXIT=0 |
| 4b build without the fix | `cmake --build build --target zene CommandFormTest -j4 > <L>/build-2-reverted.log` | 0 |
| 4b run without the fix (RED) | `cd build/tests && ctest -R '^(LauncherCaptureFormTest\|CommandFormTest)$' --output-on-failure > <L>/test-2-reverted.log` | **8** (`FAIL! footnoteOf(form).isEmpty() - Command ID: session.capture_to_slot`, plus the ten-entry sweep naming all ten ids) |
| 4b reapply | `git apply <L>/fix.patch` | APPLY_EXIT=0 |
| 4b build with the fix | `cmake --build build --target zene CommandFormTest -j4 > <L>/build-3-reapplied.log` | 0 |
| 4b run with the fix (GREEN) | `cd build/tests && ctest -R '^(LauncherCaptureFormTest\|CommandFormTest)$' --output-on-failure > <L>/test-3-reapplied.log` | **0** (`100% tests passed out of 2`) |
| Family targets built | `cmake --build build --target RecordModeMenuTest MidiCommandBindingsGuiTest MidiWorkflowBindingsGuiTest SessionGridViewTest -j4 > <L>/build-4-family.log` | 0 |
| GREEN family | `cd build/tests && ctest -R '^(CommandFormTest\|LauncherCaptureFormTest\|RecordModeMenuTest\|MidiCommandBindingsGuiTest\|MidiWorkflowBindingsGuiTest\|SessionGridViewTest)$' --output-on-failure > <L>/test-4-family.log` | **0** (`100% tests passed out of 6`) |
| The new case alone + its picture | `cd build/tests && ZENE_LAUNCHER_CAPTURE_FORM_SHOT=<L>/shots/launcher-capture-form.png ./CommandFormTest theLauncherCaptureFormLeavesOutTheRawCommandId > <L>/test-5-shot.log` | **0** (3 passed, 0 failed, 0 skipped) |
| GUI harness | `cd <L> && QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<wt>/tests python3 gui-drive.py <wt>/build/zene shots > <L>/gui-1.log` | **0** (6/6 checks ok, `PASS: gui-1202 launcher capture driver`) |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt> > <L>/gates-1.log` | 0, `RESULT: PASS` (8 PASS, 0 FAIL) |

## GUI evidence

The entry has no socket command (adding one for a bug fix is forbidden) and the offscreen platform has no
pointer, so the picture of the entry in use is the one the test takes after triggering the real `QAction` -
the same seam gui-1129, gui-1201 and the Save Memory Location fix used for their menu entries.

- `<L>/shots/launcher-capture-form.png` - the form Launcher > Record What I Played Into a Cell... leaves on
  screen: the four fields (`Scene *`, `Track *`, `Bars`, `Instrument`) with their ranges, `Run` / `Cancel`, the
  fixed cell typed in (`Track 1`, `Scene 0`), and **no** `Command ID: session.capture_to_slot` line - the footer
  area between the last field and the buttons is empty. Driver command and EXIT in `test-5-shot.log`. sha256
  `eab1fc6979875e5faaf73c56f43662073ca258d5af59d703cf56b7bc28da58a3` (byte-identical to r2's capture: same
  dialog, same offscreen renderer).
- `<L>/shots/zene-launcher-panel-app.png` - the real `zene` over the control socket, by `window.screenshot`:
  the shell with the launcher panel revealed (`window.toggle {"editor":"launcher"}`), where the menu's cells
  live. Driver `gui-drive.py`, `gui-1.log`, EXIT 0. sha256
  `94c900b7abb805dee96240f0d92d559b4b50048130c523836361359334d8008d`.
- The same driver's checks: `control.surface_report` names the app's Launcher entry `Record What I Played Into a
  Cell...` with `command: session.capture_to_slot` and `declared_unknown: false`; the launcher panel is visible;
  `session.capture_to_slot {}` is refused `invalid_args` "missing required property 'track'" - the cell the form
  asks for.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
   `git diff -- src/gui/RecordLaunchMenus.cpp > <L>/fix.patch` (DIFF_EXIT=0) then `git apply -R <L>/fix.patch`
   (REVERT_EXIT=0), rebuild `zene CommandFormTest` (BUILD_EXIT=0, `build-2-reverted.log`),
   `cd build/tests && ctest -R '^(LauncherCaptureFormTest|CommandFormTest)$' --output-on-failure >
   <L>/test-2-reverted.log` → **CTEST_EXIT=8**, `FAIL!  : CommandFormTest::theLauncherCaptureFormLeavesOutTheRawCommandId()
   'footnoteOf(form).isEmpty()' returned FALSE. (Command ID: session.capture_to_slot)` plus the ten-entry sweep
   (`Count-In and Pre-Roll...: Command ID: transport.record_options || ...`).
   `git apply <L>/fix.patch` (APPLY_EXIT=0), rebuild (BUILD_EXIT=0, `build-3-reapplied.log`), same ctest →
   **CTEST_EXIT=0** (`test-3-reapplied.log`, `100% tests passed out of 2`). The GREEN-first run before the
   revert is `test-1-green-first.log` (CTEST_EXIT=0).
2. **The test is deterministic: no wall-clock timing, sleeps or races.**
   It injects nothing from the clock: it builds the product's Record/Launcher menus with the product's installer
   (`installRecordLaunchMenus`), triggers the real `QAction` and reads the form `runCommand` opened
   (`formOpenedBy`), asserting on widget text (`footnoteOf`), on the form's title, on `fields()` and on
   `collect()`. There is no `QTest::qWait`, `sleep`, timer or thread in the case; the registry is the process's
   own (`registerFakes()` in `initTestCase`), the engine is the Dummy device (`Engine::init(true)` when absent).
   Both cases passed and failed identically in all runs logged here (`test-1-green-first.log`,
   `test-2-reverted.log`, `test-3-reapplied.log`, `test-4-family.log`, `test-5-shot.log`).
3. **The fix is at the cause and complete: every caller and sibling checked and consistent.**
   The cause is the Record/Launcher `run` helper (`src/gui/RecordLaunchMenus.cpp:49-59`); its ten form-opening
   entries are fixed by that one change and held by the sweep case
   `everyWordedRecordAndLauncherEntryLeavesTheRawIdOffItsForm`, which failed on all ten before
   (`test-2-reverted.log`) and passes now. Non-form entries of the same helper cannot draw a footer (`ask`
   false). The shared footer (`src/gui/CommandForm.cpp:209-215`), the type (`include/CommandForm.h:62-66`),
   `addCommandAction`, the palette and the Command Lists dialog are untouched, so the surfaces that must speak
   ids still do (existing `theGridAndCellFormsReadInWordsAndOtherCommandsKeepTheirText` passes).
   The one other form producer in the same file, `cycleEntry` (`:61-71`), is named under Other findings and
   deliberately left alone (a different command family), not silently changed. Orphan-sibling check: train-76
   has none of the gui-1202/gui-1201/gui-1203 helper names; the grafted helpers (`recordLaunchMenus`,
   `menuEntryIn`, `wordedRecordLaunchEntries`) do not collide with `bbf7f89fae`'s `launcherEntry`/
   `labelPrinting` or `fe8ed028a5`'s `footerLeak`/`collectLauncherLeaks` if those branches ever land - only
   the slot name `theLauncherCaptureFormLeavesOutTheRawCommandId` is shared with `bbf7f89fae`, and that is
   the checkpoint's documented case (the rest of `bbf7f89fae`'s single-entry fix is superseded by this
   helper-wide one).
4. **No collateral damage.**
   The product diff is one file, 9 lines (`git diff --stat`: `src/gui/RecordLaunchMenus.cpp | 9 +-`). No save,
   load, undo, registry, snapshot or audio-path file changed. No limit or check was added, so nothing can
   reject a caller; `showCommandId` is read only in `CommandForm::addFooter`. The
   Record/Launcher family (`RecordModeMenuTest`, `MidiCommandBindingsGuiTest`, `MidiWorkflowBindingsGuiTest`,
   `SessionGridViewTest`) and `CommandFormTest` all pass (`test-4-family.log`, CTEST_EXIT=0, 6/6), and so does
   the whole app over the socket (`gui-1.log`, EXIT 0). Audio thread: no render, process or play path
   includes these files; nothing new allocates, locks, waits or logs there.
5. **ALREADY-FIXED or FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED, and the code that showed
   the id before the change (train-76 `src/gui/RecordLaunchMenus.cpp:51` as found,
   `src/gui/CommandForm.cpp:209-215`) and the contract it violated (`include/CommandForm.h:62-66`) are cited
   above with the RED assertion text.

## Other findings

- `src/gui/RecordLaunchMenus.cpp:61-71` `cycleEntry` (Record > Next Take Here / Previous Take Here,
  `comp.cycle`) builds its `CommandCall` with `showCommandId` at its default, so with no track selected its
  form also prints `Command ID: comp.cycle`. The same class of defect, but a different producer and a
  different command family (the take cycle), and not the reported dialog: left as it is so this fix changes
  only the reported behaviour.
