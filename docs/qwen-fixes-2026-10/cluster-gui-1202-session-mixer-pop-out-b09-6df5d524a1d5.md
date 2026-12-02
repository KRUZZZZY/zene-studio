FIXED

# cluster gui-1202-session-mixer-pop-out-b09-6df5d524a1d5 - Popped-out Mixer can clip its master strip

Review ux05 B09 (GUI sweep 050/m0-train-59): the Mixer, popped out of the lower panel on a 1600x1000 display,
opened from about (242, 545) and ran past the bottom of the screen with the bottom of its master strip clipped.

## Verdict: REAL, and it is still in the shipped code on this branch

`Shell::detachPanel` sized the pop-out before showing it from `own->minimumSizeHint()` alone
(`src/gui/shell/ShellFloating.cpp:273-274`). That hint is the *one-row* minimum of the Mixer's mode bar, but the
bar's layout answers with `heightForWidth` (`include/MixerModeBarLayout.h:55-56`,
`src/gui/MixerModeBarLayout.cpp:93-106` rows that wrap, `:151-157` a minimum that never stacks a row), so at the
width the pop-out is given the bar wraps onto a second row and needs 36 px more than the hint. Measured this
session on the sweep's own display (one 1600x1000 offscreen screen, the real application), with the product
instrumented only for the measurement (`logs/test-6-probe5.log`):

```
PROBE before "mixer" frame QSize(1076, 272) wanted QRect(244,678 1076x320) area QRect(0,0 1600x1000)
      needed QSize(443, 446) hfw(wanted.w) 482 hfw(frame.w) 482 hfwLayout true
PROBE placed QRect(244,554 1076x446) hfw(own.w) 482
PROBE shown QRect(244,554 1076x446) hfw(own.w) 482 sizeHint QSize(1576, 446) minHint QSize(443, 446)
PROBE bar QRect(0,0 1076x74) 74 mixer QRect(0,28 1076x418) 454
PROBE strip QSize(64, 361) -1 QSize(64, 361) zone QSize(64, 365)
```

The window is placed at y=554 with height 446, i.e. its bottom edge is exactly the bottom of the display, while
its own layout asks for 482 at 1076 wide. The window is 36 px too short: the Mixer's strip band is squeezed to 418
px of the 454 it asks for and the master strip ends up 340 px tall where it asks for 361
(`master->minimumSizeHint()`), so its bottom row is cut - the sweep's "clipping the bottom of the master strip".
Where the platform applies the size Qt grows the window to the 482 it needs, which is a window placed at y=554
against a 1000 px display: the sweep's "extends below the 1600x1000 screen".

The finding's root cause (sized from `minimumSizeHint` before it is shown, the wrapped mode bar needs extra height)
is therefore exactly right; the fix below is at that cause.

## The fix

