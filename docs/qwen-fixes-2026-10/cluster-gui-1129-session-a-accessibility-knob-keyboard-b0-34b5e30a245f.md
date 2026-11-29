FIXED

# cluster gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f - "Detaching the mixer keeps its clipped dock position"

## Verdict

FIXED. The defect is real, and it is not in the file the finding names. A shell panel popped out of the bottom
region opens at the docked panel's own place with a window taller than that dock band, so its lower controls sit
below the screen until the header is dragged up. The cause is `Shell::detachPanel`
(`src/gui/shell/ShellFloating.cpp:238`), which asked for `own->setGeometry(asked.isValid() ? asked : QRect(at,
floatSize(frame)))` with no fit to the screen at all (`ShellFloating.cpp:260` before this commit). A pop-out is now
fitted to the screen with the repository's own `toolwindows::fitted` (the rule a tool window's remembered place
already gets), and the size the panel's own layout needs is passed into that fit, so the window lies wholly on the
screen.

`SubWindow::detach` (`src/gui/SubWindow.cpp:353`, the finding's `:372`) is the MDI-era path: it floats a plugin
editor, the piano roll or the project notes out of the classic workspace. The Mixer is a shell panel whose home is
the bottom region, so its detach control never reaches `SubWindow`. The mixer's places in the two window models:

| Claim | Where |
| --- | --- |
| The Mixer's home is the bottom region | `src/gui/shell/ShellLayout.cpp:78` `{"mixer", tr("Mixer"), ShellRegion::Bottom, "Alt+M"}` |
| The panel's Pop out / Dock button dispatches `window.detach` | `src/gui/shell/ShellFloating.cpp:437` `connect(button, ... dispatchFloat(id, !isDetached(id)))` |
| View > Float or Dock Panel does the same | `src/gui/shell/ShellFloating.cpp:207-213` (`m_floatAction`) |
| `window.detach {panel}` goes to `detachPanel` | `src/gui/ControlCommandsLayouts.cpp:222` (`detachTo`) |
| A tear-off drop goes to `detachPanel` through the same function | `src/gui/shell/ShellTearOff.cpp:337-340` (`setNextFloatGeometry` + `dispatchFloat`) |
| A saved layout's floating panel goes to `detachPanel` | `src/gui/shell/ShellFloating.cpp:412-427` (`floatOne`) |
| The pop-out opened exactly at the docked place, at `floatSize` (480x320 at the smallest, 1200x800 at the largest) | `src/gui/shell/ShellFloating.cpp:194-196`, and the unfitted line it replaced (`:260` at base, `:273` now) |
| The bottom band is 300 px, the Mixer's own window needs 446 px | `include/DesignTokens.h:127` `bottomHeight = 300`; measured: `probe-1` below and `docs/qwen-fixes-2026-10/cluster-gui-1114-tab-mixer-mute-master.md:41` (474 px for the whole bottom host) |

`SubWindow::detach` is unchanged: the finding's cited line is a different window model, and changing it is not
part of this defect.

## The defect, measured in the real application

I drove the shipping binary over the control socket (`probe_detach_mixer.py`, whole run below): Arrange view,
`window.toggle {editor: "mixer"}` ("show the Mixer in the lower panel"), `window.detach {panel: "mixer"}`, then read
the floating window's rectangle from a saved layout (`Shell::snapshot()`'s `floating`, `ShellFloating.cpp:378`).

- Before the fix (`probe-1-detach-before.log`): `{"height":446,"panel":"mixer","width":1076,"x":244,"y":700}` - the
  window's bottom is at 1145 while the screen's is 799 and zene's own window ends at 1001. That is the sweep's
  observation: the lower controls are below the screen until the header is dragged up.
- After the fix (`probe-4-harness.log`): `{"height":446,"panel":"mixer","width":800,"x":0,"y":354}` - wholly on the
  screen's available area, `0,0 800x800`.
- One intermediate run (`probe-2-detach-after.log`, fix without the layout minimum) gave `y=480, height=446`: the
  fit had asked for 320 px, the mixer's layout grew it back to its 446 px minimum, and the window hung 126 px off
  the screen again. That is why `needed = own->minimumSizeHint()` is part of the fix.

The offscreen platform's screen is 800x800 here while zene's window is 1600x1000, so the fitted window is also
narrowed to 800. On the sweep's 1600x1000 Xvnc screen the same rule gives the Mixer `244,554 1076x446` - moved up
146 px with its size kept. That last rectangle is arithmetic from `toolwindows::fitted` and was **not** measured on
a 1600x1000 screen (this box has no X server to run one on); the measured fact is that the window is wholly on the
screen in both runs.

