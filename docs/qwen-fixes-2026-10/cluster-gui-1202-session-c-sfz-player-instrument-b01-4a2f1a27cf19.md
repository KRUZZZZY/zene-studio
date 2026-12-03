FIXED

# Cluster gui-1202-session-c-sfz-player-instrument-b01 - Double-clicking a browser instrument starts a drag instead of loading it

## Round 2: what the send-back asked for, and what changed

Round 1's regression proved the row's handler but its GUI proof drove an unattached
`PluginDescWidget` built for a descriptor no module provides, so the capture showed a placeholder
track ("dummy") and no browser row. That was a fair send-back: the proof did not show the reported
interaction.

Round 2 drives the row the product actually shows. `PluginBrowserRowTest` now:

- finds the main window's own `PluginBrowser` (`BrowserPanel` creates it,
  `src/gui/shell/BrowserPanel.cpp:320`) and the row it lists for a **real instrument module**,
  `tripleoscillator` (`tests/src/gui/PluginBrowserRowTest.cpp:72-73`, `:76-113`);
- is built with that module: `tests/CMakeLists.txt:3429-3439` adds
  `add_dependencies(... tripleoscillator)`, `ENABLE_EXPORTS ON` and the
  `LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"` definition the mastering-sequence and
  `AudioEditingTest` cases already use; the test puts that directory on the plug-in search path
  before the GUI scans (`tests/src/gui/PluginBrowserRowTest.cpp:196-197`), so the browser lists
  one real plug-in (`plugin-scan: 1 file(s), ..., 1 plugin(s)` in `test-red-1.log`);
- double-clicks that **visible** row (`:221-241`) and asserts the real instrument loaded, not a
  placeholder: exactly one instrument track, its instrument is not a `DummyInstrument`, its
  descriptor name is `tripleoscillator`, its display name and the track's name are
  `TripleOscillator`;
- captures the main window with the product's own `window.screenshot` before and after
  (`proof-1-browser-before-double-click.png`, `proof-2-browser-after-double-click.png`): the
  Instrument Plugins browser with the TripleOscillator row is in both, the new
  **TripleOscillator** track is in the second.

The product fix itself is unchanged from round 1 (commit `5a4280d`); round 2 changes the test and
the test registration only. `SFZ Player` is the finding's instrument and takes the identical path
(row -> `openInNewTrack()` -> `InstrumentLoaderThread` -> `desc->name`), but its module needs the
vendored sfizz built, so the regression uses the build's own `tripleoscillator` module - a real
instrument the browser really lists.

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
(`TrackContainerView::dropEvent`, `src/gui/editors/TrackContainerView.cpp:597-604`) receives what
it did before. Nothing new runs on the audio thread, no command was added, no undo step changed:
the diff is mouse-event handling in one GUI widget.

## Regression test

`tests/src/gui/PluginBrowserRowTest.cpp` (new in round 1, real-browser drive in round 2; registered
in `tests/CMakeLists.txt`, `tests/all-sources.txt`, `tests/fork-sources.txt`). Every case drives
the row the main window's browser shows; the events are the order the platform delivers a double
click in: press, release, double-click, release.

| Case | What it proves |
|---|---|
| `aDoubleClickLoadsTheInstrumentOnANewTrack` | the reported defect: a double click on the browser's TripleOscillator row puts **that instrument** on a new track (one instrument track, not a `DummyInstrument`, descriptor `tripleoscillator`, track named `TripleOscillator`) |
| `aSingleClickLoadsNothing` | a click is not an activation (0 tracks) |
| `aPressAndMovePastTheDragDistanceLoadsNothing` | a press-and-move stays a drag, never a load (0 tracks) |
| `aSecondDoubleClickLoadsASecondTrack` | the row keeps working: the second double click loads the second track (2 tracks) |
| `theTreesActivationOfTheRowStillLoadsOnANewTrack` | the other path into the same load: the tree's current row activated with Enter (`itemActivated`) still loads the instrument (1 track named `TripleOscillator`) |

No wall-clock bound, sleep or wait on a timer appears anywhere in the oracle. The loader thread
the row starts is joined with `QThread::wait()` (deterministic, no timeout) before the row is
destroyed; `settle()` only drains posted events (`sendPostedEvents` + `processEvents`) so the new
track's view is laid out before the proof capture.

## Commands and exit codes (logs in the run's log folder)

`W=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1202-session-c-sfz-player-instrument-b01-4a2f1a27cf19`,
`L=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1202-session-c-sfz-player-instrument-b01-4a2f1a27cf19.r2/logs`.