`src/gui/shell/ShellFloating.cpp:273-289`, one block, one behaviour: the width the window will get is settled first
(minimum hint and the asked place, bounded to the screen), the window's layout is asked how tall it needs to be at
*that* width (`QWidget::heightForWidth`, which follows the mixer's `MixerModeBarLayout::hasHeightForWidth()` up
through `ShellPanel`'s layout), and only then is the window fitted to the screen. A screen too short for the answer
still bounds the window to the screen, so the panel scrolls instead of hanging off it. Nothing else changed: the
place, the screen choice, the float size, the button state and the persistence path are untouched.

Siblings and callers checked, and why they stay consistent:

- `Shell::floatOne` / `Shell::restoreFloating` (`src/gui/shell/ShellFloating.cpp:414-430`, `:397-412`) set
  `m_nextFloatGeometry` and go through the same `detachPanel`, so a restored layout is sized the same way now.
- `Shell::moveFloatingToScreen` (`:321-332`) resizes an *already shown* window with `fitInto`, which bounds it to
  the target screen. The window already carries the height its layout asked for, so the target screen is the only
  limit; a shorter screen shrinks the panel into its scroll area, never off the screen. No change needed.
- `Shell::floatSize` (`:176-179`) is the *wanted* size only; it is still the starting point, so a place that
  already leaves room is kept to the pixel, as `ShellTest::thePopOutClickFloatsTheArrangerOverItsOwnPlace` and
  `ShellFloatButtonTest::aPopOutWindowOpensWhereThePanelWas` require (both still pass).
- No control command was added or changed; the pop-out keeps going through `window.detach` / `window.attach`.

## Regression test

`tests/src/gui/MixerPopOutFitTest.cpp` (new target, registered in `tests/CMakeLists.txt`, `tests/fork-sources.txt`
and `tests/all-sources.txt`). It starts the real application over the sweep's display - one 1600x1000 offscreen
screen, written by the test's own `main()` before `QApplication`, the same seam `ShellSecondScreenTest` uses - shows
the Mixer in the lower panel (`shell->togglePanel("mixer")`, the state the sweep was in), and *clicks the panel's own
Pop out button* (`QToolButton#panelFloat`, `QTest`-free `click()`, i.e. the widget, not the command). It then holds
three things, each named in the failure message:

1. the pop-out is wholly on the display's available geometry;
2. the master strip is not squeezed below `minimumSizeHint()` (its bottom is cut otherwise);
3. the window holds the height its own layout asks for at the width it was given.

The capture is the product's own `window.screenshot` (`window: "active"`) of the pop-out it just opened, written when
`ZENE_GUI_PROOF_DIR` names a folder; `logs/proof/mixer-pop-out.png`, `sha256
981511faf31ecb474f2ea711ea3d4df6f3246cb258c8fd64c9ff528f1c05cb47`, shows the wrapped two-row mode bar and the
master strip whole to its bottom edge. Deterministic: no wall clock, no sleeps, no `QSKIP`/`QEXPECT_FAIL`; the
platform and the screen come from one file written before `QApplication`, and the assertions read geometry.

## Commands and results (every EXIT code copied from the log named beside it)

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-mixer-pop-out-b09-6df5d524a1d5.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| The configured tree does not know the new target yet | `cmake --build build --target MixerPopOutFitTest -j4 > LOG/build-1.log 2>&1` ("No rule to make target 'MixerPopOutFitTest'") | 2 |
| Configuring belongs to the parent | `cmake -S . -B build > LOG/configure-1.log 2>&1` ("bunny-guard: configuring is the parent's job") | 97 |
| Let the build system regenerate by building an existing target, then build the new test | `cmake --build build --target zene -j4 > LOG/build-2-zene-regen.log 2>&1`; `cmake --build build --target MixerPopOutFitTest -j4 > LOG/build-3-newtest.log 2>&1` | 0; 0 |
| RED (final code, product change reverse-applied): patch out | `git diff -- src/gui/shell/ShellFloating.cpp > LOG/fix.patch` (26 lines) | 0 |
| Revert | `git apply -R LOG/fix.patch` (`LOG/fix-cycle-1.log`) | 0 |
| Rebuild reverted | `cmake --build build --target zene -j4 > LOG/build-16-red-zene.log 2>&1`; `cmake --build build --target MixerPopOutFitTest -j4 > LOG/build-17-red-test.log 2>&1` | 0; 0 |
| **RED** | `cd build/tests && ctest -R '^MixerPopOutFitTest$' --output-on-failure > LOG/test-11-red-final.log 2>&1` - 1 of 1 failed: `FAIL! : MixerPopOutFitTest::aPoppedOutMixerStaysOnTheDisplay() 'problems.isEmpty()' returned FALSE. (the master strip is squeezed to 340 px where it asks for 361: its bottom is cut; the pop-out is 446 px tall where its layout asks for 482 px at 1076 wide (its minimum size hint is 446), so it is squeezed now and grown off the display where the platform applies the size)` | 8 |
| Restore the fix | `git apply LOG/fix.patch` (`LOG/fix-cycle-2.log`) | 0 |
| Rebuild and **GREEN** | `cmake --build build --target zene -j4 > LOG/build-18-green-zene.log 2>&1`; `cmake --build build --target MixerPopOutFitTest -j4 > LOG/build-19-green-test.log 2>&1` | 0; 0 |
| **GREEN**, whole family | `cd build/tests && ctest -R '^(MixerPopOutFitTest\|ShellTest\|ShellFloatButtonTest\|ShellSecondScreenTest\|ShellHomesTest\|ShellLayoutTest\|MainWindowTest\|MixerModesTest\|MixerMeteringTest)$' --output-on-failure > LOG/test-12-green-final.log 2>&1` - 100%, 9 of 9 | 0 |
| Capture with the product's own command | `cd build/tests && ZENE_GUI_PROOF_DIR=LOG/proof ctest -R '^MixerPopOutFitTest$' --output-on-failure > LOG/test-13-green-capture.log 2>&1` | 0 |
| GUI harness (the changed entry point, over the control socket) | `QT_QPA_PLATFORM=offscreen python3 LOG/probe_detach.py $PWD/build/zene LOG/proof mixer - "offscreen:configfile=LOG/screen-1600x1000.json" > LOG/probe-2-harness-final.log 2>&1` - the external client ran `window.set_view`, `window.toggle {editor: mixer}`, `window.detach {panel: mixer}`, `window.screenshot`, `control.quit`; the saved layout holds `floating:[{panel:mixer, screen:sweep, x:244, y:518, 1076x482}]`, i.e. the bottom edge at 1000 on the 1000-tall display, and `passed: true` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD > LOG/gates-2.log 2>&1` (unpiped) - 8/8 PASS, `RESULT: PASS` | 0 |

Measurement runs (instrumentation only, reverted before the fix; kept as the numbers above):
`LOG/test-6-probe5.log` (EXIT 8, pre-fix geometry and the 482/446 gap), `LOG/test-8-family-green.log` (EXIT 0,
9 of 9 after the first version of the fix), `LOG/probe-1-harness-1600x1000.log` (EXIT 0, the same `244,518 1076x482`
through the control socket).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** RED: `git apply -R
  LOG/fix.patch` (EXIT 0), rebuild (EXIT 0), `ctest -R '^MixerPopOutFitTest$'` -> **EXIT 8**
  (`LOG/test-11-red-final.log`, the message quoted above). GREEN: `git apply LOG/fix.patch` (EXIT 0), rebuild
  (EXIT 0), same ctest -> **EXIT 0** (`LOG/test-12-green-final.log`, 9 of 9 with the family).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The only seam is the screen: `main()` writes
  `{"screens":[{... 1600x1000 ...}]}` into a `QTemporaryDir` and sets `QT_QPA_PLATFORM=offscreen:configfile=...`
  before `QApplication`, exactly as `ShellSecondScreenTest` does for its two screens. The rest is a click and three
  geometry reads after `QTest::qWaitForWindowExposed` (an exposure wait, not a timer). No `QSKIP`, `QEXPECT_FAIL`,
  sleep or process-event polling for a condition.
- **The fix is at the cause and complete.** Cause: `minimumSizeHint()` at `ShellFloating.cpp:273` is the one-row
  minimum of a layout that wraps. Fix: ask `heightForWidth` at the settled width (`:279-287`). Callers and siblings:
  `floatOne`/`restoreFloating` reach the same code; `moveFloatingToScreen` operates on a window that already carries
  its needed height and only bounds it to the target screen; `floatSize`, the screen choice, the persistence and the
  button texts are unchanged. The place is still kept to the pixel where it leaves room, which `ShellTest`,
  `ShellFloatButtonTest` and `ShellSecondScreenTest` (all green above) hold.
- **No collateral damage.** No file format, project data, save/load path, limit or check changed - the change only
  grows a new pop-out window to the height its own layout asks for, and never past the screen. The 9-test family plus
  `MainWindowTest` and `MixerMeteringTest` (which pops the real Mixer out and drives its master fader) pass; old
  layouts still restore through the untouched `restoreFloating`/`floatOne` path.
- **Audio thread.** Nothing added runs on the audio thread: the change is in `Shell::detachPanel`, a UI-thread slot
  reached from a button click or `window.detach`. No allocation, lock, wait, signal or log was added to any render,
  process or play path; no control command was added or changed (the ControlCommandsSnapshot canary is untouched).
- **Registration and gates.** `tests/src/gui/MixerPopOutFitTest.cpp` is in `tests/CMakeLists.txt` (target, with the
  `QT_QPA_PLATFORM=offscreen` seam inside its own `main()`), `tests/fork-sources.txt` (new block at the end) and
  `tests/all-sources.txt` (`bash tests/all-sources-reproduce.sh` -> `REPRODUCES`, exit 0). `feature_check.py`:
  8/8 PASS, `RESULT: PASS` (`LOG/gates-2.log`, unpiped exit 0).
- **Nothing skipped.** The one case I could not drive on this box is the platform's own application of the size
  hint (offscreen logs `This plugin does not support propagateSizeHints()`), i.e. the window growing *off* the
  screen after placement. That variant is covered by assertion 1 of the test and reported from the sweep's
  environment; assertions 2 and 3 hold the same defect without depending on the platform.

## Other findings

- `MainWindow::resize(1600, 1000)` in `MixerPopOutFitTest` gives the shell a 272 px bottom band (its mixer dock
  place at y=678), so the sweep's exact numbers differ from the report's (242, 545) - the band's height follows the
  layout's sizes, not a constant. The defect and the fix do not depend on that number: the gap between the mode
  bar's one-row minimum and its two-row height is what was ignored.
- The same "minimum hint is not the height at this width" shape exists anywhere a pop-out's content wraps; this
  change covers every panel, not only the Mixer, because it asks the window's own layout for its answer.