## The fix

`src/gui/shell/ShellFloating.cpp` (`Shell::detachPanel`), 15 lines:

- `#include "ToolWindowMemory.h"` for `toolwindows::fitted(rect, area)` - "@a saved moved and shrunk as little as it
  takes to lie inside @a area" (`src/gui/ToolWindowMemory.cpp:116`), the rule `placeRemembered` already applies to a
  tool window's saved place and the one `MainWindowGeometry::placement` applies to the main window.
- The pop-out's rectangle is the same one as before (`asked` from a tear-off drop, else the docked place at
  `floatSize`), its size grown to the panel's own `minimumSizeHint()` (never past the screen), and then fitted:
  shrunk to the screen and moved in as far as it takes. A place that already leaves room is untouched, which is
  what the existing "opens where the panel was" tests still assert.

No control command, no schema and no undo journal was touched, so the `ControlCommandsSnapshot` canary is
unchanged. Nothing here runs on the audio thread: `detachPanel` is a widget call from the interface thread.

## Tests

`tests/src/gui/ShellFloatButtonTest.cpp` and `tests/src/gui/ShellTest.cpp` (existing files, existing test target).

| Path | Test | What it proves |
| --- | --- | --- |
| The reported case (failure path: a place with no room below it) | `ShellFloatButtonTest::aBottomRegionPopOutOpensFullyOnScreen` (**new**) | After the panel's own Pop out click, the floating window lies wholly on the screen's available area and its top-left is the docked place held inside that area - moved in only as far as the screen needs. |
| Normal path (a place that leaves room) | `ShellFloatButtonTest::aPopOutWindowOpensWhereThePanelWas` (fixture now a 640x480 shell) | The window still opens at the panel's place to the pixel. |
| Normal path (the centre panel) | `ShellTest::thePopOutClickFloatsTheArrangerOverItsOwnPlace` (fixture now a 640x480 shell) | The whole rectangle, size included, is still the panel's old one. |
| Reconfiguration path (a tear-off drop, `m_nextFloatGeometry`) | `ShellTest::draggingAHeaderOutFloatsThePanelWhereItIsDropped` (fixture now a 640x480 shell, the drop inside it) | A dropped window opens at the drop minus the grip, unchanged when the place leaves room. |
| Restoring a saved layout (the other caller into `m_nextFloatGeometry`) | `ShellTest`, `ShellHomesTest` (`window.layout_*`, theme 22) | Pass unchanged - `floatOne`'s place is fitted by the same call. |
| Exhaustion / limits | none added: the fit has no counter, queue or budget to exhaust; a window larger than the screen is bounded to the screen (`toolwindows::fitted`), and an empty area (no screen) returns the rectangle untouched. | |
| Audio thread | not involved: `detachPanel` allocates a `QWidget` and calls `setGeometry` from the interface thread; the diff touches no process/play/render function. | |
| Platforms | `QScreen::availableGeometry`, `QSize::boundedTo`/`expandedTo` and `QWidget::setGeometry` are Qt 5.15 and Qt 6; `toolwindows::fitted` is the repository's own code; no `windows.h` name and no `std::filesystem` in the diff. | |

Why three existing test fixtures changed (their assertions did not): each built its `World` as a 1600x1000 shell on
the offscreen 800x800 screen, so *every* pop-out there overflowed the screen - the old "opens exactly at the place"
expectation was itself the off-screen outcome. The slots now build a 640x480 shell (the `World` takes a size,
default 1600x1000, so the other 30 slots are untouched) where the place does leave room, and they still compare the
full geometry exactly. The behaviour with no room is covered by the new slot.

