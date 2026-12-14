FIXED

# cluster gui-1202-session-accessible-mode-enlarges-control-6df5d524a1d5 — accessible mode clips the docked note editor at 1600x1000

LOGS = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-accessible-mode-enlarges-control-6df5d524a1d5.r1/logs`

## Verdict: REAL

Measured with a probe in `AccessibleShellSizingTest` (accessible mode, Arrange view, 1600x1000, note editor docked in the
bottom region; `LOGS/test-1.log`):

```
NoteEditor   noteEditor      QRect(0,28 1076x224)  minHint 320
ShellPanel   shellPanel_detail QRect(0,48 1076x252) minHint 348
QWidget      shellBottom     QRect(0,594 1076x300) min 120 minHint 396
```

The bottom region is 300 px (`include/DesignTokens.h:127` `bottomHeight`, `src/gui/shell/Shell.cpp:211`). Its tabs
(`ShellRegionTabs.cpp:91`, targetSize+xs = 48) and panel header (28) leave the editor 224 px, but the editor needs 320
(toolbar `NoteEditorToolbar.cpp:159` = targetSize+2*xs, plus ruler, lanes and scrollbars). The host also carried an
explicit minimum of 120 px (`Shell.cpp:206`, before the fix) which overrides the layout's own `minimumSizeHint` (396), so
a splitter drag squeezed the editor to 44 px (`LOGS/test-3.log`).

## Fix

`src/gui/shell/Shell.cpp` (`Shell::buildBody`): in accessible mode the bottom host gets no explicit minimum
(`setMinimumHeight(0)`), so `QSplitter` falls back to the host's `minimumSizeHint` — what the panel it holds needs.
Standard mode keeps the fixed 120 px exactly as before (no change to first-run layout or saved sizes there).
Siblings checked: Left/Right hosts only set minimum *widths* (`Shell.cpp:204-205`), which accessible sizing does not
change; the Centre region has no explicit minimum already.

## Regression tests (`tests/src/gui/AccessibleShellSizingTest.cpp`, process starts with `ui/density=accessible`)

- `theDockedNoteEditorIsNotClippedAt1600x1000`: editor height >= its `minimumSizeHint().height()` at 1600x1000.
- `theBottomRegionCannotBeSqueezedBelowItsEditor`: after dragging the vertical splitter to leave 100 px for the bottom,
  the editor is still at least its minimum.
No timers, sleeps or waits; they read geometry after `processEvents()`.

## Commands and exit codes

| step | command | EXIT |
| --- | --- | --- |
| build + run with fix | `cmake --build build --target zene AccessibleShellSizingTest -j4 > LOGS/build-2.log`; `cd build/tests && ./AccessibleShellSizingTest > LOGS/test-2.log` | 0 / 0 (6 passed) |
| 4b: reverse fix | `git diff -- src/gui/shell/Shell.cpp > LOGS/fix.patch && git apply -R LOGS/fix.patch` | 0 |
| rebuild reversed | `cmake --build build --target zene AccessibleShellSizingTest -j4 > LOGS/build-3.log` | 0 |
| test reversed | `./AccessibleShellSizingTest > LOGS/test-3.log` | **2** (both new cases fail: `the note editor is 224 px tall and needs 320`; `squeezed: the note editor is 44 px tall and needs 320`; 4 passed, 2 failed) |
| re-apply | `git apply LOGS/fix.patch` | 0 |
| rebuild + test restored | `cmake --build ... > LOGS/build-4.log`; `./AccessibleShellSizingTest > LOGS/test-4.log` | 0 / 0 (6 passed) |
| family | `cmake --build build --target ShellTest ShellFloatButtonTest ShellHomesTest PanelShortcutsTest AccessibleShellSizingTest -j4 > LOGS/build-5.log`; `cd build/tests && ctest -R '^(ShellTest\|ShellFloatButtonTest\|ShellHomesTest\|PanelShortcutsTest\|AccessibleShellSizingTest)$' --output-on-failure > LOGS/test-5.log` | 0 / 0 (5/5) |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-accessible-shell.py build/zene LOGS > LOGS/driver-2.log` | 0 |
| gates | `python3 .../qwen/feature_check.py <worktree> > LOGS/gates-2.log` | 0 (RESULT: PASS; the first run `gates-1.log`, exit 1, flagged `check_docked_editor` CCN 13, which I split) |

GUI harness: `tests/control-accessible-shell.py` gained `check_docked_editor` (Arrange view, accessible config, detail
panel docked in the bottom region, `window.screenshot`). Screenshot `LOGS/accessible-shell-docked-note-editor.png`
(sha256 `6e87269975f7545bfcba6ba8e7fdb32965b63fb9f77faddf8ccbe94ad0ff0b05`) shows the Note Editor panel with its full
toolbar, ruler, canvas and lane in the bottom region. The harness checks region/visibility and writes the image; the
geometry assertion is in the C++ test (there is no widget-geometry control command).

## Unverified

- The sweep's saved-layout case was not reproduced separately; the splitter-squeeze test covers a small stored bottom size.
- With the Mixer docked in the bottom (min hint ~474 in the 1114 report) accessible mode now keeps that region as tall as
  the panel needs; I did not measure the resulting arranger height on screens shorter than 1000 px.

## Self-check

- **Regression test fails without the fix and passes with it:** EXIT 2 (`LOGS/test-3.log`) reversed; EXIT 0 (`LOGS/test-4.log`) restored.
- **Deterministic:** no sleeps/timers; synchronous `processEvents()` and geometry reads only.
- **Fix at the cause, siblings checked:** the explicit 120 px minimum on the bottom host; Left/Right/Centre reviewed above.
- **No collateral damage:** standard mode untouched (`tokens::accessibleMode()` false keeps 120); no data or save format change; family 5/5.
- **Realtime/undo/commands:** GUI layout only; no audio-thread code, no undo, no new control command.
- **Registration:** no new product file; `Shell.cpp` and the test were already registered (feature_check PASS).

## Other findings

None.

Delegation: Haiku ran the probe build/test, the red/green/restored build-and-test sequence, and the GUI driver + family ctest runs; I read the logs and diffs and made the fix myself.