| Step | Command | EXIT |
|---|---|---|
| build (module + test) | `cmake --build build --target PluginBrowserRowTest -j4` - `build-green-1.log`, `build-green-2.log`, `build-green-3.log` | 0 |
| GREEN run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-green-3.log` | 0 |
| 4b patch | `git diff HEAD~2 HEAD -- src/gui/PluginBrowser.cpp include/PluginBrowser.h > $L/fix.patch` - `step4b-reverse.log` | 0 (110 lines) |
| 4b revert | `git apply -R $L/fix.patch` - `step4b-reverse.log` | 0 |
| 4b RED build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-red-1.log` | 0 |
| 4b RED run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-red-1.log` | 8 (`aDoubleClickLoadsTheInstrumentOnANewTrack` and `aSecondDoubleClickLoadsASecondTrack`: Actual 0, Expected 1; `initTestCase` passes with `plugin-scan: ... 1 plugin(s)`) |
| 4b restore | `git apply $L/fix.patch` - `step4b-restore.log` | 0 |
| 4b GREEN build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-green-4.log` | 0 |
| 4b GREEN run | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-green-4.log` | 0 |
| GREEN per case | `cd build/tests && ./PluginBrowserRowTest` - `test-green-4-detail.log` | 0 (7 passed, 0 failed) |
| family | `cd build/tests && ctest -R '^(PluginBrowserRowTest\|BrowserDragUrlTest\|FileBrowserPreviewTeardownTest)$' --output-on-failure` - `test-family-1.log` | 0 (3/3 passed) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py $W` - `gates-1.log` | 0 (all eight rows PASS; `RESULT: PASS`) |
| GUI proof | `cd build/tests && ZENE_GUI_PROOF_DIR=$L/gui-proof ./PluginBrowserRowTest` - `gui-harness-1.log` | 0 |

Rerun at the tree committed as `e67c969259` - the commit that holds the product fix and this test;
the report and the proof manifest are committed on top of it, with no product change after - so the
evidence is anchored to what the branch holds rather than to the working tree:

| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build --target zene PluginBrowserRowTest -j4` - `build-green-5.log` | 0 |
| focused test | `cd build/tests && ctest -R '^PluginBrowserRowTest$' --output-on-failure` - `test-green-5.log` | 0 (1/1 passed, 2.88 s) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py $W` - `gates-2.log` | 0 (eight rows PASS, `RESULT: PASS`) |
| GUI proof rerun | `cd build/tests && ZENE_GUI_PROOF_DIR=$L/gui-proof-2 ./PluginBrowserRowTest` - `gui-harness-2.log` | 0 (7 passed, 0 failed) |

The rerun's two captures have the same sha256 as the first run's
(`0876180537c4...`, `15b6025ae2af...`), so the proof is reproducible, not a lucky frame; the
manifest points at `gui-proof-2/`.

The first GREEN attempt of round 2 (`test-green-1.log`, EXIT 8) is kept in the folder: it failed
because the plug-in search path did not reach `build/plugins` yet, which is the reason the CMake
definition and the `QDir` search path exist. `test-green-2.log` (EXIT 8) failed on the Enter case
driving `itemActivated` through `QMetaObject::invokeMethod` (an unregistered `QTreeWidgetItem*`
metatype); that case now presses Enter on the tree, the real path. Both are recorded rather than
overwritten.

The family run covers the two sibling browser tests that are built in this worktree's tree.
`BrowserSearchRowsTest`, `BrowserTagMenuTest`, `BrowserProjectMediaTest`, `BrowserTempoKeyGuiTest`,
`FileSearchJobTest`, `TrackRouteDropTest` and `FileBrowserPreviewTeardownTest` have CMake targets
here but no built executable, so `ctest` reports them `Not Run` (round 1's `test-family-1.log`,
EXIT 8) - building all of them was out of scope. The two that are built (`BrowserDragUrlTest`,
`FileBrowserPreviewTeardownTest`) pass with the fix.

## GUI proof (the changed entry point in use)

The screenshots are the product's own `window.screenshot`, invoked by the test through the control
registry after it drove the row; `ZENE_GUI_PROOF_DIR` is what enables the capture, so a plain
`ctest` run writes nothing.

| File | sha256 | What it shows |
|---|---|---|
| `gui-proof/proof-1-browser-before-double-click.png` | `0876180537c46c15a05551a88e71f302dda53cf9a4fc699f8fc1cc0d38c2a125` | the main window with the real Browser panel: Instrument Plugins, root "Zene Studio", the **TripleOscillator** row ("Instrument - Built-in"), and an empty arranger |
| `gui-proof/proof-2-browser-after-double-click.png` | `15b6025ae2af3b6ea92a61ae9edec57f1884c2ecfe07cd0f8bd36e3a9335dce4` | the same window after the test double-clicked that row: a new **TripleOscillator** instrument track in the arranger, the row unchanged |

