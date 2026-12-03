FIXED

# cluster gui-1203-session-b-accessible-mode-large-targets--3b4bd1c257a9 - the main window runs below the screen in accessible mode

GUI sweep 050/m0-train-61 (review O12, "first impression"): with accessible mode enabled and the app restarted on a
1600x1000 display, the main window listing said `1600x1055` (later `1600x1057`) and the bottom workspace controls were
cut by the lower edge. The sweep's own evidence
(`.../ux-sweep/session/runs/m0-train-61/chunk-09/events.jsonl:105` and `:124`):

```
0x200011  MAIN 'Untitled - Zene Studio 0.4.0-alpha.10042+30e6778' at 0,0 size 1600x1055
0x200011  MAIN 'Untitled* - Zene Studio 0.4.0-alpha.10042+30e6778' at 0,0 size 1600x1057
```

and that driver's screen has **no window manager** (`ux-sweep/gui.py:217`, `QT_QPA_XCB_GEOMETRY=1600x1000+0+0`), so
those numbers are the window itself, not decorations: the client really was 55 px taller than the display.

## Round 2: what was sent back, and what changed

1. **[test-proves-nothing] the capture passed with the product reverted.** Correct, and it was unprovable as built:
   the old driver used the 1600x1000 display where this box's accessible minimum is only 806 px, and the offscreen
   platform's own working-size growth (`src/gui/shell/Shell.cpp:169-176`, an agent's 1600x1000 for
   `window.screenshot`) masks start-up geometry on any smaller display. The driver now drives a **reachable
   configuration whose layout minimum really is taller than the display**: accessible mode, the **Mixer docked in the
   lower panel** (its own layout asks for 1044 px in accessible mode here, measured
   `LOG/test-2-probe.log`), on the finding's **1600x1000 display**, then re-applies the window through the product's
   own **Window > Always on Top** (`window.stay_on_top`, which re-creates and re-shows the window - the same "show
   this layout" step a restart makes). Rebuilt with the product reverted the driver now **fails** (EXIT 1,
   window 1600x1044 on a 1600x1000 display, capture 1600x1044); with the fix it **passes** (EXIT 0, window
   1600x1000). Both runs are in the table below and the two captures are kept side by side.
2. **[regression] the fixture failed on Qt 5 before its behavioural assertions.** Correct: `main()` wrote a
   1366x768 screen with the offscreen platform's `configfile` option, which Qt 5 ignores (its offscreen screen is
   800x600), and the test then asserted that exact size. The fixture now **reads** the display's available geometry
   instead of asserting a size, and holds the same behavioural rules on any screen: the window's minimum must fit the
   display, and the window asked for the whole display must be no larger than it. Verified on this box at both
   1366x768 and - to stand in for Qt 5's screen - **800x600**: with the fix the test passes at both
   (`LOG/test-3-green-800x600.log`, `LOG/test-6-green-final.log`), and with the product reverted it fails at both
   (`LOG/test-4-red-800x600.log`: `needs 949x858 ... more than the 800x600 display has ... 258 px below the lower
   edge is cut`; `LOG/test-5-red-1366.log`: `... 1366x858 ... 90 px below ...`). No Qt 5 toolkit is installed here, so
   Qt 5 itself is not run - what was Qt-5-incompatible (the exact-screen assumption) is gone, and the 800x600 run is
   the same screen Qt 5 supplies.

The product change itself is unchanged from round 1 and still green.

## Verdict: REAL (the window's own minimum, not the size request)

`src/gui/MainWindow.cpp:216` asks for `resize(1600, 1000)`, the display's height exactly - but Qt never makes a window
smaller than its layout's minimum, and in accessible mode the shell's minimum can be taller than the display. Measured
this session on the real application in accessible mode (temporary probe in `tests/src/gui/MainWindowTest.cpp`, since
reverted; `LOG/test-2-probe.log`):

```
PROBE centre=arranger bottom=detail window minimum 949x806
PROBE centre=arranger bottom=mixer  window minimum 949x1044     <- taller than a 1000 px display
PROBE centre=launcher bottom=mixer  window minimum 1564x1044
```

and the explicit minimum the layout pinned on the window (round 1 probe, same product code):
`minimumSize 949x858 minimumSizeHint 949x768 constraint 0`. So clamping only the request would not have moved the
1600x1044/1055 window by one pixel; the minimum is the cause, and it is what the fix bounds.

## The fix (`src/gui/MainWindow.cpp`, `include/MainWindow.h`)

- `MainWindow::minimumSizeHint()` (`src/gui/MainWindow.cpp:319-331`, declared `include/MainWindow.h:69-72`): the
  window's minimum is the layout's, bounded to the available geometry of the screen it is on. The screen is the
  ceiling; past it the shell squeezes its own panels instead of the window hanging off the display.
- `MainWindow::MainWindow()` (`src/gui/MainWindow.cpp:201-204`): `layout()->setSizeConstraint(QLayout::SetNoConstraint)`
  so the layout no longer pins that unbounded minimum on the window as an explicit one.
