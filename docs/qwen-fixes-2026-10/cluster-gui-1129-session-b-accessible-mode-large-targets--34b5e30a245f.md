FIXED

# gui-1129-session-b-accessible-mode-large-targets--34b5e30a245f - accessible sizing expands the shell beyond the screen

## Verdict: REAL

Reproduced before any edit: with accessible mode on and the note editor in the shell, the shell's layout minimum was
1705 px (editor 1281 px), and the real `zene` binary's `window.screenshot` was **1762 px wide** on the 1600 px working
size - the exact width in the finding.

## Cause (file:line)

Not the splitters (`src/gui/shell/Shell.cpp:186` only stops a pane collapsing; it is what lets the minimum reach the
window, but the minimum itself comes from the pane contents). The widest rigid content is the note editor's toolbar:
`src/gui/noteeditor/NoteEditorToolbar.cpp` (`buildToolbar`, was line 141) laid ~16 icon buttons, a combo box and two
text buttons in a plain `QHBoxLayout` with no overflow. Accessible mode makes each button `tokens::targetSize()` = 44 px
(`src/gui/shell/DesignTokens.cpp:257`, `ShellChrome.cpp:133`) and spaces them `targetSpacing` apart
(`DesignTokens.cpp:273`), so the row's minimum (and the editor's) was 1281 px; with the 200 px Inspector and 220 px
Browser minimums (`Shell.cpp:204-205`) the window grew past the screen and the Browser was clipped.

## Fix