Both frames are the whole main window, so the driven row and the resulting state are in one
picture each; the before/after pair is the finding's "no visible track" against "a track appears".

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Proven with the final test file: `git apply -R` EXIT 0 (`step4b-reverse.log`), RED build EXIT 0
  (`build-red-1.log`), RED run EXIT 8 (`test-red-1.log`: `Actual (instrumentTracks()): 0`,
  `Expected (1): 1` in `aDoubleClickLoadsTheInstrumentOnANewTrack` and
  `aSecondDoubleClickLoadsASecondTrack`, while `initTestCase` passes with the real plug-in
  scanned); restore `git apply` EXIT 0 (`step4b-restore.log`), GREEN build EXIT 0
  (`build-green-4.log`), GREEN run EXIT 0 (`test-green-4.log`), per-case EXIT 0
  (`test-green-4-detail.log`, 7 passed).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The oracle is the song's
  instrument-track count and the loaded instrument's identity right after a fixed sequence of mouse
  events. The only wait is `QThread::wait()` on the loader the row starts (no timeout);
  `settle()` drains posted events instead of sleeping; the plug-in set is fixed by a compile
  definition and a `QDir` search path, and the harness home is a `QTemporaryDir`, so the scan sees
  exactly `build/plugins`. No `QTest::qWait`, `QTRY_*`, timer or elapsed-time assertion appears.
- **The GUI test drives the visible control.** It finds the row inside the main window's own
  `PluginBrowser` (`BrowserPanel`'s source), asserts it is visible, scrolls it into view, sends the
  press/release/double-click/release to that widget, and the Enter case presses Return on the tree;
  no handler is called directly and the assertions read the song, not the widget's own state.
- **The fix is at the cause and complete: every caller and sibling checked.** The cause is the
  drag started on the press; it now starts on the move, and the activation the tree cannot deliver
  to an item widget is handled by the row itself. The other entries into the same load are
  unchanged and consistent: `itemActivated` -> `openInNewTrack()`
  (`src/gui/PluginBrowser.cpp:137-139`), the row menu's "Send to new instrument track" ->
  `openInNewInstrumentTrack()` (`src/gui/PluginBrowser.cpp:474-484`), and the same function the new
  double-click calls. The sibling rows that start drags were checked: `FileBrowserTreeWidget`
  already defers its drag to `mouseMoveEvent` (`src/gui/FileBrowser.cpp:929-931`), which is the
  pattern copied here; `PluginDescWidget` is the only user of the widget class and has no other
  press path.
- **No collateral damage.** Old projects and saved data are untouched: no model, serialisation,
  command, or file-format code changed. No limit or check was added. The drag payload
  (`"instrument"`, `desc->name`), the DnD key set on the press, and the drop side are the same, so
  dragging onto the arranger, a track, or the song editor behaves as before (`BrowserDragUrlTest`
  still passes, `test-family-1.log` EXIT 0). Event propagation is unchanged: the new release
  handler calls the base implementation exactly as the inherited one did.
- **Undo and realtime.** No undo step is added or removed (the load is the same
  `Track::create`-based action it was), no control command was added, and nothing new runs on the
  audio thread - the diff is `QMouseEvent` handling in one GUI widget plus two members.
- **No ALREADY-FIXED/FALSE-POSITIVE claim to support**: the verdict is FIXED; the pre-fix code
  above is the evidence the defect existed on this branch.
- **Registration.** `tests/CMakeLists.txt` (target, `QT_QPA_PLATFORM=offscreen` property, the
  `tripleoscillator` dependency with `LMMS_TEST_PLUGIN_DIR`), `tests/all-sources.txt` and
  `tests/fork-sources.txt` name the new test; `tests/upstream-modifications.txt` records this
  change against the two inherited files (`include/PluginBrowser.h`, `src/gui/PluginBrowser.cpp`)
  in their existing ledger entries.

## Other findings (not changed here)

- `src/gui/BrowserSearchView.cpp:324-338` starts its `StringPairDrag` from `itemPressed` (through
  `pressRow()`), the same press-starts-a-drag shape this fix removes from the instrument browser.
  A double click on a search result is therefore swallowed there too. A different widget, outside
  this cluster's scope.
- The regression needs an instrument module: `tests/CMakeLists.txt` brings `tripleoscillator` up
  with the test, and a build configured without that plug-in cannot run the case (the test fails
  with "the instrument browser lists no TripleOscillator row: the tripleoscillator module is
  missing" rather than passing silently). The finding's own SFZ Player module is not built here
  because it needs the vendored sfizz; it takes the identical row -> `openInNewTrack()` ->
  `InstrumentLoaderThread` path.
- `BrowserTempoKeyGuiTest`, `BrowserTagMenuTest`, `BrowserProjectMediaTest`, `BrowserSearchRowsTest`,
  `FileSearchJobTest` and `TrackRouteDropTest` have registered CMake targets but no built
  executable in this tree; `ctest` reports them `Not Run`.