## Commands and results

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| Build the new test at base (RED) | `CCACHE_DISABLE=1 cmake --build build --target ShellFloatButtonTest -j4 > LOG/build-1.log 2>&1` | 0 |
| The new test at base - **FAIL** | `cd build/tests && ctest -R '^ShellFloatButtonTest$' --output-on-failure > LOG/test-1-red.log 2>&1` (`aBottomRegionPopOutOpensFullyOnScreen`: "the pop-out 244,700 1076x320 is not wholly on 0,0 800x800") | 8 |
| Build with the fix | `CCACHE_DISABLE=1 cmake --build build --target zene ShellFloatButtonTest ShellTest ShellHomesTest ShellLayoutTest -j4 > LOG/build-2.log 2>&1` | 0 |
| Shell family | `ctest -R '^(ShellFloatButtonTest\|ShellTest\|ShellHomesTest\|ShellLayoutTest)$' --output-on-failure > LOG/test-2-green.log` (2 ShellTest slots failed on their old 1600x1000 fixtures - see above) | 8 |
| Build the corrected fixtures | `... --target ShellFloatButtonTest ShellTest ShellHomesTest ShellLayoutTest -j4 > LOG/build-3.log` | 0 |
| Shell family | `... > LOG/test-3-green.log`, 4/4 tests | 0 |
| Build the other callers' tests | `... --target MainWindowTest NoteEditorTest MainWindowGeometryTest WorkspaceAccessTest TouchWorkspaceTest -j4 > LOG/build-4.log` | 0 |
| Wider family | `ctest -R '^(ShellTest\|ShellFloatButtonTest\|ShellHomesTest\|ShellLayoutTest\|MainWindowTest\|NoteEditorTest\|MainWindowGeometryTest\|WorkspaceAccessTest\|TouchWorkspaceTest)$' --output-on-failure > LOG/test-4-family.log`, 9/9 | 0 |
| Step 4b: the product patch | `git diff -- src/gui/shell/ShellFloating.cpp > LOG/fix.patch` (33 lines) | 0 |
| Step 4b: revert it | `git apply -R LOG/fix.patch` | 0 |
| Rebuild reverted | `CCACHE_DISABLE=1 cmake --build build --target ShellFloatButtonTest ShellTest -j4 > LOG/build-8-reverted.log 2>&1` | 0 |
| Step 4b: **RED** | `cd build/tests && ctest -R '^(ShellFloatButtonTest\|ShellTest)$' --output-on-failure > LOG/test-7-red.log 2>&1` - `aBottomRegionPopOutOpensFullyOnScreen` FAILS, "the pop-out 244,700 1076x320 is not wholly on 0,0 800x800"; ShellTest passes | 8 |
| Step 4b: restore it | `git apply LOG/fix.patch` | 0 |
| Rebuild and rerun **GREEN** | `CCACHE_DISABLE=1 cmake --build build --target zene ShellFloatButtonTest ShellTest ShellHomesTest MainWindowTest NoteEditorTest -j4 > LOG/build-9-final.log 2>&1` then `ctest -R '^(ShellFloatButtonTest\|ShellTest\|ShellHomesTest\|ShellLayoutTest\|MainWindowTest\|NoteEditorTest\|MainWindowGeometryTest\|WorkspaceAccessTest\|TouchWorkspaceTest)$' --output-on-failure > LOG/test-8-green.log`, 9/9 | 0 |
| GUI harness (the changed entry point, `window.detach`) | `QT_QPA_PLATFORM=offscreen python3 LOG/probe_detach_mixer.py $PWD/build/zene LOG > LOG/probe-4-harness.log 2>&1` - Arrange view, Mixer in the lower panel, `window.detach {panel:"mixer"}` → `floating: true`, the floating window `0,354 800x446`, three `window.screenshot` PNGs | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD > LOG/gates-1.log 2>&1` (unpiped) - 8/8 PASS, `RESULT: PASS` | 0 |

Screenshots of the harness run (all from the fixed binary, `probe-4-harness.log`):
`shot-1-mixer-docked.png` (the Mixer in the bottom region),
`shot-2-mixer-floating.png` (the floating Mixer window, 800x446, dragged in so its bottom edge is the screen's),
`shot-3-shell-after-detach.png` (the shell afterwards: the Mixer is no longer in the bottom region).

## Files

- `src/gui/shell/ShellFloating.cpp` - the fix (15 lines; the file is registered in `tests/fork-sources.txt:2561`).
- `tests/src/gui/ShellFloatButtonTest.cpp` - the new slot, and the `World` size parameter (registered at
  `tests/fork-sources.txt:3984`).
- `tests/src/gui/ShellTest.cpp` - the two fixture sizes (already a fork test).
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f.md` - this report,
  registered in `tests/fork-sources.txt`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `git apply -R
  LOG/fix.patch` (EXIT 0), rebuild `LOG/build-8-reverted.log` (EXIT 0), `ctest` `LOG/test-7-red.log` **EXIT 8** -
  `ShellFloatButtonTest::aBottomRegionPopOutOpensFullyOnScreen` FAILS with "the pop-out 244,700 1076x320 is not
  wholly on 0,0 800x800". Restored: `git apply LOG/fix.patch` (EXIT 0), rebuild `LOG/build-9-final.log` (EXIT 0),
  the same `ctest` `LOG/test-8-green.log` **EXIT 0**, 9/9 tests. The slot is not a tautology: it reads the
  geometry the floating window really got (`own->geometry()`), and its expectation is the docked place clamped into
  the screen's available area, not a copy of the code under test.
