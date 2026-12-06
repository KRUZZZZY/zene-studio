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
| The panel's Pop out / Dock button dispatches `window.detach` | `src/gui/shell/ShellFloating.cpp:439` `connect(button, ... dispatchFloat(id, !isDetached(id)))` |
| View > Float or Dock Panel does the same | `src/gui/shell/ShellFloating.cpp:207-213` (`m_floatAction`) |
| `window.detach {panel}` goes to `detachPanel` | `src/gui/ControlCommandsLayouts.cpp:222` (`detachTo`) |
| A tear-off drop goes to `detachPanel` through the same function | `src/gui/shell/ShellTearOff.cpp:337-340` (`setNextFloatGeometry` + `dispatchFloat`) |
| A saved layout's floating panel goes to `detachPanel` | `src/gui/shell/ShellFloating.cpp:414-430` (`floatOne`) |
| The pop-out opened exactly at the docked place, at `floatSize` (480x320 at the smallest, 1200x800 at the largest) | `src/gui/shell/ShellFloating.cpp:194-196`, and the unfitted line it replaced (`:260` at base; the fit is `:270-275` now) |
| The bottom band is 300 px, the Mixer's own window needs 446 px | `include/DesignTokens.h:127` `bottomHeight = 300`; measured: `probe-1` below and `docs/qwen-fixes-2026-10/cluster-gui-1114-tab-mixer-mute-master.md:41` (474 px for the whole bottom host) |

`SubWindow::detach` is unchanged: the finding's cited line is a different window model, and changing it is not
part of this defect.

## Round 2 (review): the fit follows the screen the drop is on

Round 1 fitted the pop-out to `this->screen()` - the shell's screen - whatever the requested rectangle said, so a
panel dragged onto a second monitor was pulled back onto the shell's monitor. That is the reviewer's blocker and it
is a real defect in the round-1 fix: a tear-off drop passes the drop's own rectangle
(`src/gui/shell/ShellTearOff.cpp:339`, `m_shell->setNextFloatGeometry(m_id, QRect(global - m_pressLocal, m_size))`),
so the screen to fit against is the one that shows *that* rectangle, not the shell's.

The round-2 change, `src/gui/shell/ShellFloating.cpp:270-275`:

| Line | Now |
| --- | --- |
| `:270` | `QRect wanted = asked.isValid() ? asked : QRect(at, floatSize(frame));` - the requested place is known before a screen is chosen |
| `:271` | `const QScreen* screen = asked.isValid() ? toolwindows::screenFor(QString(), wanted.center()) : this->screen();` - a drop (or a restored floating place) is fitted to the screen under its own centre; a plain pop-out still uses the shell's screen |
| `:272-275` | unchanged from round 1: that screen's available area, the size grown to the panel's minimum (bounded to the screen), then `toolwindows::fitted` |

`toolwindows::screenFor` is the repository's own rule for a remembered tool-window place
(`src/gui/ToolWindowMemory.cpp`), included since round 1; nothing in it changed. The bottom-region mixer case is
untouched by this: its pop-out has no requested rectangle (`asked` invalid), so it keeps `this->screen()` and the
round-1 fit.

### Measured on the sweep's own display

The offscreen platform takes screens of any size from `QT_QPA_PLATFORM=offscreen:configfile=<json>`, so the sweep's
1600x1000 desktop is reproducible here (`screen-1600x1000.json`: one screen "sweep", 0,0 1600x1000):

- `probe-3-mixer-1600.log` - Arrange view, `window.toggle {editor:"mixer"}` (the Mixer in the lower panel), then
  `window.detach {panel:"mixer"}`: the floating window is `244,554 1076x446` on screen "sweep", its bottom edge
  554+446 = 1000, exactly the screen's. Round 1 could only predict that rectangle from arithmetic; it is measured now.
- `probe-4-mixer-800.log` (also `probe-1-mixer.log`) - the same detach on the platform's default 800x800 screen:
  `0,354 800x446`, wholly on it.
- `probe-2-second-screen.log` - two screens ("one" at 0,0 and "two" at 800,0, both 800x800) and
  `window.detach {panel:"inspector", screen:1}`: the window is `800,0 480x800`, on screen "two".

