FIXED

# Cluster gui-1204-session-b-accessible-mode-large-targets--3121c182d6f2 — "Accessible mode still allows the window to exceed screen height"

Finding: `src/gui/MainWindow.cpp:330` (sweep 050/m0-train-62, chunk-09, severity blocker). The window shell was
not where the extra height came from; the minimum came from the mixer panel. Product change:
`src/gui/MixerView.cpp`. Regression test: `tests/src/gui/AccessibleWindowHeightTest.cpp`.

## The defect, seen

- The sweep's own window listing, after the accessible-mode restart:
  `0x200011  MAIN 'Untitled* - Zene Studio 0.4.0-alpha.10236+8e48d6b' at 0,0 size 1600x1055` on a
  1600 x 1000 screen, with the mixer docked in the bottom region
  (`/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/session/runs/m0-train-62/chunk-09/events.jsonl`,
  command items 60, 79 and 100).
- Measured in this worktree with the product change absent, by a temporary probe inside
  `MainWindowGeometryTest` (since reverted; the run is `probe-heights-7.log` in the log folder):

| state | main window minimum height | mixer's own minimum height |
| --- | --- | --- |
| arrange + mixer docked (the sweep's state) | 1044 px | 523 px |
| Mix view / edit view + mixer + note editor | 1135 px | 523 px |
| standard mode, arrange + mixer (`probe-heights-5.log`) | 490 px | — |

- Cause: a mixer strip is a column of 44 px targets in accessible mode (`tokens::targetSize()`), and the
  channel area refuses vertical scrolling of the strip (`src/gui/MixerView.cpp:227`,
  `Qt::ScrollBarAlwaysOff`) while its minimum height is one whole strip plus a scroll-bar extent
  (`src/gui/MixerView.cpp:235`, `mixerChannelSize.height() + scrollBarExtent`). The `mixerZones` splitter
  was a direct child of the view's outer layout, so that minimum became the panel's, the dock's and the main
  window's. A window shown maximised cannot be smaller than its layout minimum, so the 44 px target size
  turned into 55 px of window below the screen edge with no scroll fallback anywhere: the blocker.

## Fix

`src/gui/MixerView.cpp:134-152`: the dock zones (`mixerZones` QSplitter) now sit in a vertical `QScrollArea`
(`mixerZoneScroll`, NoFrame, widgetResizable, focus to the strips) — the pattern `DevicePanel.cpp` already
uses for its cards — so a panel shorter than a strip scrolls to it instead of growing the window. The
New-channel / Return add column is outside the scrolling content, in a `bodyRow` QHBoxLayout
(`src/gui/MixerView.cpp:145-152` and `:291`), which keeps the gui-1030 contract that those buttons stay on
screen in a narrow panel (`tests/src/gui/MixerZonesTest.cpp:380`). Zone docking, `relayoutZones`, the
widths, the strips, the dock hosts and every signal are unchanged; the splitter is the same object, only its
parent changed.

After the fix, the same probe (`probe-heights-8.log`): the mixer's minimum 523 → 150 px, the main window's
minimum 1044 → 671 px with the mixer docked, 1135 → 762 px in the Mix view, and every view/panel combination
is at most 858 px — under the 1000 px screen. A panel with the room shows no scroll bar.

## Regression test

`tests/src/gui/AccessibleWindowHeightTest.cpp` (new; registered at `tests/CMakeLists.txt:1784-1787` and
`:4553`, `tests/fork-sources.txt:4319`, `tests/all-sources.txt:3465`; the changed upstream file is in
`tests/upstream-modifications.txt:5897`). The fixture seeds `ui density="accessible"` into a temporary
`zene.xml` before `guitest::startGui`, which is the sweep's restart, and asserts `tokens::accessibleMode()`.
Then:

- `theMixViewFitsA1000PixelScreen` — the Mix view's minimum window height is at most 1000 px.
- `theDockedMixerFitsA1000PixelScreen` — the sweep's state (arrange, mixer docked) is at most 1000 px, the
  `mixerZoneScroll` fallback exists, its vertical scroll bar is visible in the short panel, and the zones
  keep their whole minimum height instead of being cut.
- `aWindowWithRoomForTheStripsShowsNoScrollBar` — at 1400 px tall the scroll bar is gone, so the fallback
  changes nothing when there is room.

No skip, no sleep, no wall clock: the fixtures settle the layout with
`QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest)` plus `processEvents()` and compare
numbers the layout computes.

## Commands run

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1204-session-b-accessible-mode-large-targets--3121c182d6f2`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1204-session-b-accessible-mode-large-targets--3121c182d6f2.r1/logs`.
Step 4b is one scripted run, `proof-cycle-1.log`, so every exit code below is copied from that file:

| command | EXIT |
| --- | --- |
| `git diff HEAD -- src/gui/MixerView.cpp > .../logs/fix.patch` | 0 (`DIFF_EXIT=0`) |
| `git apply -R .../logs/fix.patch` (product change removed) | 0 (`REVERSE_EXIT=0`) |
| `cmake --build build --target zene AccessibleWindowHeightTest -j4` | 0 (`BUILD_RED_EXIT=0`) |
| `cd build/tests && ctest -R '^AccessibleWindowHeightTest$' --output-on-failure` | **8** (`CTEST_RED_EXIT=8`) |
| `git apply .../logs/fix.patch` (fix restored) | 0 (`APPLY_EXIT=0`) |
| `cmake --build build --target zene AccessibleWindowHeightTest -j4` | 0 (`BUILD_GREEN_EXIT=0`) |
| `cd build/tests && ctest -R '^AccessibleWindowHeightTest$' --output-on-failure` | 0 (`CTEST_GREEN_EXIT=0`) |
| `cd build/tests && ctest -R '^(MixerZonesTest\|MixerPinnedStripsTest\|MixerModesTest\|MixerSelectionIdentityTest\|MixerPopOutFitTest\|MixerStripFeaturesTest\|MixerMeteringTest\|AccessibleShellSizingTest\|AccessibleWindowHeightTest\|ShellTest\|MainWindowTest)$' --output-on-failure` | 0 (`CTEST_FAMILY_EXIT=0`), 11/11 passed |

The red run, quoted from the same log (`3 of 5 cases failed`):

```
FAIL!  : AccessibleWindowHeightTest::theMixViewFitsA1000PixelScreen() 'minimum <= ScreenHeight' returned FALSE. (the main window needs 1135 px in the Mix view, more than the 1000 px screen)
FAIL!  : AccessibleWindowHeightTest::theDockedMixerFitsA1000PixelScreen() 'minimum <= ScreenHeight' returned FALSE. (the main window needs 1044 px with the mixer docked, more than the 1000 px screen)
FAIL!  : AccessibleWindowHeightTest::aWindowWithRoomForTheStripsShowsNoScrollBar() 'scroll != nullptr' returned FALSE. ()
```

That the patch is exactly the product change: `git diff HEAD -- src/gui/MixerView.cpp` compared with
`diff -u fix.patch` gave EXIT 0 (identical).

GUI harness — the app's own control socket drives the real window, not the test fixture: accessible config,
Arrange with the mixer docked, then the Mix view, each captured with `window.screenshot`:

| command | EXIT |
| --- | --- |
| `python3 .../logs/drive-accessible-mixer.py build/zene .../logs` | 0 (`driver-2.log`) |

Pictures from that run, both 1600x1000 (the screen's whole height) in `accessible` appearance:
`accessible-mixer-docked.png` (sha256 `0ddab613b64e55fd4a5a219b6aecca30d5100d1ba94ee387b1bd430cb59665e5`) —
the mixer docked below the arrangement, the New-channel and Return buttons whole, the footer and the bottom
toolbar on the screen; `accessible-mix-view.png` (sha256
`bbaa1a81abb191d85ec5bdf0031e80311b6bd4c8f45040b70f02e98af9ba8926`). The crop
`crop-mixer-zone-right.png` shows the vertical scroll bar at the right edge of the short strip panel with the
add column still beside it.

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` → all 8 gates
PASS, `RESULT: PASS`, EXIT 0 (`gates-1.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `CTEST_RED_EXIT=8`, three failing cases quoted above. Restored: `CTEST_GREEN_EXIT=0`. The reversal and the
  restoration are `REVERSE_EXIT=0` and `APPLY_EXIT=0` in the same `proof-cycle-1.log`, and `fix.patch` is
  byte-identical to `git diff HEAD -- src/gui/MixerView.cpp`.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The seam is the config file: the
  fixture writes `ui density="accessible"` into a `QTemporaryDir`'s `zene.xml` before `guitest::startGui`, so
  the process reads it on the same path the sweep's restart used, and `QVERIFY2(tokens::accessibleMode(), …)`
  fails loudly if that did not take. Layout is settled with `sendPostedEvents(nullptr, QEvent::LayoutRequest)`
  and `processEvents()` before reading `minimumSizeHint().height()`; every assertion compares layout numbers,
  not durations. No `QSKIP`, `QEXPECT_FAIL` or sleep anywhere.
- **The fix is at the cause and complete; every caller and sibling was checked.** `m_zoneSplitter` is read by
  the zone docking code and `relayoutZones` (`src/gui/MixerView.cpp`), which still see the same widget — only
  its parent changed, so dock/undock and the splitter sizes are untouched. The outer layout's single stretch
  item is now `bodyRow`, which holds the same scroll area and the same add column, so no widget was dropped.
  The narrow-panel contract on the add buttons is covered by `MixerZonesTest::theAddButtonsStayOnScreenInANarrowMixView`
  (`tests/src/gui/MixerZonesTest.cpp:380`), which passes in the family run, as do the pop-out path
  (`MixerPopOutFitTest`), the pinned strips, the modes, the metering and the shells.
- **No collateral damage.** The change is layout only: no save file, project file or load path is touched, so
  old projects and saved data load exactly as before. No new limit or check exists that other callers could
  legitimately exceed — the scroll area adds no bound, the mixer keeps its horizontal scrolling, its
  preferred width and its six-strip size hint. The test writes only into a `QTemporaryDir`. Behaviour outside
  the bug (docking, widths, strip contents, mode bar, sends banner) is unchanged.
- **Audio thread, undo, control commands.** Nothing was added: no allocation, lock, wait or log on the render
  thread (the change is in a constructor and one layout line, touched from the GUI thread), no new control
  command (the test uses the existing `window.set_view`, `window.toggle` and `window.get_state`, so the
  `ControlCommandsSnapshot` canary is unchanged), and no undo step.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not claimed; the verdict is FIXED, with the defect reproduced at the
  numbers above.

## Other findings

- Width was never constrained: sweep chunk-11 lists the same window as `1600x1000` only after some views, and
  `.../m0-train-62/chunk-11/events.jsonl` shows `MAIN … size 1891x1000` on the same 1600 px screen. This
  finding is about height, and this fix does not change any width.
- The pattern editor's minimum width is 1644 px in accessible mode (`probe-heights-4.log`:
  `"arrange/pattern" window size QSize(1600, 1044) minHint QSize(1644, 701)`), so that view pushes the window
  past a 1600 px screen sideways. Out of scope here; it is a width defect of the same family.
- Pre-fix, `"arrange/devices"` was already forced to `QSize(1600, 1044)` by the same mixer minimum
  (`probe-heights-4.log`); the device panel's own cards scroll and were not the cause.
