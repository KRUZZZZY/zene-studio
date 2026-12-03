FIXED

# Cluster gui-1202-session-c-sfz-player-instrument-b01 - Double-clicking a browser instrument starts a drag instead of loading it

## Verdict and what was real

REAL. The instrument browser's rows are child widgets laid over their tree items
(`QTreeWidget::setItemWidget`, `src/gui/PluginBrowser.cpp:253`). The tree's activation path -
`itemActivated`, which loads the row's instrument on a new track - was therefore never reached
by a click on a row (`src/gui/PluginBrowser.cpp:137-139`), and the row started its drag on the
left *press*:

```
src/gui/PluginBrowser.cpp:424-433   (before this fix)
void PluginDescWidget::mousePressEvent( QMouseEvent * _me )
{
    Engine::setDndPluginKey(&m_pluginKey);
    if ( _me->button() == Qt::LeftButton )
    {
        new StringPairDrag("instrument",                       // line 429 in the patrol's finding
            QString::fromUtf8(m_pluginKey.desc->name), m_logo, this);
        leaveEvent( _me );
    }
}
```

`StringPairDrag`'s constructor runs the drag to completion (`src/gui/StringPairDrag.cpp:81`,
`exec( Qt::CopyAction, Qt::CopyAction )`), which takes the mouse for the drag's whole lifetime.
So a press-and-release was a cancelled drag, and the second press of a double click was never
delivered to the row as an activation either: a double-clicked instrument loaded nothing and only
dragging it onto the arranger worked - exactly the finding's observation. The row already had a
load path (`openInNewTrack()`, `src/gui/PluginBrowser.cpp:494`, used by the tree's
`itemActivated` and by the row menu's "Send to new instrument track"); the press just never let
any of them run.

## The fix

The row now records where a left press landed and starts its `StringPairDrag` only once the
pointer has moved `QApplication::startDragDistance()` away from it - the same pattern the file
browser's rows use (`src/gui/FileBrowser.cpp:929-931`, `m_mousePressed`/`m_pressPos` clears on
release at `:985`) - and it loads its instrument on a double click, the activation the tree
cannot deliver to an item widget:

| File | Change |
|---|---|
| `src/gui/PluginBrowser.cpp:429-437` | `mousePressEvent()` records `m_pressPos`/`m_leftPressed`; no drag |
| `src/gui/PluginBrowser.cpp:442-450` | `mouseMoveEvent()` starts the `"instrument"` drag past the drag distance |
| `src/gui/PluginBrowser.cpp:453-457` | `mouseReleaseEvent()` clears `m_leftPressed` (also calls the base, so event propagation is unchanged) |
| `src/gui/PluginBrowser.cpp:462-471` | `mouseDoubleClickEvent()` calls `openInNewTrack()` for a left double click |
| `include/PluginBrowser.h:97-112` | the three overrides and the two members |

The drag still carries the same key and value (`"instrument"`, `desc->name`) and the same
`Engine::setDndPluginKey()` is still set on the press, so every drop target
(`TrackContainerView::dropEvent`, `src/gui/editors/TrackContainerView.cpp:597-604`) receives what it
did before. Nothing new runs on the audio thread, no command was added, no undo step changed:
the diff is mouse-event handling in one GUI widget.

## Regression test

`tests/src/gui/PluginBrowserRowTest.cpp` (new; registered in `tests/CMakeLists.txt`,
`tests/all-sources.txt`, `tests/fork-sources.txt`). It builds the real `PluginDescWidget` for a
descriptor no module provides (so the loader takes the product's missing-plug-in path - a
placeholder and a warning, no dialog in an unattended run - and the test depends on no plug-in
build) and drives the row with real `QMouseEvent`s in the order the platform delivers a double
click: press, release, double-click, release.

| Case | What it proves |
|---|---|
| `aDoubleClickLoadsTheInstrumentOnANewTrack` | the reported defect: a double click puts the instrument on a new track (1 instrument track) |
| `aSingleClickLoadsNothing` | a click is not an activation (0 tracks) |
| `aPressAndMovePastTheDragDistanceLoadsNothing` | a press-and-move stays a drag, never a load (0 tracks) |
| `aSecondDoubleClickLoadsASecondTrack` | the row keeps working: the second double click loads the second track (2 tracks) |
| `theTreesActivationOfTheRowStillLoadsOnANewTrack` | the other path into the same load (`openInNewTrack()`, which `itemActivated` calls) still works (1 track) |