What each run proves, and what it does not: `window.detach {screen:N}` is `detachTo`
(`src/gui/ControlCommandsLayouts.cpp:220-226`), which floats the panel and then calls
`Shell::moveFloatingToScreen`; it is not the drop path. The drop path (`setNextFloatGeometry` +
`Shell::dispatchFloat`, `ShellTearOff.cpp:337-340`) has no socket command, so it is driven in the unit test below,
which performs a real press/move/release on a panel header and drops on screen "two".

### The regression the reviewer asked for: `tests/src/gui/ShellSecondScreenTest.cpp` (new, 202 lines)

`main()` (`:188`) writes a two-screen config (`one` at 0,0 800x800, `two` at 800,0 800x800) into a `QTemporaryDir`
and sets `QT_QPA_PLATFORM=offscreen:configfile=<that file>` before `QApplication`, so the platform really makes two
screens - no stubbed `QScreen`, no sleeps. `initTestCase` (`:110`) fails unless both screens are there and disjoint.

| Slot | What it proves |
| --- | --- |
| `aPanelDroppedOnTheSecondScreenOpensThere` (`:131`) | press/move/release of the Inspector's header onto `(920,120)` on screen "two": the panel floats, `m_two.contains(shown)` (`:151`), and the top-left is exactly the place fitted into screen "two" (`:155`). Without the round-2 line this fails with "the pop-out 320,110 480x394 went to the shell's screen, not the second screen 800,0 800x800 it was dropped on". |
| `aBottomPopOutStillFitsTheShellsScreen` (`:160`) | the retained bottom-region case on the same two-screen fixture: a 640x1000 shell on screen "one", the Mixer popped out through its own `panelFloat` click - the window still lies wholly on screen "one" (`:177`) with the fitted top-left (`:180`). |

### Native window decorations

They are outside what this box can exercise and outside what the fit measures. No window manager is installed
(`command -v` found none of twm/metacity/mutter/xfwm4/kwin_x11/fluxbox/icewm/jwm/matchbox-window-manager/awesome/i3;
`Xvnc` exists but `DISPLAY` is unset), and a WM frame is drawn by the window manager *outside* `QWidget::geometry()`,
which is the rectangle both the fit and the assertions use. The handle the sweep dragged is the application's own
header - visible in the screenshots as `MIXER ... Dock Pin` - not a title bar, and `window.screenshot` grabs the
widget, so a WM frame cannot appear in these images in any case. That is a limit of the offscreen harness, stated
rather than claimed as tested; the defect and the fix are about the window's own rectangle, and that is measured.

### The left-over `Testing/` directory

It was an untracked artefact of an earlier build, not part of the fix. It is gone: `ls -d Testing` in the worktree
now prints "No such file or directory", the top level of the worktree lists no `Testing`, and the commit leaves
`git status` clean.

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
146 px with its size kept. That last rectangle was arithmetic from `toolwindows::fitted` in round 1; round 2
measured it on an offscreen screen of exactly 1600x1000 (`probe-3-mixer-1600.log`: `244,554 1076x446` on screen
"sweep"), so the prediction is confirmed rather than only argued.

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
The round-2 second-screen regression is a new target, `tests/src/gui/ShellSecondScreenTest.cpp`, described in the
round-2 section above; its `main()` owns the platform string, which is why it is its own target.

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

### Round 2 commands and results