- **The test is deterministic.** No wall clock, sleep or race: the shell is built and shown synchronously, the
  pop-out is a real `QTest::mouseClick` on the panel's `panelFloat` button, and the geometry is read straight after
  the click (the same frame - `Shell::detachPanel` sets it before returning). The only external value is the
  offscreen screen's available area, which the assertion asks for rather than assumes.
- **The fix is at the cause and complete - every caller and sibling.** All five ways into a pop-out end in
  `Shell::detachPanel` (the panel button, View > Float or Dock Panel, `window.detach`, a tear-off drop, a restored
  layout); all five now get the fitted geometry, and the two that pass their own rectangle (`m_nextFloatGeometry`)
  are fitted from that rectangle. The rest of the floating machinery is already consistent or deliberately
  different: `moveFloatingToScreen` (`ShellFloating.cpp:315-325`) and the layout restore (`floatOne`, `:421`) use
  `fitInto`/`clampToVisibleArea`, which only guarantees a 48 px grabbable sliver - after this change `floatOne`
  passes its place through the full fit as well, so a restored floating panel can no longer hang off the screen
  either. `MainWindow::clampToVisibleArea` and `toolwindows::fitted` were not modified.
- **No collateral damage.** No project file, save format, command schema or limit changed: the diff is one GUI
  function and its include. Old projects and saved layouts load exactly as before, except that a floating panel
  whose saved rectangle hangs off the screen is now moved in instead of staying half off it (the same defect, the
  same rule); no test asserts the old placement, and `ShellTest`/`ShellHomesTest` (the layout save/restore family)
  pass. The `World` size parameter defaults to 1600x1000, so the other 30 shell slots run in exactly the fixture they
  ran in before.
- **Undo, commands, realtime.** No command was added or changed, so no reversibility class changed and the
  `ControlCommandsSnapshot` canary is untouched; undo is not involved (interface state, nothing journalled - the
  shell persists the layout in `ui/shell.*` as before). `detachPanel` allocates a widget and calls `setGeometry` on
  the interface thread only; nothing in the diff is called from `processImpl`/`play`/`renderNextPeriod`, takes a
  lock, or logs.
- **The GUI test drives the visible control.** `aBottomRegionPopOutOpensFullyOnScreen` uses `QTest::mouseClick` on
  the panel's own `panelFloat` button through `World::click`, which reads the button the interface built
  (`panelFloat`, `ShellFloating.cpp:430-437`), and then checks the resulting window geometry and the button turning into
  "Dock" (`verifyFloating`). The real path is also driven end to end through the control socket (`window.detach`,
  harness run above), which is the agent path for the same entry point.
- **Qt 5.15 / MSVC / macOS portability.** `QScreen::availableGeometry()` (Qt 5.0+), `QSize::expandedTo/boundedTo`
  (Qt 4), `QWidget::setGeometry/minimumSizeHint` (Qt 4); no Qt-6-only call, no `windows.h` macro name, no
  `std::filesystem` outside `_WIN32`. Hosted CI also builds Qt 5: the added code uses nothing `ShellFloating.cpp`
  did not already use (`QScreen`, `QGuiApplication::screens()` at `:138` and `:318`).
- **The ALREADY-FIXED / FALSE-POSITIVE item does not apply**: the verdict is FIXED and product code changed. The
  file:line evidence that decides *where* the defect is (the shell's `detachPanel`, not `SubWindow::detach`) is the
  table in "Verdict", and it is backed by the measured floating rectangles in the two probe logs.
- **The completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $PWD gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f > LOG/submit-1.log 2>&1` reports `RESULT: PASS - submit` (unpiped EXIT 0: commits on the branch, working tree clean, the report, tests added, gates). The proof manifest is `LOG/proof.json` (`unit`, `worktree`, `commit`, `claim`, and the regression-test, screenshot, log and code-reference artifacts with their sha256), written after the last commit.

## Other findings

- The bottom region is 300 px (`include/DesignTokens.h:127`) but the Mixer panel's own minimum is 446 px, so the
  docked Mixer is clipped at its dock too (`shot-1-mixer-docked.png`: the Master strip continues below the band).
  That is the pre-existing layout question gui-1114 raised and closed as a hit-test false positive; I did not
  change it.
- The offscreen platform's screen is 800x800 while zene's window is 1600x1000, so the sweep's 1600x1000 desktop
  cannot be reproduced with `QT_QPA_PLATFORM=offscreen` on this box; the fit is what makes both cases safe.
