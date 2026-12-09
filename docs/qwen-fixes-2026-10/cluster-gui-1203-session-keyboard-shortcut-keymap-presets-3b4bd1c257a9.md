FIXED

# Cluster gui-1203-session-keyboard-shortcut-keymap-presets-3b4bd1c257a9: Undo and Redo preset mappings are skipped as unknown

**Verdict: FIXED (REAL).** Applying a shipped keyboard map (`shortcuts.preset_apply`, the Presets... menu) reported
`Unknown: control.redo, control.undo` and left those two mappings unapplied, for every map. Luna's cause (the actions
declare through `QAction::setData`, the shortcut discovery reads the `controlCommand` property) is correct, but it is
only half the cause: even once declared, **Redo is still skipped while it is greyed out** (empty redo stack), because
the menu walk the shortcut map shares with the command palette drops disabled actions. Both are fixed.

## Evidence (code, before the fix)

- `src/gui/MainWindow.cpp:424-425` (old): `m_undoAction->setData("control.undo")` / `m_redoAction->setData("control.redo")`.
  Every other menu action declares with `declares(action, id)` (`src/gui/MainWindow.cpp:137-141`), which sets the
  `controlCommand` property.
- `src/gui/CommandPalette.cpp:96` (old numbering) fills `PaletteEntry::command` from `property("controlCommand")` only;
  `src/gui/ShortcutMap.cpp:94` copies it to `Binding::command`; `src/gui/ControlCommandsShortcuts.cpp:497-498`
  (`applyPreset`) matches a preset command against `Binding::command` and otherwise pushes it to `unknown`.
- `src/gui/CommandPalette.cpp:91` (old): `if (label.isEmpty() || !action->isEnabled()) { continue; }` - a disabled action
  is not in the list at all. Redo is disabled whenever the redo stack is empty (`MainWindow::updateUndoRedoButtons`),
  and Undo whenever the undo stack is, which is the fresh-project state the sweep drove. Reproduced: after only the
  `setData` -> `declares` change, the new test still failed with `shortcuts.list has no row for control.redo`
  (`test-2-green.log`), which is how the second cause showed up.
- The shipped maps do name both commands: `src/gui/ShortcutPresets.cpp:49,54,59,64`.

## The fix (at the cause)

1. `src/gui/MainWindow.cpp:423-426` - Undo and Redo declare through `declares(...)` (the `controlCommand` property),
   like every neighbour. The `setData` call is gone; nothing read it (`m_undoAction` is only used in this file).
2. `include/CommandPalette.h:70-73`, `src/gui/CommandPalette.cpp:75-98,132-139` - `paletteMenuEntries(bar,
   includeDisabled = false)`: with the flag the walk also lists greyed-out actions (`leftOut()` helper keeps `walk`'s
   complexity down). Default `false` keeps the palette exactly as before: it runs what it lists.
3. `src/gui/ShortcutMap.cpp:89,110` (`bindings` and `apply`) and `src/gui/ShortcutsPage.cpp:76` (the read-only page
   built from the same walk) pass `true`, so the shortcut table, the presets, startup re-application of overrides, and
   the Help page all see the same set of actions. A key belongs to an action whether or not it can run right now.

Callers and siblings checked: `paletteMenuEntries` callers are `CommandPalette.cpp:340` (palette: unchanged,
default), `ShortcutMap.cpp` x2, `ShortcutsPage.cpp:76` and `CommandPaletteTest` (default). `ControlCommandsSurface`
(`actionItem`, `src/core/ControlCommandsSurface.cpp:149-158`) reads `controlCommand` first and `data()` as a fallback,
so the agent-surface report still resolves both actions (`AgentSurfaceReportTest` passes).

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | all four shipped maps map `control.undo` and `control.redo`, `unknown` is empty | `ShortcutsCommandsTest::everyShippedMapFindsUndoAndRedo` |
| reconfiguration | Ableton Live then Accessibility through the real Customise > Keyboard Shortcuts > Presets... menu, backup written, results log has no unknown command | `ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps` (assertion added) |
| state | Undo and Redo both forced disabled (fresh project) before applying | same `everyShippedMapFindsUndoAndRedo` (`greyOutEditAction`) |
| failure | unknown preset id still `NotFound` | existing `theShippedMapsApplyRoundTripAndLeaveABackup` |
| palette unchanged | disabled actions are still not offered by the palette | existing `CommandPaletteTest` (default flag) |
| audio thread | none: GUI-thread menu walk only, nothing per-period | n/a |
| platforms | plain Qt 5/6 API (`QAction`, `QMenuBar`), no new platform code | n/a |