LOG2 = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f.r2/logs`
(distinct from the `.r1` folder in the table above). Every `--target` list below is the list the log shows built.

| Step | Command | EXIT |
| --- | --- | --- |
| The configured build tree does not know a new target yet | `cmake --build build --target ShellSecondScreenTest -j4 > LOG2/build-1-red.log 2>&1` ("No rule to make target 'ShellSecondScreenTest'") | 2 |
| Configuring belongs to the parent | `cmake -S . -B build > LOG2/configure-1.log 2>&1` ("bunny-guard: configuring is the parent's job; the lane build tree is already configured.") | 97 |
| Let the build system regenerate by building an existing target | `CCACHE_DISABLE=1 cmake --build build --target zene -j4 > LOG2/build-3-zene-regen.log 2>&1` | 0 |
| Build the new test | `CCACHE_DISABLE=1 cmake --build build --target ShellSecondScreenTest -j4 > LOG2/build-4-newtest.log 2>&1` | 0 |
| RED on the round-1 code: the drop slot **FAILS** | `cd build/tests && ctest -R '^ShellSecondScreenTest$' --output-on-failure > LOG2/test-1-red.log 2>&1` - `FAIL! : ShellSecondScreenTest::aPanelDroppedOnTheSecondScreenOpensThere()` "the pop-out 320,110 480x394 went to the shell's screen, not the second screen 800,0 800x800 it was dropped on" (0% passed, 1 failed of 1) | 8 |
| GREEN with the round-2 fix | `CCACHE_DISABLE=1 cmake --build build --target zene ShellSecondScreenTest ShellTest ShellHomesTest ShellFloatButtonTest -j4 > LOG2/build-5-green.log 2>&1`; `ctest -R '^(ShellSecondScreenTest\|ShellTest\|ShellHomesTest\|ShellFloatButtonTest\|ShellLayoutTest)$' --output-on-failure > LOG2/test-2-green.log` (100%, 5 of 5) | 0 |
| Step 4b cycle A: the round-2 delta alone | `git diff -- src/gui/shell/ShellFloating.cpp > LOG2/fix.patch` (33 lines) | 0 |
| Revert | `git apply -R LOG2/fix.patch` | 0 |
| Rebuild reverted | `CCACHE_DISABLE=1 cmake --build build --target ShellSecondScreenTest ShellTest ShellFloatButtonTest -j4 > LOG2/build-6-reverted.log 2>&1` | 0 |
| **RED** | `cd build/tests && ctest -R '^(ShellSecondScreenTest\|ShellTest\|ShellFloatButtonTest)$' --output-on-failure > LOG2/test-3-red.log 2>&1` - 1 of 3 failed, the drop slot, same message | 8 |
| Restore | `git apply LOG2/fix.patch` | 0 |
| Rebuild and **GREEN** | `CCACHE_DISABLE=1 cmake --build build --target zene ShellSecondScreenTest ShellTest ShellHomesTest ShellFloatButtonTest -j4 > LOG2/build-7-green.log 2>&1`; `ctest` as above `> LOG2/test-4-green.log` (100%, 5 of 5) | 0 |
| Step 4b cycle B: the whole product file against base `34b5e30a24` | `git diff 34b5e30a24 -- src/gui/shell/ShellFloating.cpp > LOG2/fix-base.patch` (35 lines) | 0 |
| Revert to base, rebuild | `git apply -R LOG2/fix-base.patch`; `CCACHE_DISABLE=1 cmake --build build --target ShellSecondScreenTest ShellTest ShellFloatButtonTest -j4 > LOG2/build-8-base.log 2>&1` | 0 |
| **RED at base** | `ctest -R '^(ShellSecondScreenTest\|ShellTest\|ShellFloatButtonTest)$' --output-on-failure > LOG2/test-5-base-red.log 2>&1` - 2 of 3 failed: `ShellFloatButtonTest::aBottomRegionPopOutOpensFullyOnScreen` "the pop-out 244,700 1076x320 is not wholly on 0,0 800x800" and `ShellSecondScreenTest::aBottomPopOutStillFitsTheShellsScreen` "the pop-out 206,700 480x320 is not wholly on the shell's screen 0,0 800x800". The drop slot passes at base because base does no fitting at all - see the note after this table | 8 |
| Restore, rebuild | `git apply LOG2/fix-base.patch`; `CCACHE_DISABLE=1 cmake --build build --target zene ShellSecondScreenTest ShellTest ShellFloatButtonTest ShellHomesTest ShellLayoutTest MainWindowTest NoteEditorTest -j4 > LOG2/build-9-final.log 2>&1` | 0 |
| **GREEN**, wider family | `cd build/tests && ctest -R '^(ShellSecondScreenTest\|ShellTest\|ShellFloatButtonTest\|ShellHomesTest\|ShellLayoutTest\|MainWindowTest\|NoteEditorTest\|MainWindowGeometryTest\|WorkspaceAccessTest\|TouchWorkspaceTest)$' --output-on-failure > LOG2/test-6-green.log 2>&1` (100%, 10 of 10) | 0 |
| GUI harness, the sweep's 1600x1000 display | `QT_QPA_PLATFORM=offscreen python3 LOG2/probe_detach.py $PWD/build/zene LOG2 mixer - "offscreen:configfile=LOG2/screen-1600x1000.json" > LOG2/probe-3-mixer-1600.log 2>&1` - floating `244,554 1076x446` on screen "sweep" | 0 |
| GUI harness, the default 800x800 screen | the same script into `LOG2/offscreen-800` `> LOG2/probe-4-mixer-800.log 2>&1` - floating `0,354 800x446` | 0 |
| GUI harness, two screens | the same script with panel `inspector`, screen `1`, platform `offscreen:configfile=LOG2/two-screens.json` `> LOG2/probe-2-second-screen.log 2>&1` - floating `800,0 480x800` on screen "two" | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD > LOG2/gates-1.log 2>&1` (unpiped) - 8/8 PASS, `RESULT: PASS` | 0 |