The toolbar now sits in a `ShellOverflowRow` (the shell's existing fit-or-More row, used by the footer):
- `include/ShellOverflow.h`, `src/gui/shell/ShellOverflow.cpp`: `ShellOverflowRow::addFixed(QWidget*)` (a widget that
  never overflows - the grid combo and the two text buttons - and counts in the row's minimum), `setSpacing(int)`, and a
  `minimumSizeHint` that is the More button + fixed widgets + group gaps. The footer has no fixed widgets, so its
  minimum is unchanged.
- `include/NoteEditor.h`, `src/gui/noteeditor/NoteEditorToolbar.cpp`, `NoteEditorMenus.cpp`: the six `add*` helpers take
  the overflow row; the tools keep first (keep=2), Step/Record/Quantise next (1), the rest overflow first, into a
  "More note tools" menu (every control stays one click away). The scale button refits the row when its name changes.
Nothing on the audio thread, no command, no save format changed; non-accessible mode only differs in that the
toolbar can now shrink below its old minimum (nothing moves while it fits).

## Regression tests

- `tests/src/gui/AccessibleShellSizingTest.cpp` (ctest `AccessibleShellSizingTest`; starts with ui/density=accessible):
  `theAccessibleShellsMinimumFitsA1600PixelScreen` (shell min width <= 1600) and
  `everyToolbarControlIsOnTheBarOrInItsMoreMenu` (at 1300 px every toolbar button is visible or in More; Paint stays).
- `tests/control-accessible-shell.py` (ctest `ControlAccessibleShell`): the real binary, accessible config, Edit view,
  `window.screenshot` width <= 1600. Screenshot: `logs/accessible-shell-note-editor.png`
  sha256 3fc04252c450b0cd05620e4b37c40ac4965e79f6ceeab8e73dfd69a1eba8c515 (Browser visible, More chevron at the toolbar's end).

## Commands and EXIT codes (logs in the run's logs folder)

| Step | Command | EXIT |
|---|---|---|
| regenerate build tree | `cmake --build build --target rebuild_cache` (cfg-2.log) | 0 |
| probe RED (before edit) | `ctest -R AccessibleShellSizingTest` (test-1.log: shell minimum width 1705, editor 1281) | 8 |
| GREEN build | `cmake --build build --target AccessibleShellSizingTest` / `zene` / `NoteEditorTest` (build-green.log) | 0 / 0 / 0 |
| GREEN family | `ctest -R "AccessibleShellSizing\|NoteEditor\|ItemListButtons\|Shell\|WorkspaceAccess\|Accessib\|TouchWorkspace\|ControlAccessibleShell\|ControlShell"` (test-green.log) | 8 (see below) |
| 4b reverse | `git diff -- <5 product files> > fix.patch && git apply -R fix.patch` | 0 |
| RED build | `cmake --build build --target AccessibleShellSizingTest` / `zene` / `NoteEditorTest` (build-red.log, run by the delegate; no error lines) | 0 / 0 / 0 |
| RED run | `ctest -R AccessibleShellSizing` (test-red.log: `minimum <= 1600 returned FALSE (1705)`, `the note editor's toolbar has no overflow row`) | 8 |
| RED driver | `ctest -R "ControlAccessibleShell\|ControlNoteEditor"` (test-red-control.log: `width=1762`) | 8 |
| re-apply | `git apply fix.patch` | 0 |
| GREEN driver (screenshot) | `python3 tests/control-accessible-shell.py build/zene <logs>` (gui-driver.log) | 0 |
| gates | `feature_check.py <worktree>` (gates-2.log, after the commit; gates-1.log was before it and failed only because the new test was uncommitted, so the recipe did not yet derive it) | 0 - all 8 PASS |

GREEN family result: 16 of 19 pass, including AccessibleShellSizingTest, NoteEditorTest, ItemListButtonsTest, ShellTest,
ShellHomesTest, ShellFloatButtonTest, ShellLayoutTest, WorkspaceAccessTest, NoteEditorFlTest, NoteEditorStepInputTest,
AccessibilityHelperTest, AccessibilityWalkTest, TouchWorkspaceTest, ControlShell, ControlTouchWorkspace,
ControlAccessibleShell. The three others are not caused by this change:
- `KnobAccessibleTargetSizingTest`, `KnobAccessibleNullItemTest`: Not Run - ctest cannot find `build/tests/KnobKeyboardTest`
  (the executable is not built in this tree).
- `ControlNoteEditor`: fails on `a real instrument is available for the conversion (devices=[])`, and it fails the same
  way with the fix reversed (test-red-control.log) - this box has no instrument plugin.

## Not verified

No TSan here (nothing touched is threaded: GUI-thread widget layout only). Other screen sizes and the real Browser/Inspector
panel contents were not measured beyond the shell test (plain widgets in the other panels) and the real-binary screenshot.

## Other findings

- In accessible mode `window.note_editor_set` is refused: `result.row_height: 52 is above the maximum 40`
  (`src/gui/ControlCommandsNoteEditor.cpp:242` caps `row_height` at 40; `NoteCanvas.cpp:77` returns `targetSize()` rows in
  accessible mode, 52 px). Seen when ZENE_CONTROL_CHECK_RESULTS is on. Not fixed here.
- In the screenshot the expression-lane combo shows "Veloci" (fixed width 84, `NoteEditorToolbar.cpp` `buildLaneChooser`)
  - its text is cut in accessible mode.

## Self-check

- **Test fails reverted, passes with the fix.** `fix.patch` (the 5 product files) reversed: `ctest -R AccessibleShellSizing`
  EXIT=8 (1705 px minimum; no overflow row) and `ctest -R ControlAccessibleShell` EXIT=8 (`width=1762`); fix re-applied and
  rebuilt: both pass (test-green.log, gui-driver.log EXIT=0). The test builds and fails on its behaviour assertions with
  the product change reversed (it only uses `ShellOverflowRow::moreButton`, `NoteEditor` and `Shell`, which exist on the base).
- **Deterministic.** No sleeps, timers or timestamps: `resizeEvent` calls `ShellOverflowRow::refit()` synchronously, the
  test reads `minimumSizeHint()` and the More menu's `overflowed()` list after `qWaitForWindowExposed`, and the process
  starts with ui/density=accessible written into its config before anything reads `appearance::startedWith()`.
  The driver reads the screenshot width of a headless offscreen window of fixed size.
- **Cause and completeness.** All six toolbar builders (`addToolButtons`, `addGridControls`, `addFoldControls`,
  `addScaleButton`, `addNotesMenu`, `addViewButtons`) moved to the row together; the only other `ShellOverflowRow`
  user is the footer (`ShellChrome.cpp:474`), whose behaviour is unchanged (no fixed widgets, same minimum). The tests that
  find toolbar buttons (`NoteEditorTest`, `ItemListButtonsTest`, `NoteEditorFlTest`, `NoteEditorStepInputTest`) pass.
  Not measured: other panels' toolbars in accessible mode (arranger, mixer, devices); with plain widgets for them the shell
  fits, and in the real binary's Edit view the window stays at 1600.
- **Collateral.** No saved data, command, schema or audio code changed. The toolbar's buttons are the same objects, actions
  and shortcuts; at widths where everything fits (every non-accessible case in the existing tests) they all stay visible. When
  space is short, the controls that go into More are still reachable, with their action/check/`controlCommand` property.
  No limit was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable (verdict FIXED).

Delegation: Haiku built and ran the probe, the GREEN builds and the family ctest, and read the logs (it ran out of starts
before the RED run; its wrong guess of two stale Knob targets was my brief's error, from an earlier summary). DeepSeek ran the
RED build + tests and the GREEN rebuild; I re-ran the RED ctest myself because its logs were not in the log folder, and read
and verified every diff and log line cited here.
