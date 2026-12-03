FIXED

# cluster gui-1203-session-b-accessible-mode-large-targets--3b4bd1c257a9 - the main window runs below the screen in accessible mode

GUI sweep 050/m0-train-61 (review O12, "first impression"): with accessible mode enabled and the app restarted on a
1600x1000 display, the main window listing said `1600x1055` (later `1600x1057`) and the bottom workspace controls were
cut by the lower edge. The sweep's evidence, re-read this session
(`.../ux-sweep/session/runs/m0-train-61/chunk-09/events.jsonl:105` and `:124`):

```
0x200011  MAIN 'Untitled - Zene Studio 0.4.0-alpha.10042+30e6778' at 0,0 size 1600x1055
0x200011  MAIN 'Untitled* - Zene Studio 0.4.0-alpha.10042+30e6778' at 0,0 size 1600x1057
```

and that driver's screen has **no window manager** (`ux-sweep/gui.py:217`, `QT_QPA_XCB_GEOMETRY=1600x1000+0+0`), so
those numbers are the window itself, not decorations: the client really was 55 px taller than the display.

## Verdict: REAL (the window's own minimum, not the size request)

`src/gui/MainWindow.cpp:216` asked for `resize(1600, 1000)`, which is the display's height exactly - but Qt never
makes a window smaller than its layout's minimum, and in accessible mode the shell's minimum is taller than a
1000 px display. Measured this session on the real application in accessible mode (probe in
`tests/src/gui/MainWindowTest.cpp`, since reverted; `LOG/test-5-probe.log`, `LOG/test-6-probe-standard.log`):

```
accessible 1, screen available 800 x 800
window minimum 949 x 806, size 1600 x 1000        <- the window cannot be shorter than 806 px here
shell minimum 949 x 743                           (header 44, body 637, footer 44)
  shellBottom min 498 x 413 -> ShellPanel detail 365 -> NoteEditor 337 (toolbar 52, ruler+canvas+lanes 285)
accessible 0 (standard density): window minimum 847 x 438
```

Accessible mode roughly doubles the shell's vertical minimum (438 -> 806 px on this box, whose fonts are smaller than
the sweep's), and the window is grown to that minimum by Qt / by the platform's maximise, which is why the listing is
1055 px on a 1000 px screen and the footer is cut. So Luna's "requests 1600x1000 without fitting it" is right about
the symptom path (a request that is not bounded by the screen) but the mechanism is the minimum: clamping only the
request would not have moved the 1055 px window by one pixel.

Two pieces made it stick on this branch:

- `src/gui/MainWindow.cpp:216` is the only place the main window asks for a size, and nothing bounded it to the
  screen the window opens on (`src/gui/MainWindow.cpp:212-216`).
- Qt pins that layout minimum on the window as an **explicit** minimum (`QLayout::SetDefaultConstraint` is the
  default): measured `window->minimumSize()` 949x858 against `minimumSizeHint()` 949x768
  (`LOG/test-11-probe.log`), so overriding the hint alone would not have lowered it.

## The fix (`src/gui/MainWindow.cpp`, `include/MainWindow.h`)

- `MainWindow::minimumSizeHint()` (`src/gui/MainWindow.cpp:319-331`, declared at `include/MainWindow.h:69-72`): the window's minimum is the layout's, bounded
  to the available geometry of the screen it is on. The screen is the ceiling; past it the shell squeezes its own
  panels (as any window does) instead of the window hanging off the display.
- `MainWindow::MainWindow()` (`src/gui/MainWindow.cpp:201-204`): `layout()->setSizeConstraint(QLayout::SetNoConstraint)`,
  so the layout no longer pins that explicit, unbounded minimum on the window (the `minimumSizeHint()` above is
  then what Qt clamps to). The window still cannot be made smaller than its layout minimum on a screen that has room
  for it, because the hint is the layout minimum there.
- `#include <QScreen>` (`src/gui/MainWindow.cpp:41`) and `#include <QLayout>` (`:37`) for the two calls; no other
  product line changed.

Siblings and callers checked:

- `gui::mainwindowgeometry::showRestored` / `placement` (`src/gui/MainWindowGeometry.cpp:73-95`) already fit a
  remembered place into `availableGeometry().adjusted(0, kTitleRoom, 0, 0)`; before this change a place that fitted
  could still be grown past the screen by the minimum, now it cannot. Its own tests are green below.
- `src/gui/MainWindowGeometry.cpp:78` and `src/gui/ToolWindowMemory.cpp:133` (the same `kTitleRoom` rule for tool
  windows) are untouched: those windows have no such minimum problem and their (untouched) tests pass.
- `src/gui/shell/Shell.cpp:169-176` grows the window to 1600x1000 **only on the offscreen platform** (an agent's
  working size for `window.screenshot`); it is deliberately not bounded by the screen, is unchanged, and the new test
  spends it in `initTestCase()` before measuring, so it cannot mask the defect.
- No control command was added or changed (`ControlCommandsSnapshot` untouched); the change is GUI-thread layout only.

## Regression test