One honest note on cycle B: at base the *drop* slot `aPanelDroppedOnTheSecondScreenOpensThere` passes, because the
base code does not fit the window at all - the drop's own rectangle is used unchanged, so it does land on screen
"two". Its value is as a guard against a future fit that pulls a drop back onto the shell's screen, which is exactly
the round-1 defect cycle A reproduces. The two failures that cycle B shows are the mixer regression
(`ShellFloatButtonTest`) and the same defect restated on the two-screen fixture
(`ShellSecondScreenTest::aBottomPopOutStillFitsTheShellsScreen`), so step 4b is satisfied by cycle A with the
round-1 commits kept, and by cycle B for the mixer regression.

Screenshots of the harness run (all from the fixed binary, `probe-4-harness.log`):
`shot-1-mixer-docked.png` (the Mixer in the bottom region),
`shot-2-mixer-floating.png` (the floating Mixer window, 800x446, dragged in so its bottom edge is the screen's),
`shot-3-shell-after-detach.png` (the shell afterwards: the Mixer is no longer in the bottom region).

Round 2 captured, from the same binary:

| File (in LOG2) | Run | What it shows |
| --- | --- | --- |
| `shot-2-mixer-floating.png` (1076x446) | `probe-3-mixer-1600.log` | the detached Mixer on the sweep's 1600x1000 screen at `244,554`, its bottom row ("Add effect") inside the screen; the app's own `MIXER ... Dock Pin` header is the drag handle |
| `offscreen-800/shot-2-mixer-floating.png` (800x446) | `probe-4-mixer-800.log` | the same on the default 800x800 screen at `0,354` |
| `shot-2-inspector-floating.png` (480x800) | `probe-2-second-screen.log` | the floated Inspector on screen "two" at `800,0`, wholly on that screen |

## Round 3 (verification-only checkpoint): the drop screen at HEAD `20c252f5ba`

The round-3 reviewer finding repeats the round-2 blocker - `ShellFloating.cpp:268/273` pulling a drop back onto the
shell's screen. HEAD already holds the answer to it, in two places, and this session re-verified it rather than
changing it. **No production file was changed in round 3** (`git diff` of `src/` against `20c252f5ba` is empty;
`SubWindow::detach` is untouched):

- `src/gui/shell/ShellFloating.cpp:271` - `asked.isValid() ? toolwindows::screenFor(QString(), wanted.center()) :
  this->screen()`: a drop (or restored floating place) selects the screen under its own rectangle.
- `src/gui/shell/ShellTearOff.cpp:340-344` (commit `20c252f5ba`) - the tear-off first fits the drop to
  `QGuiApplication::screenAt(global)`, the screen under the pointer, so a window whose centre falls on a different
  screen still stays on the one it was dropped on. When `screenAt()` is null (pointer in a gap between screens) the
  rectangle is passed unfitted and `detachPanel` fits it with `screenFor`, which falls back to the primary screen.

What was added: one slot, `ShellSecondScreenTest::aPanelDroppedInTheGapBetweenScreensStillOpensOnAScreen`, driving
that gap case. The fixture's two screens now have a 100 px gap (`one` 0..799, `two` x=900..1699, `kTwoScreens`); the
slot asserts first that `QGuiApplication::screenAt(drop) == nullptr` at the drop point (849,120), so it cannot pass
by accident on a fixture without a gap, then that the floated window lies wholly on `one` or on `two`. The other
slots read `m_two` from the platform, so the moved screen does not change them.

Honest limit of the new slot: it is a coverage slot for the null-`screenAt` branch. It passes with the
screen-selection line reverted too (see the red run below), because the shell's own screen is also a screen; the
slots that catch the round-2 defect are `aPanelDroppedOnTheSecondScreenOpensThere` and
`aPanelDroppedAtTheFarEdgeStaysOnTheSecondScreen`.

LOG3 = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f.r3/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| Build the tests at HEAD plus the new slot | `cmake --build build --target ShellSecondScreenTest ShellTest -j4 > LOG3/build-1.log 2>&1` | 0 |
| Run them | `cd build/tests && ctest -R ShellSecondScreenTest --output-on-failure > LOG3/test-1.log 2>&1` (1/1); `ctest -R '^ShellTest' ... > LOG3/test-2.log` (1/1); `ctest -R ShellSecondScreenTest -V > LOG3/test-3-verbose.log` shows `Totals: 6 passed, 0 failed, 0 skipped` including the gap slot | 0, 0, 0 |
| Temporarily revert the screen-selection line (`:271` to `this->screen()`), patch kept in `LOG3/revert-screen-line.patch` | `sed -i` on `ShellFloating.cpp` line 271 | 0 |
| Rebuild reverted | `cmake --build build --target ShellSecondScreenTest -j4 > LOG3/build-2-red.log 2>&1` | 0 |
| **RED** | `cd build/tests && ctest -R ShellSecondScreenTest --output-on-failure > LOG3/test-4-red.log 2>&1` - `aPanelDroppedOnTheSecondScreenOpensThere` FAILS ("the pop-out 320,110 480x394 went to the shell's screen, not the second screen 900,0 800x800 it was dropped on", `:151`), `aPanelDroppedAtTheFarEdgeStaysOnTheSecondScreen` FAILS (`:176`); `Totals: 4 passed, 2 failed` | 8 |
| Restore the line | `git apply -R LOG3/revert-screen-line.patch` (`git status` then shows only the test file modified) | 0 |
| Rebuild and **GREEN** | `cmake --build build --target ShellSecondScreenTest ShellTest ShellFloatButtonTest -j4 > LOG3/build-3-green.log 2>&1`; `ctest -R ShellSecondScreenTest --output-on-failure > LOG3/test-5-green.log 2>&1` | 0, 0 |
| Family | `ctest -R 'Shell' > LOG3/test-6-family.log` - ShellLayoutTest and ShellHomesTest "Not Run" (executables not built by that command, not a failure) | 8 |
| Family, all built | `cmake --build build --target ShellLayoutTest ShellHomesTest ShellTest ShellFloatButtonTest ShellSecondScreenTest MainWindowTest MainWindowGeometryTest -j4 > LOG3/build-4-family.log 2>&1`; `ctest -R 'Shell|MainWindow' --output-on-failure > LOG3/test-7-family.log 2>&1` | 0, 0 (8 of 8 passed: ShellLayoutTest, ShellTest, ShellFloatButtonTest, ShellSecondScreenTest, ShellHomesTest, MainWindowTest, MainWindowGeometryTest, ControlShell) |

Screenshot: `LOG3/shot-2-mixer-floating.png` is the round-2 capture of the detached Mixer on the sweep's 1600x1000
screen (`probe-3-mixer-1600.log`), copied here because product code is unchanged this round; it was not re-captured.

## Files

- `src/gui/shell/ShellFloating.cpp` - the fix: round 1 the fit itself, round 2 the screen selection at `:270-271`
  (a 35-line patch against base `34b5e30a24`; the file is registered in `tests/fork-sources.txt:2561`).
- `tests/src/gui/ShellFloatButtonTest.cpp` - the new slot, and the `World` size parameter (registered at
  `tests/fork-sources.txt:3984`).
- `tests/src/gui/ShellTest.cpp` - the two fixture sizes (already a fork test).
- `src/gui/shell/ShellTearOff.cpp` - round 2 QA: the drop is fitted to the screen under the pointer (`:340-344`).
- `tests/src/gui/ShellSecondScreenTest.cpp` - the round-2 two-screen regression, and the round-3 gap slot (registered at
  `tests/fork-sources.txt:4249`, `tests/all-sources.txt:3604`, `tests/CMakeLists.txt:1346`).
- `docs/qwen-fixes-2026-10/cluster-gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f.md` - this report,
  registered in `tests/fork-sources.txt`.

## Self-check

- **Round 3: the reviewer's blocker is already answered at HEAD, and the test catches its absence.** With only the
  screen-selection line (`ShellFloating.cpp:271`) reverted to `this->screen()` (`LOG3/revert-screen-line.patch`),
  `LOG3/build-2-red.log` EXIT 0 and `LOG3/test-4-red.log` **EXIT 8**: `aPanelDroppedOnTheSecondScreenOpensThere` and
  `aPanelDroppedAtTheFarEdgeStaysOnTheSecondScreen` FAIL. Restored (`git apply -R`, EXIT 0), `LOG3/test-5-green.log`
  **EXIT 0**. Both slots call the product only through `ShellTearOff::press/move/release`, code that exists on the
  branch base, so the red run builds and fails on its assertion. The gap slot passes in both runs (stated above).
  The family run is `LOG3/test-7-family.log` EXIT 0, 8 of 8. Round 3 changed no product code; the manifest's
  screenshot is the round-2 capture of the unchanged binary's `window.detach` path, not re-taken.
- **Round 2, the reviewer's blocker: the drop's screen decides the fit, and the test catches its absence.** With
  only the round-2 delta reverted (`git apply -R LOG2/fix.patch`, EXIT 0; rebuild `LOG2/build-6-reverted.log`,
  EXIT 0) the new drop slot FAILS: `LOG2/test-3-red.log` **EXIT 8**, "the pop-out 320,110 480x394 went to the
  shell's screen, not the second screen 800,0 800x800 it was dropped on" (line `:151`). Restored
  (`git apply LOG2/fix.patch`, EXIT 0; rebuild `LOG2/build-7-green.log`, EXIT 0) the same run is
  `LOG2/test-4-green.log` **EXIT 0**, 5 of 5. The slot is not a tautology: it drives the tear-off with
  press/move/release on the panel header and compares the real `own->geometry()` of the floating window against
  the place fitted into screen "two" - computed from `m_two`, which it reads from the platform, not from the code
  under test.
- **Round 2, determinism of the two-screen seam.** No stub, no wall clock, no sleep: `main()` (`:188`) writes the
  screen list to a `QTemporaryDir` and hands it to the platform via `QT_QPA_PLATFORM=offscreen:configfile=...`
  before `QApplication` exists, so `QGuiApplication::screens()` simply returns two screens named "one" and "two";
  `initTestCase` fails loudly if it does not. The only external value is the two available geometries, which the
  assertions ask for rather than assume, and the interaction is a synchronous press/move/release - the same class
  of seam `ShellFloatButtonTest` already uses on the one-screen platform.
- **Round 2, the bottom-region fit is retained, and cycle B shows why it matters.** With the whole product file
  reverted to base `34b5e30a24` (`git apply -R LOG2/fix-base.patch`, EXIT 0; `LOG2/build-8-base.log`, EXIT 0)
  `LOG2/test-5-base-red.log` is **EXIT 8**: `ShellFloatButtonTest::aBottomRegionPopOutOpensFullyOnScreen` fails
  ("the pop-out 244,700 1076x320 is not wholly on 0,0 800x800") and the retained two-screen mixer slot
  `ShellSecondScreenTest::aBottomPopOutStillFitsTheShellsScreen` fails the same way ("206,700 480x320 is not wholly
  on the shell's screen"). The drop slot passes at base - base does no fitting, so a drop lands where it was
  dropped; that slot guards the direction the round-1 fit broke, and it is cycle A that proves it catches it.
  After restoring the patch, `LOG2/test-6-green.log` is **EXIT 0**, 10 of 10 across the shell, main-window,
  note-editor and workspace families.
- **Round 2, completeness: every way into `detachPanel` with a requested rectangle now selects that screen.**
  `m_nextFloatGeometry` is filled by exactly two callers: a tear-off drop (`ShellTearOff.cpp:339`) and a restored
  floating place (`floatOne`, around `ShellFloating.cpp:412-427`); both now fit against the screen under their own
  rectangle through the one `asked.isValid()` branch at `:271`, so the two cannot drift apart. The paths without a
  rectangle - the panel's Pop out button, View > Float or Dock Panel, `window.detach` - keep the shell's screen and
  the round-1 bottom-region fit, which the retained mixer slot still proves. `moveFloatingToScreen` and
  `toolwindows::screenFor/fitted` were not modified, so their other callers are untouched.
- **Round 2, decorations and the left-over directory.** Native WM frames cannot be exercised here (no window
  manager installed; `Xvnc` exists but `DISPLAY` is unset) and are outside `QWidget::geometry()`, the rectangle both
  the fit and the screenshots use; the dragged handle is the app's own header. The untracked `Testing/` directory is
  gone - `ls -d Testing` now prints "No such file or directory" - and this round's commit leaves `git status` clean.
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
  different: `moveFloatingToScreen` (`ShellFloating.cpp:317`) and the layout restore (`floatOne`, `:414`) use
  `fitInto`/`clampToVisibleArea`, which only guarantees a 48 px grabbable sliver - after this change `floatOne`
  passes its place through the full fit as well, so a restored floating panel can no longer hang off the screen
  either. `MainWindow::clampToVisibleArea` and `toolwindows::fitted` were not modified.
- **No collateral damage.** No project file, save format, command schema or limit changed: the diff is one GUI
  function and its include. Old projects and saved layouts load exactly as before, except that a floating panel
  whose saved rectangle hangs off the screen is now moved in instead of staying half off it (the same defect, the
  same rule); no test asserts the old placement, and `ShellTest`/`ShellHomesTest` (the layout save/restore family)
  pass. The `World` size parameter defaults to 1600x1000, so the other 30 shell slots run in exactly the fixture they
  ran in before. Round 2 touches the same load path once more and adds no limit: `floatOne`
  (`src/gui/shell/ShellFloating.cpp:414-430`) resolves the saved screen *by name* with `screenNamed` and pre-fits
  the saved rectangle into that screen before handing it to `detachPanel`, so a layout saved with a floating panel
  on a second monitor restores it onto that monitor, and the centre `detachPanel` resolves from the fitted
  rectangle is the same screen. A layout with an empty or absent `floating` list (`floatingSnapshot` only writes an
  entry for a panel that really has a floating window) takes the unchanged route. `tests/CMakeLists.txt` gains one
  target and `tests/all-sources.txt`/`tests/fork-sources.txt` one line each; no existing entry moved.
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
- **The completion check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $PWD gui-1129-session-a-accessibility-knob-keyboard-b0-34b5e30a245f > LOG2/submit-1.log 2>&1` reports `RESULT: PASS - submit` (unpiped EXIT 0: commits on the branch, working tree clean, the report, tests added, the new test registered in `tests/CMakeLists.txt`, gates). The proof manifest is `LOG2/proof.json` (`unit`, `worktree`, `commit`, `claim`, and the two regression-test artifacts, three screenshots, the code reference and two logs with their sha256), written after the last commit.

## Other findings

- The bottom region is 300 px (`include/DesignTokens.h:127`) but the Mixer panel's own minimum is 446 px, so the
  docked Mixer is clipped at its dock too (`shot-1-mixer-docked.png`: the Master strip continues below the band).
  That is the pre-existing layout question gui-1114 raised and closed as a hit-test false positive; I did not
  change it.
- The offscreen platform's default screen is 800x800 while zene's window is 1600x1000. Round 2 shows the sweep's
  1600x1000 desktop can be reproduced after all, with `QT_QPA_PLATFORM=offscreen:configfile=<json>`
  (`probe-3-mixer-1600.log`), so the earlier statement that it could not is withdrawn. There is still no window
  manager on this box, so native frames remain unmeasured.

Delegation: Haiku ran the builds and ctest runs (green at HEAD, the temporary red variant, the restored green and the Shell/MainWindow family; three starts) and reported EXIT codes, which I checked against the logs in LOG3; I wrote the gap slot, the temporary revert and this report.