No wall-clock bound, sleep or wait on a timer appears anywhere in the oracle. The loader thread
the row starts is joined with `QThread::wait()` (deterministic, no timeout) before the row is
destroyed; `settle()` only drains posted events (`sendPostedEvents` + `processEvents`) so the new
track's view is laid out before the proof capture.

## Commands and exit codes (logs in the run's log folder)

`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-c-sfz-player-instrument-b01-4a2f1a27cf19`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sfz-player-instrument-b01-4a2f1a27cf19.r1/logs`.

| Step | Command | EXIT |
|---|---|---|
| RED build (test only, product unfixed) | `cmake --build build --target PluginBrowserRowTest -j4` - `build-red-1.log` | 0 |
| RED run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-red-1.log` | 8 (2 cases: Actual 0, Expected 1) |
| GREEN build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-green-1.log` | 0 |
| GREEN run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-green-1.log` | 0 |
| GREEN per case | `cd build/tests && ./PluginBrowserRowTest` - `test-green-1-detail.log` | 0 (7 passed, 0 failed) |
| 4b patch | `git diff -- src/gui/PluginBrowser.cpp include/PluginBrowser.h > $L/fix.patch` - `step4b-reverse-2.log` | 0 |
| 4b revert | `git apply -R $L/fix.patch` - `step4b-reverse-2.log` | 0 |
| 4b RED build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-red-5.log` | 0 |
| 4b RED run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-red-5.log` | 8 (`aDoubleClickLoadsTheInstrumentOnANewTrack` and `aSecondDoubleClickLoadsASecondTrack`: Actual 0, Expected 1) |
| 4b restore | `git apply $L/fix.patch` - `step4b-restore-2.log` | 0 |
| 4b GREEN build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-green-6.log` | 0 |
| 4b GREEN run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-green-6.log` | 0 |
| family | `cd build/tests && ctest -R '^(PluginBrowserRowTest\|BrowserDragUrlTest\|FileBrowserPreviewTeardownTest)$' --output-on-failure` - `test-family-3.log` | 0 (3/3 passed) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py $W` - `gates-1.log` | 0 (all eight rows PASS; `RESULT: PASS`) |
| GUI proof | `ZENE_GUI_PROOF_DIR=$L/gui-proof ./PluginBrowserRowTest` (drives the real row, then `window.screenshot`) - `gui-harness-2.log` | 0 |

The family run covers the two sibling browser tests that are built in this worktree's tree.
`BrowserSearchRowsTest`, `BrowserTagMenuTest`, `BrowserProjectMediaTest`, `BrowserTempoKeyGuiTest`,
`FileSearchJobTest`, `TrackRouteDropTest` and `FileBrowserPreviewTeardownTest` have CMake targets
here but no built executable, so `ctest` reports them `Not Run` (`test-family-1.log`, EXIT 8) -
building all of them was out of scope for this fix. The two that are built
(`BrowserDragUrlTest`, `FileBrowserPreviewTeardownTest`) pass with the fix.

## GUI proof (the changed entry point in use)

The screenshots are the product's own `window.screenshot`, invoked by the test through the
control registry after it drove the row; `ZENE_GUI_PROOF_DIR` is what enables the capture, so a
plain `ctest` run writes nothing.

| File | sha256 | What it shows |
|---|---|---|
| `gui-proof/proof-1-before-double-click.png` | `d957733053a81d5ea94ad20a28a6f6cc03e3e1abc4712b43d7eb675df4d07861` | the main window with the Browser panel ("Instrument Plugins") and an empty arranger |
| `gui-proof/proof-2-after-double-click.png` | `bf3877219e7624af87f2fae2357498db7aac94dfd43317fe0af8df21b1822535` | the same window after the double click on the row: a new instrument track in the arranger (the before/after pair is the finding's "no visible track" against "a track appears") |
| `gui-proof/proof-3-the-driven-row.png` | `85ae743e2d5887532da06ac6003b880271b1d0d4c32f0bad1d08b64b226de78d` | the row widget the drive pressed, as it draws itself (240x24) |

The plug-in modules are not built in this worktree (`build/plugins/<name>/` holds no modules), so
no real SFZ Player row can exist here; the loader resolves the test descriptor to the product's
missing-plug-in placeholder, which is why the proof shot's track reads "dummy". The driven widget
is the shipping `PluginDescWidget` and the decisions it makes are the ones under test.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Proven twice with the final test file: `test-red-1.log` (EXIT 8) on the unfixed product, and
  the 4b cycle - `git apply -R` EXIT 0, `build-red-5.log` EXIT 0, `test-red-5.log` EXIT 8
  (`Actual (instrumentTracks()): 0`, `Expected (1): 1` in two cases), `git apply` restore EXIT 0,
  `build-green-6.log` EXIT 0, `test-green-6.log` EXIT 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The oracle is the song's
  instrument-track count right after a fixed sequence of mouse events; the only wait is
  `QThread::wait()` on the loader the row starts (no timeout), and `settle()` drains posted events
  rather than sleeping. No `QTest::qWait`, `QTRY_*`, timer, or elapsed-time assertion appears in
  the test.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  drag started on the press; it now starts on the move, and the activation the tree cannot deliver
  to an item widget is handled by the row itself. The other entries into the same load are
  unchanged and consistent: `itemActivated` → `openInNewTrack()` (`src/gui/PluginBrowser.cpp:137-139`),
  the row menu's "Send to new instrument track" → `openInNewInstrumentTrack()`
  (`src/gui/PluginBrowser.cpp:474-484`), and the same function the new double-click calls. The
  sibling rows that start drags were checked: `FileBrowserTreeWidget` already defers its drag to
  `mouseMoveEvent` (`src/gui/FileBrowser.cpp:929-931`), which is the pattern copied here;
  `PluginDescWidget` is the only user of the widget class and has no other press path.
- **No collateral damage.** Old projects and saved data are untouched: no model, serialisation,
  command, or file-format code changed. No limit or check was added. The drag payload
  (`"instrument"`, `desc->name`), the DnD key set on the press, and the drop side are byte-for-byte
  the same, so dragging onto the arranger, a track, or the song editor behaves as before
  (`BrowserDragUrlTest` still passes, `test-family-3.log` EXIT 0). Event propagation is unchanged:
  the new release handler calls the base implementation exactly as the inherited one did.
- **Undo and realtime.** No undo step is added or removed (the load is the same
  `Track::create`-based action it was), no control command was added, and nothing new runs on the
  audio thread - the diff is `QMouseEvent` handling in one GUI widget plus two members.
- **No ALREADY-FIXED/FALSE-POSITIVE claim to support**: the verdict is FIXED; the pre-fix code
  above is the evidence the defect existed on this branch.
- **Registration.** `tests/CMakeLists.txt` (target + `QT_QPA_PLATFORM=offscreen` property),
  `tests/all-sources.txt` and `tests/fork-sources.txt` name the new test;
  `tests/upstream-modifications.txt` records this change against the two inherited files
  (`include/PluginBrowser.h`, `src/gui/PluginBrowser.cpp`) in their existing ledger entries.

## Other findings (not changed here)

- `src/gui/BrowserSearchView.cpp:324-338` starts its `StringPairDrag` from `itemPressed` (through
  `pressRow()`), the same press-starts-a-drag shape this fix removes from the instrument browser.
  A double click on a search result is therefore swallowed there too. It is a different widget and
  outside this cluster's scope.
- The plugin modules are not built in this worktree's build tree, so the instrument browser lists
  no instruments and the real SFZ Player entry cannot be driven end to end here. Building all
  plugins was not part of this fix.
- `BrowserTempoKeyGuiTest`, `BrowserTagMenuTest`, `BrowserProjectMediaTest`, `BrowserSearchRowsTest`,
  `FileSearchJobTest` and `TrackRouteDropTest` have registered CMake targets but no built
  executable in this tree; `ctest` reports them `Not Run` (`test-family-1.log`).