`tests/src/gui/MainWindowScreenFitTest.cpp` (new target, registered in `tests/CMakeLists.txt:1375-1380` and
`tests/fork-sources.txt`, beside the `gui-1202` pop-out fit which uses the same seam). It starts the **real
application** with `ui/density="accessible"` written into its config before anything reads
`appearance::startedWith()`, over its own offscreen display - a **1366x768 laptop screen** written by the test's
`main()` before `QApplication` (`QT_QPA_PLATFORM=offscreen:configfile=...`, the seam `ShellSecondScreenTest` and
`MixerPopOutFitTest` use) - and asks the window for exactly that display. It holds:

1. the window's minimum is no larger than the display (the defect's invariant);
2. the window itself is no larger than the display (the sweep's 1600x1055 on a 1600x1000 screen);
3. its top-left is on the display.

No wall clock, no sleeps, no `QSKIP`/`QEXPECT_FAIL`: one `qWaitForWindowExposed` (an exposure wait) and
`processEvents()`, then geometry reads. The 1366x768 screen is the shortest common one where this box's accessible
minimum (949x858 at that width) does not fit either, so the test fails here for the same reason the sweep failed.

## Commands and EXIT codes (every one copied from the log named beside it)

`LOG` = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1203-session-b-accessible-mode-large-targets--3b4bd1c257a9.r1/logs`

| Step | Command | EXIT | Log |
|---|---|---|---|
| measurement, accessible | `cd build/tests && ./MainWindowTest probeShellMinimumHeight` | 0 | `test-5-probe.log` (window minimum 949x806) |
| measurement, standard | `PROBE_DENSITY=standard ./MainWindowTest probeShellMinimumHeight` | 0 | `test-6-probe-standard.log` (847x438) |
| let the build tree regenerate, then build the new test | `cmake --build build --target zene -j4`; `cmake --build build --target MainWindowScreenFitTest -j4` | 0; 0 | `build-7-regen-zene.log`, `build-8-newtest.log` |
| **RED** (fix absent, final test) | `cd build/tests && ctest -R '^MainWindowScreenFitTest$' --output-on-failure` | **8** | `test-18-red-final.log` |
| **GREEN** (fix present, final test) | same | **0** | `test-19-green-final.log` |
| RED, first shape of the test (before the display seam was settled) | same | 8 | `test-7-red.log` |
| GREEN family (14 tests) | `ctest -R '^(MainWindowScreenFitTest|MainWindowTest|MainWindowGeometryTest|MixerModesTest|ShellTest|ShellHomesTest|ShellLayoutTest|AccessibleShellSizingTest|MixerPopOutFitTest|ShellSecondScreenTest|ShellFloatButtonTest|MixerMeteringTest|TouchWorkspaceTest|NoteEditorTest)$' --output-on-failure` | 0 (14/14) | `test-14-family.log` |
| GREEN control-socket family (real binary) | `ctest -R '^(ControlShell|ControlAccessibleShell|ControlTouchWorkspace)$' --output-on-failure` | 0 (3/3) | `test-20-control-family.log` |
| 4b: product diff | `git diff -- src/gui/MainWindow.cpp include/MainWindow.h > LOG/fix.patch` | 0 (63 lines) | |
| 4b: revert | `git apply -R LOG/fix.patch` | 0 | |
| 4b: rebuild reverted | `cmake --build build --target zene MainWindowScreenFitTest -j4` | 0 | `build-19-red-final.log` |
| 4b: **RED** | `ctest -R '^MainWindowScreenFitTest$' --output-on-failure` | **8** | `test-18-red-final.log`: `the window needs 949x858 at least, more than the 1366x768 display has; the window is 2,2 1366x858 on the 0,0 1366x768 display, so the 90 px below the lower edge is cut` |
| 4b: restore | `git apply LOG/fix.patch` | 0 | |
| 4b: rebuild | `cmake --build build --target zene MainWindowScreenFitTest -j4` | 0 | `build-20-green-final.log` |
| 4b: **GREEN** | `ctest -R '^MainWindowScreenFitTest$' --output-on-failure` | **0** | `test-19-green-final.log` (100% out of 1) |
| GUI harness (changed entry point: the main window at startup) | `python3 LOG/proof_driver.py build/zene LOG/proof/accessible-window-1600x1000.png` (needs `ZENE_WORKTREE=<worktree>`) | **0** | `gui-harness-3.log`: `the process started in accessible mode ok; the note editor is docked in the lower panel ok; the window is no larger than the 1600x1000 display it opened on ok; the screenshot was written ok` |
| gates, after the commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (unpiped) | 0 | `gates-4.log`: 8/8 PASS, `RESULT: PASS` (the first run before the commit, `gates-1.log`, also passed; it could not see the new file, so the post-commit run is the one that counts) |

`window.screenshot` of the driven state - the real binary in accessible mode, the docked note editor open, on the
sweep's 1600x1000 display: `LOG/proof/accessible-window-1600x1000.png`, 1600x1000, sha256
`0a53c9018d709f012767cfae75dc7f19d1d7a6bffeaf99ceb6b3467430b42a21`. The driver opens the view and the docked note
editor over the control socket (`window.set_view`, `window.get_state`, `window.toggle`), then captures the window
after that interaction; the check reads the captured window's own size, so a window taller than the display fails it.

## Self-check

- **Verdict with evidence.** REAL: the sweep's two listings (quoted above, read from the sweep's `events.jsonl`), the
  measured minimum of the real window in accessible mode (`LOG/test-5-probe.log`: `window minimum 949 x 806` for an
  800x800 screen, shell minimum 743) against the standard density (`LOG/test-6-probe-standard.log`: 847x438), and the
  explicit minimum the layout pinned (`LOG/test-11-probe.log`: `minimumSize 949x858 minimumSizeHint 949x768
  constraint 0`).
- **The test fails without the product change and passes with it.** `LOG/fix.patch` (the two product files, 63 lines)
  reversed with `git apply -R` (EXIT 0), rebuilt (EXIT 0), run: **EXIT 8** with the two behaviour messages quoted in
  the table; re-applied (`git apply`, EXIT 0), rebuilt (EXIT 0), run: **EXIT 0**. The test builds against the branch
  base (it only calls `MainWindow::minimumSizeHint()`, `geometry()` and `QScreen`, all present before the fix), so
  the RED run is a behaviour failure, not a compile failure.
- **Deterministic.** The only seam is the display: `main()` writes the 1366x768 screen into a `QTemporaryDir` and sets
  `QT_QPA_PLATFORM=offscreen:configfile=...` before `QApplication`. The rest is a `resize()` to the display, one
  `qWaitForWindowExposed`, and geometry reads. No sleeps, timers, wall clock or `QTRY` polling, no `QSKIP`/
  `QEXPECT_FAIL`, nothing skipped.
- **At the cause and complete.** Both halves of what grew the window are addressed: the size request is bounded by the
  screen (`minimumSizeHint`), and the layout no longer overrides that with an explicit minimum
  (`SetNoConstraint`). Siblings: the remembered-geometry path, the tool-window placement and the offscreen working-size
  growth are checked above and unchanged; the 14-test GUI family and the 3 control-socket drivers are green.
- **No collateral damage.** No file format, project data, command, schema or limit changed. On a screen with room the
  window's minimum is exactly what it was (the hint is the layout minimum there), so nothing can be squeezed that
  could not be squeezed before; on the 800x800 and 1366x768 screens `MainWindowTest`, `MixerModesTest`,
  `ShellHomesTest` - i.e. the whole family above, still pass. Old projects and saved layouts are not read by this
  change (`ui/main.geometry` handling untouched).
- **Realtime, undo, commands.** Nothing added runs on the audio thread: the change is a size hint and a layout
  constraint in the main window's construction. No allocation, lock, wait or log was added to any render, process or
  play path; no undo step and no control command was added, so the `ControlCommandsSnapshot` canary is untouched.
- **Registration and gates.** `tests/src/gui/MainWindowScreenFitTest.cpp` is in `tests/CMakeLists.txt` (target, with
  its own `main()`) and `tests/fork-sources.txt` (new block at the end, with this report). `feature_check.py`: 8/8
  PASS, `RESULT: PASS`, unpiped exit 0 (`LOG/gates-4.log`, run after the commit; `LOG/gates-1.log` is the same table
  before the commit). The gate needed `tests/all-sources.txt` to carry the new test file too - committed with this
  change, one line inserted in C order - which is exactly what `all-sources-reproduce` checks.
- **ALREADY-FIXED / FALSE-POSITIVE: not applicable.** The verdict is FIXED: the defect is in the shipped code on this
  branch (`src/gui/MainWindow.cpp:216` requests a window the shell's layout minimum can exceed, and the layout pinned
  that minimum on the window - `LOG/test-11-probe.log`), and the RED run above is that code with the fix reversed.
- **Not verified.** This box cannot run the `xcb` platform (the sweep's own: `qt.qpa.plugin: From 6.5.0, xcb-cursor0
  or libxcb-cursor0 is needed`, `LOG/repro-xvnc-2.log` from an earlier attempt in this run's folder), so the sweep's
  exact X11 session could not be replayed here; the defect is reproduced over the offscreen platform with the same
  numbers (a layout minimum larger than the display, a window grown to it). Other screen sizes were not measured
  beyond 800x800, 1366x768 and 1600x1000. No TSan here; nothing touched is threaded.

## Other findings

- The offscreen platform's working-size growth (`src/gui/shell/Shell.cpp:169-176`) raises the window to at least
  1600x1000 whatever the emulated screen is: with a 1366x768 `configfile` screen the real binary's window is
  1600x1000 (`LOG/gui-harness-2.log`). It is deliberate for agent screenshots and was left alone; it does mean a small
  emulated screen cannot be used to observe the window fitting.
- The offscreen platform draws a 2 px frame round the client, so a client of exactly the display's size reports a
  `frameGeometry()` 4 px larger. The new test measures the window (the client, which is what the sweep's listing
  showed on its window-manager-less screen) and says so in the failure message.