- `#include <QScreen>` (`:41`), `#include <QLayout>` (`:37`). No other product line changed; no command, no save
  format, no undo step, nothing on the audio thread.

Siblings checked: `gui::mainwindowgeometry::placement` / `showRestored` (`src/gui/MainWindowGeometry.cpp:73-95`)
already fit a remembered place and now cannot be grown past the screen by the minimum; `toolwindows::fitted`
(`src/gui/ToolWindowMemory.cpp`) is untouched; `src/gui/shell/Shell.cpp:169-176` (the offscreen-only working size) is
untouched and is spent before the test measures.

## Regression test

`tests/src/gui/MainWindowScreenFitTest.cpp` (new target, `tests/CMakeLists.txt:1375-1380`, `tests/fork-sources.txt`,
`tests/all-sources.txt`). The real application, `ui/density="accessible"` written into its config before anything reads
`appearance::startedWith()`, over its own offscreen display (1366x768 through the platform's `configfile` seam on
Qt 6; whatever the plugin supplies on Qt 5), then the window asked for exactly that display and held to three rules:

1. the window's minimum is no larger than the display (the defect's invariant);
2. the window itself is no larger than the display (the sweep's 1600x1055 on a 1600x1000 screen);
3. its top-left is on the display.

No wall clock, no sleeps, no `QSKIP`/`QEXPECT_FAIL`: one `qWaitForWindowExposed` (an exposure wait), one
`processEvents()`, geometry reads. The test does not assert the screen's size, so it runs unchanged on Qt 5's 800x600
screen and on Qt 6's configfile screen.

## GUI harness (the changed entry point in use)

`LOG/proof_driver.py` (round 2) drives the real `build/zene` over the control socket: accessible config, a 1600x1000
display written before the process starts, the Mixer docked through `window.toggle` (View > Mixer), then
`window.stay_on_top` (Window > Always on Top) which re-creates and re-shows the window, then the product's own
`window.screenshot`. Command and results are in the table; the two captures are:

- with the fix: `LOG/proof/accessible-window-1600x1000.png`, 1600x1000, sha256
  `987b7c4496c8ed55ea9aac3ee672431cd572fc21ccc6555b56fa905cb63aede2`;
- with the product reverted: `LOG/proof/reverted-window-1600x1000.png`, **1600x1044** (the window 44 px below the
  lower edge), sha256 `6d095cc975b423585d486fc02ad0289ad0a49fcfb20d27e0dd57241c6816323c`.

## Commands and EXIT codes (every one copied from the log named beside it)

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-b-accessible-mode-large-targets--3b4bd1c257a9.r2/logs`

| Step | Command | EXIT | Log |
|---|---|---|---|
| measurement: the window's minimum per docked panel | `cd build/tests && ./MainWindowTest probePanelMinimums` | 0 | `test-2-probe.log` (`bottom=mixer ... 949x1044`) |
| build, fixed product | `cmake --build build --target zene MainWindowScreenFitTest -j4` | 0 | `build-1-fixed.log` |
| **driver, fixed product** | `ZENE_WORKTREE=$PWD python3 LOG/proof_driver.py build/zene LOG/proof/accessible-window-1600x1000.png` | **0** | `gui-harness-1-fixed.log`, `gui-harness-3-green.log` (window 1600x1000) |
| product diff to revert | `git diff 30e6778447 -- src/gui/MainWindow.cpp include/MainWindow.h > LOG/fix.patch` | 0 | 63 lines, 24 insertions |
| revert | `git apply -R LOG/fix.patch` | 0 | |
| build, reverted product | `cmake --build build --target zene MainWindowScreenFitTest -j4` | 0 | `build-3-red.log` |
| **driver, reverted product** | same driver command, capture `LOG/proof/reverted-window-1600x1000.png` | **1** | `gui-harness-2-red.log`: `the window is no larger than the 1600x1000 display it opened on FAILED - window=1600x1044 display=1600x1000` |
| **RED** (test, 1366x768, product reverted) | `cd build/tests && ctest -R '^MainWindowScreenFitTest$' --output-on-failure` | **8** | `test-5-red-1366.log`: `the window needs 949x858 at least, more than the 1366x768 display has; the window is 2,2 1366x858 ... 90 px below the lower edge is cut` |
| **RED** (test, 800x600 - the Qt 5 screen, product reverted) | same, with the fixture's screen at 800x600 | **8** | `test-4-red-800x600.log`: `... more than the 800x600 display has; ... 949x858 ... 258 px below the lower edge is cut` |
| restore | `git apply LOG/fix.patch` | 0 | |
| build, fixed product | `cmake --build build --target zene MainWindowScreenFitTest -j4` | 0 | `build-9-green-final.log` |
| **GREEN** (test, 1366x768) | `ctest -R '^MainWindowScreenFitTest$' --output-on-failure` | **0** | `test-6-green-final.log` (100% out of 1) |
| **GREEN** (test, 800x600 - the Qt 5 screen) | same, fixture's screen at 800x600 | **0** | `test-3-green-800x600.log` (100% out of 1) |
| GREEN family (14 tests) | `ctest -R '^(MainWindowScreenFitTest\|MainWindowTest\|MainWindowGeometryTest\|MixerModesTest\|ShellTest\|ShellHomesTest\|ShellLayoutTest\|AccessibleShellSizingTest\|MixerPopOutFitTest\|ShellSecondScreenTest\|ShellFloatButtonTest\|MixerMeteringTest\|TouchWorkspaceTest\|NoteEditorTest)$' --output-on-failure` | 0 (14/14) | `test-7-family.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped) | 0 | `gates-1.log`: 8/8 PASS, `RESULT: PASS` |