## RED / GREEN (step 4 / 4b)

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-keyboard-shortcut-keymap-presets-3b4bd1c257a9.r1/logs`.
cwd is the worktree unless stated. The test builds and fails on its behaviour assertion without the product change
(it only uses code on the branch base).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test only) | `cmake --build build --target ShortcutsCommandsTest -j 4 > LOG/build-1-red.log 2>&1` | 0 |
| **RED run** | `cd build/tests && ctest -R '^ShortcutsCommandsTest$' --output-on-failure > LOG/test-1-red.log 2>&1` | **8**: `everyShippedMapFindsUndoAndRedo() '!commandBinding(command).id.isEmpty()' returned FALSE. (shortcuts.list has no row for control.undo)` |
| first fix only (`setData` -> `declares`) | build `LOG/build-2-green.log` (0), `ctest -R '^ShortcutsCommandsTest$'` > `LOG/test-2-green.log` | 8: `no row for control.redo` (second cause, see above) |
| GREEN build | `cmake --build build --target zene ShortcutsCommandsTest CommandPaletteTest AgentSurfaceReportTest ShortcutsPageTest AccessibilityWalkTest MenuRefusalNoticeTest PanelShortcutsTest PluginShortcutsTest CommandFormTest -j 4 > LOG/build-3-green.log 2>&1` | 0 |
| **GREEN run** | `cd build/tests && ctest -R '^ShortcutsCommandsTest$' --output-on-failure > LOG/test-4-green.log 2>&1` | **0** |
| 4b: save product patch | `git diff -- src/gui/MainWindow.cpp src/gui/CommandPalette.cpp include/CommandPalette.h src/gui/ShortcutMap.cpp src/gui/ShortcutsPage.cpp > LOG/fix.patch` | 0 |
| 4b: revert | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target zene ShortcutsCommandsTest -j 4 > LOG/build-4-proof-red.log 2>&1` | 0 |
| **4b: RED again** | `cd build/tests && ctest -R '^ShortcutsCommandsTest$' --output-on-failure > LOG/test-6-proof-red.log 2>&1` | **8** (`shortcuts.list has no row for control.undo`) |
| 4b: restore | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target zene ShortcutsCommandsTest -j 4 > LOG/build-5-proof-green.log 2>&1` | 0 |
| **4b: GREEN again** | `cd build/tests && ctest -R '^ShortcutsCommandsTest$' --output-on-failure > LOG/test-7-proof-green.log 2>&1` | **0** |

### GUI harness (the reported interaction, real menus)

`ShortcutsPageTest::theCustomiseListOffersTheShippedKeyboardMaps` opens Customise > Keyboard Shortcuts..., then drives
the Presets... menu: Ableton Live, then Accessibility. It now also asserts the results log has no `Unknown:` line
followed by a command.

| Step | Command | EXIT |
| --- | --- | --- |
| first attempt (assertion too blunt: the log always prints an empty `Unknown:` label) | `LOG/test-8-gui-green.log`, `LOG/test-9-gui-red.log` | 1 / 1 (not used as evidence; assertion tightened to a regex on `Unknown:` followed by text) |
| GUI GREEN + screenshot | `cmake --build build --target zene ShortcutsPageTest -j 4 > LOG/build-8-gui-green.log 2>&1` (0); `cd build/tests && ZENE_SHORTCUTS_LIST_SHOT=LOG/shortcuts-list-presets.png ./ShortcutsPageTest theCustomiseListOffersTheShippedKeyboardMaps > LOG/test-10-gui-green.log 2>&1` | **0** |
| GUI RED (product patch reverted, rebuilt `LOG/build-9-gui-red.log` = 0) | `cd build/tests && ./ShortcutsPageTest theCustomiseListOffersTheShippedKeyboardMaps > LOG/test-11-gui-red.log 2>&1` | **1** |
| restore | `git apply LOG/fix.patch` | 0 |

Without the fix the results log reads `Imported: 3 / Mapped: project.open, project.save, transport.record / Unknown:
control.redo, control.undo` for Ableton Live (and `Imported: 5`, same Unknown for Accessibility) - exactly the sweep's
observation. With it: `Imported: 5` / `Mapped: control.redo, control.undo, project.open, project.save,
transport.record` / empty `Unknown:` and `Imported: 7` for Accessibility.

Screenshot: `LOG/shortcuts-list-presets.png`, sha256 `6b788265e684c0d22e2d793e8eb4f8620ff94ae17e107feaded45b82deec8e24`
(the dialog's own `grab()` after the drive, 1040x640: the table, the Presets... button, and the results log naming
`Mapped: control.redo, control.undo, ...` and an empty `Unknown:`). Its driver is the test above, via
`ZENE_SHORTCUTS_LIST_SHOT`; the offscreen platform has no raise(), as in the gui-1202 report.

### Family and gates

| Step | Command | EXIT |
| --- | --- | --- |
| final build (fix restored) | `cmake --build build --target zene ShortcutsCommandsTest CommandPaletteTest AgentSurfaceReportTest ShortcutsPageTest AccessibilityWalkTest MenuRefusalNoticeTest PanelShortcutsTest PluginShortcutsTest CommandFormTest -j 4 > LOG/build-10-final.log 2>&1` | 0 |
| family | `cd build/tests && ctest -R '^(ShortcutsCommandsTest\|CommandPaletteTest\|AgentSurfaceReportTest\|ShortcutsPageTest\|AccessibilityWalkTest\|MenuRefusalNoticeTest\|PanelShortcutsTest\|PluginShortcutsTest\|CommandFormTest)$' --output-on-failure > LOG/test-12-final-family.log 2>&1` | 0 (9/9 passed) |
| gates | `FEATURE_CHECK_LOG_DIR=LOG python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` | 0 - `RESULT: PASS` (all eight gates, complexity and file-length "no new item in your files") |

## Self-check

1. **Fails without the fix, passes with it.** 4b above: reverted -> `test-6-proof-red.log` exit 8; restored ->
   `test-7-proof-green.log` exit 0. The pre-fix run against untouched product code is `test-1-red.log`, exit 8.
2. **Deterministic.** No sleep or timer: the test sets Undo/Redo disabled directly (`greyOutEditAction`) and reads the
   command's own reply (`unknown`, `mapped`). The backup file name carries a timestamp, but no assertion reads it.
3. **Complete, at the cause.** Two causes, both fixed; the siblings that read the same walk (`bindings`, `apply`, the
   page) were moved together; the palette keeps its behaviour by default.
4. **No collateral damage.** No command, schema, config key or project format changed (no `commands_snapshot.json`
   change). Saved overrides load as before; the only difference is that an override on a greyed-out action is now
   applied at startup too (`apply`), where before it was skipped until a later walk.
5. **Not claimed:** ALREADY-FIXED / FALSE-POSITIVE.
6. **Unverified:** no TSan on this box. The change is GUI-thread only (menu walk), no new shared state.

## Other findings (not fixed here)

- `src/gui/MainWindow.cpp:480,500,507` still declare `midi.learn_toggle`, `midi.retro_capture_arm` and
  `midi.retro_capture_to_clip` with `setData` only, so the shortcut table's Command column is empty for those three
  rows (no shipped preset names them, so no preset is affected). The agent-surface report still resolves them through
  its `data()` fallback. Left alone: outside this finding.
- The results log always prints an empty `Unknown:` / `Invalid:` / `Conflicts:` label; hiding empty lines would read
  better.

Delegation: none. Haiku and DeepSeek were both unavailable this session (rate-limit / stalled-session notices in the
brief), so I ran the searches, builds and tests myself.