## Self-check

- **A decision with evidence.** REAL: the sweep's two listings (quoted above), the measured accessible minimum of the
  real window with the Mixer docked (`LOG/test-2-probe.log`: `949x1044`, taller than a 1000 px display), and the
  explicit minimum the layout pinned (`minimumSize 949x858 minimumSizeHint 949x768`).
- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** `LOG/fix.patch`
  (the two product files) reversed with `git apply -R` (EXIT 0), rebuilt (EXIT 0), run: **EXIT 8**; re-applied
  (`git apply`, EXIT 0), rebuilt (EXIT 0), run: **EXIT 0**. The test builds and runs against the reverted product (its
  RED is a behaviour failure with a readable message, not a compile failure), at 1366x768 and at 800x600.
- **The GUI capture is affected by the fix, and that is recorded.** The round-2 driver fails with the product reverted
  (EXIT 1, window 1600x1044 on a 1600x1000 display) and passes with it (EXIT 0, 1600x1000); both captures and their
  sha256 values are above. The configuration is reachable: accessible mode, the Mixer docked below (View > Mixer), the
  window re-shown (Window > Always on Top), all through the product's own commands.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The only seam is the display: `main()` writes a
  1366x768 screen into a `QTemporaryDir` and sets `QT_QPA_PLATFORM=offscreen:configfile=...` before `QApplication`
  (Qt 5 ignores the option and supplies its own 800x600 screen - the test reads the display either way). The rest is
  one `resize()` to the display, one `qWaitForWindowExposed`, and geometry reads. No sleeps, timers, `QTRY` polling,
  `QSKIP` or `QEXPECT_FAIL`.
- **The fix is at the cause and complete.** Both halves of what grew the window are addressed: the minimum is bounded
  by the screen (`minimumSizeHint`) and the layout no longer overrides it with an explicit unbounded minimum
  (`SetNoConstraint`). The remembered-geometry path, the tool-window placement and the offscreen working size were
  checked and are unchanged; the 14-test GUI family is green.
- **No collateral damage.** No file format, project data, command, schema or limit changed. On a screen with room the
  window's minimum is exactly what it was (the hint is the layout minimum there), so nothing is squeezed that could
  not be squeezed before; old projects and saved layouts are not read by this change.
- **Realtime, undo, commands.** Nothing added runs on the audio thread: a size hint and a layout constraint in the
  main window's construction. No allocation, lock, wait or log was added to any render, process or play path; no undo
  step and no control command was added, so the `ControlCommandsSnapshot` canary is untouched.
- **Registration and gates.** `tests/src/gui/MainWindowScreenFitTest.cpp` is in `tests/CMakeLists.txt`,
  `tests/fork-sources.txt` and `tests/all-sources.txt`; `feature_check.py`: 8/8 PASS, `RESULT: PASS`, unpiped exit 0
  (`LOG/gates-1.log`).
- **ALREADY-FIXED / FALSE-POSITIVE: not applicable.** The verdict is FIXED; the RED driver and RED test runs above
  are the shipped code with the fix reversed.
- **Not verified.** No Qt 5 toolkit on this box: the Qt 5 case is covered by removing the exact-screen assumption and
  by running the fixture on the 800x600 screen Qt 5 supplies, not by running Qt 5 itself. The `xcb` platform cannot
  load here (`libxcb-cursor0` absent; `libxcb-cursor*` is not installed anywhere and there is no package manager
  access), so the sweep's exact X11 session could not be replayed; the defect is reproduced over the offscreen
  platform with the same numbers. Other screen sizes were not measured beyond 800x600, 1366x768 and 1600x1000. No
  TSan here; nothing touched is threaded.

## Other findings

- The offscreen platform's working-size growth (`src/gui/shell/Shell.cpp:169-176`) raises the window to at least
  1600x1000 whatever the emulated screen is, so a start-up capture on a smaller emulated display shows the window past
  the edge in both the fixed and the unfixed build. It is deliberate (an agent's `window.screenshot` size) and was
  left alone; the driver therefore re-shows the window through a product action instead of relying on start-up.
- The offscreen platform draws a 2 px border round the client, so a client of exactly the display's size reports a
  `frameGeometry()` 4 px larger; the test measures the window itself (what the sweep's window-manager-less listing
  showed) and says so in its failure message.
- `ui/scale` scales the rendered screenshot (device pixels) as well as the interface: at scale 1.3 a 1600x1000
  logical window captures as 2080x1300 (`LOG/gui-probe-scale-1.3.log`). Nothing to fix here, but a driver that compares
  `window.screenshot` sizes against logical geometry must keep the scale at 1.
