FIXED

# cluster new-p14-298: a scene looks stopped while its cell is still stopping

`new-p14-298: FIXED` — the finding is REAL and fixed at the cause in `src/gui/SessionGridCells.cpp`.

## The defect, with the code

- `src/gui/SessionGridCells.cpp:65-70` before this fix (`trackSceneState`) mapped a column's `stopping` phase to
  `SceneState::Empty`: `if (playingScene != scene) Empty; if (launching) Queued; return playing ? Playing : Empty;`.
- The engine really publishes `"stopping"` for that phase: `SlotPhase::StopPending` becomes the column's phase in
  `src/core/ControlCommandsSession.cpp:303-305` (`column.phase == SlotPhase::Playing ? "playing" : LaunchPending ?
  "launching" : "stopping"`), and `src/core/SessionSceneFollow.cpp:317-343` (`packColumn` / `publishColumns`) keeps
  the cell's own scene with it, so the grid really reads `playingScene == scene`, `phase == "stopping"`.
- With that reading, `sceneState` (`src/gui/SessionGridCells.cpp:109-125` before the fix) fell through to
  `filled ? SceneState::Stopped : SceneState::Empty`, so `sceneMark(Stopped)` painted the stopped mark ▷ while the
  cell painted ■ (`cellMark`, `src/gui/SessionGridCells.cpp:145-151`) and the slot was still active
  (`SessionScheduler::trackIsSessionActive` counts `StopPending` as active, `src/core/SessionScheduler.cpp:456-471`).
- The header contract already promised the reading: `include/SessionGridCells.h:54-56` says the phases are
  `"launching", "playing", "stopping" or empty`, and the same file's mark list (`:42`) lists `■ stopping`.

## The fix (three product files, no new file)

| File | Change |
| --- | --- |
| `include/SessionGridCells.h` | `SceneState::Stopping` added; the row rule in the class comment says "else stopping while any of its slots waits for its quantised stop"; `stateText`'s list and `sceneMark`'s comment say stopping. |
| `src/gui/SessionGridCells.cpp` | `stoppingMark()` (`"■ "`) is the one stop-square constant, shared by `sceneMark(Stopping)` and `cellMark("stopping", …)`; `trackSceneState` maps `"stopping"` to `SceneState::Stopping`; `sceneState` keeps the row precedence queued > playing > stopping > stopped > empty; `stateText(Stopping)` is "stopping". `rowHoldsClip` factors the "is the row filled" test out so `sceneState` stays at CCN 9 (it was 10). |
| `include/SessionGridView.h` | the sibling comment that lists a scene's marks now lists stopping too. |

Consistency check of the callers and siblings: both consumers of the enum were read - `SessionGridView::paintScenes`
(`src/gui/SessionGridView.cpp:446-470`) and `PerformView::paintScenes` (`src/gui/PerformView.cpp:344-366`) - and both go
through `sceneState` / `sceneMark` / `stateText`, so both get the stopping reading; nothing serialises `SceneState`
(no project file, setting or command carries it), so no saved data changes; `PerformView`'s "Playing:" summary only
lists `Playing` and is untouched; `SessionGridCells.cpp`'s `cellMark` now returns the same constant through
`stoppingMark()`, so the cell and its row cannot drift; `stateText`'s switch handles the new enumerator (a `-Wswitch`
would otherwise fire). No control command, undo step or audiothread path is touched: the change is GUI paint code on
the UI thread, and the strings are built there, as the header already states ("UI thread only").

## RED - the regression test first (log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-298.r1/logs`)

Tests added to the existing file for the area, `tests/src/gui/SessionGridViewTest.cpp`:
`aSceneWhoseCellIsStoppingIsNotStopped` (pure `sceneState`/`sceneMark`/`stateText`, priority and bounds) and
`aSceneButtonSaysStoppingWhileItsCellWaitsToStop` (the real engine: a toggle cell launched at once, then pressed again
with an eight-bar quantisation, so the stop is pending and the column is genuinely `stopping`).

| Step | Command | Result |
| --- | --- | --- |
| build the test | `cmake --build build --target SessionGridViewTest -j4 > logs/07-build-red3.log 2>&1` | EXIT=0 |
| run it, before the fix | `cd build/tests && ctest -R '^SessionGridViewTest$' --output-on-failure > logs/08-test-red3.log 2>&1` | **EXIT=8**, `Totals: 16 passed, 2 failed` |
| the two failures | `08-test-red3.log` | `aSceneWhoseCellIsStoppingIsNotStopped() 'sessiongrid::stateText(row) == QStringLiteral("stopping")' returned FALSE. (stopped)` and `aSceneButtonSaysStoppingWhileItsCellWaitsToStop() 'view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("stopping"))' returned FALSE. (Launch Scene 1, stopped)` |

`logs/02-test-red.log` (EXIT=8) and `logs/04`, `logs/05` are the first version of the driver; they are superseded by
07/08 above (the first version asked for a quantised `session.stop_slot`, and the engine uses the *press's*
quantisation for a stop, `src/core/SessionScheduler.cpp:365-370`, so it stopped at once and the column never showed
`stopping`). The final test drives the pending stop through the cell's own second press.

## GREEN - the fix in, rebuilt, test and family

| Step | Command | Result |
| --- | --- | --- |
| build `zene` and the launcher tests | `cmake --build build --target zene SessionGridViewTest SessionGridRecordTest SessionSubSceneGridTest SessionCellPlaybackMenuTest -j4 > logs/09-build-green.log 2>&1` | EXIT=0 |
| the family | `cd build/tests && ctest -R '^(SessionGridViewTest\|SessionGridRecordTest\|SessionSubSceneGridTest\|SessionCellPlaybackMenuTest)$' --output-on-failure > logs/10-test-green-family.log 2>&1` | **EXIT=0**, `100% tests passed out of 4` |
| the two new cases | `cd build/tests && QT_QPA_PLATFORM=offscreen ./SessionGridViewTest aSceneWhoseCellIsStoppingIsNotStopped aSceneButtonSaysStoppingWhileItsCellWaitsToStop > logs/11-green-cases.log 2>&1` | EXIT=0, `Totals: 4 passed, 0 failed` |

## 4b - the test catches the bug (product change reverted, then put back)

| Step | Command | Result |
| --- | --- | --- |
| the patch | `git diff -- src/gui/SessionGridCells.cpp include/SessionGridCells.h include/SessionGridView.h > logs/fix.patch` | EXIT=0 |
| revert | `git apply -R logs/fix.patch` | EXIT=0 (`git status --short`: only the test file modified) |
| rebuild | `cmake --build build --target SessionGridViewTest -j4 > logs/13-build-reverted.log 2>&1` | EXIT=0 |
| run | `cd build/tests && ./SessionGridViewTest aSceneWhoseCellIsStoppingIsNotStopped aSceneButtonSaysStoppingWhileItsCellWaitsToStop > logs/14-test-reverted.log 2>&1` | **EXIT=2**, `Totals: 2 passed, 2 failed` (`(Launch Scene 1, stopped)`) |
| re-apply | `git apply logs/fix.patch` | EXIT=0 |
| rebuild | `cmake --build build --target SessionGridViewTest -j4 > logs/16-build-reapplied.log 2>&1` | EXIT=0 |
| run again | `cd build/tests && ./SessionGridViewTest aSceneWhoseCellIsStoppingIsNotStopped aSceneButtonSaysStoppingWhileItsCellWaitsToStop > logs/17-test-reapplied.log 2>&1` | **EXIT=0**, `Totals: 4 passed, 0 failed` |

Exit codes as printed by those commands: `logs/12-step4b.log` (`git-diff EXIT=0`, `git-apply-R EXIT=0`,
`build-reverted EXIT=0`, `test-reverted EXIT=2`) and `logs/15-step4b-reapply.log` (`git-apply EXIT=0`,
`build-reapplied EXIT=0`, `test-reapplied EXIT=0`).

## GUI proof of the changed entry point

The scene button is a `QToolButton` with no control-socket route to press it, so the widget level is driven in the Qt
test above (`QTest`-free: the button's rendering is the changed behaviour, and the test reads the real widget's
`text()` and `accessibleName()`); the state that drives it is the engine's own. The rendered proof comes from the
real binary through `window.screenshot`:

- `cmake --build build --target zene -j4 > logs/18-build-zene-green.log 2>&1` → EXIT=0.
- driver: `cd tests && QT_QPA_PLATFORM=offscreen python3 <logs>/gui-stopping-scene.py ../build/zene <logs>/gui >
  logs/19-gui-harness.log 2>&1` → EXIT=0, `PASS: launcher stopping-state driver (every check held)`; it shows the
  Clip Launcher panel (`window.toggle {editor: launcher}`), fills a cell, presses it in toggle mode at once, presses
  it again with an eight-bar quantisation, checks through `session.get_state` that the column is `stopping` when the
  window is rendered, and renders it with `window.screenshot`.
- image: `logs/gui/launcher-scene-stopping.png`, 1600 x 1000, sha256
  `4a43fbcd30a7b3f177b9826b1296e34b0f7b7b304a5b14c442a9620a8c1461f2` (`logs/20-gui-sha256.txt`). The Clip Launcher
  now reads `■ Intro` on the scene row beside `■ kick` on its cell. The same driver run against the binary from before
  the fix rendered `▷ Intro` in that path (`logs/03-probe-gui.log`, the first pass); the fixed render replaced it, so
  only the fixed image is in the log folder.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/21-feature-check.log 2>&1`
→ **EXIT=0**, `RESULT: PASS`, every row PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures`, `complexity` "no new item in your files", `file-length` "no new item
in your files").

Registration: no product file was added, and the two files I changed are already registered (`src/gui/SessionGridCells.cpp`
and `include/SessionGridCells.h` are in `tests/fork-sources.txt`; the header's sibling `include/SessionGridView.h` likewise),
so no list file changes; the test file already exists in `tests/CMakeLists.txt`.

## Test matrix

| Path | Case | Covered by |
| --- | --- | --- |
| normal | a filled row whose only cell waits for its quantised stop | `aSceneWhoseCellIsStoppingIsNotStopped`, `aSceneButtonSaysStoppingWhileItsCellWaitsToStop` |
| the reported failure | the row must not read "stopped" or paint ▷ while the cell paints ■ | both (RED evidence above) |
| precedence | queued over playing over stopping over stopped over empty | `aSceneWhoseCellIsStoppingIsNotStopped` |
| exhaustion / bounds | scene off the grid; a phase list shorter than the columns | `aSceneWhoseCellIsStoppingIsNotStopped` |
| reconfiguration | after `session.stop_all` the fired stop leaves the row stopped | `aSceneButtonSaysStoppingWhileItsCellWaitsToStop` |
| audio thread | the change is GUI paint only; no audio-path file is touched, no allocation, lock or log is added there | `git diff --stat` of this commit |
| platforms | a scoped enum plus the Qt Widgets calls already in the file; no Qt-6-only API | build of `zene` and the tests above |

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it (exit codes). Answered: `logs/fix.patch`
  reverted → `logs/14-test-reverted.log` **EXIT=2** (`Totals: 2 passed, 2 failed`, `(Launch Scene 1, stopped)`);
  re-applied → `logs/17-test-reapplied.log` **EXIT=0** (`Totals: 4 passed, 0 failed`). The whole changed test file also
  fails without the fix: `logs/08-test-red3.log` **EXIT=8** (`Totals: 16 passed, 2 failed`) and passes with it:
  `logs/10-test-green-family.log` **EXIT=0**.
- The test is deterministic: no wall-clock timing, sleeps or races. Answered: both assertions are made on values, not
  on time. The pure case passes vectors in (`sceneState(0, 2, names, {0, -1}, {"stopping", ""})`) with no engine at all;
  the widget case reads the engine's published column phase and only *waits* for the published phase it names
  (`QTRY_COMPARE_WITH_TIMEOUT(columnPhase(0), "stopping", 5000)`), the same polling idiom the file already uses - the
  state it asserts is stable while the eight-bar stop is pending, and nothing sleeps for a duration or measures one.
  The `LaunchRestorer` waits (bounded, 2 s) only so cleanup finishes; no assertion depends on it.
- The fix is at the cause and complete: every caller and sibling of what I changed was checked and stays consistent.
  Answered: the list is in "The fix" above, with the file:line of each caller (`SessionGridView::paintScenes`,
  `PerformView::paintScenes`), the two mark helpers sharing one constant, the `stateText` switch, the `-Wswitch`
  consideration, and the two sibling comments updated (`include/SessionGridCells.h`, `include/SessionGridView.h`).
  No consumer compares `SceneState` for ordering, so inserting the enumerator breaks none.
- No collateral damage: old projects and saved data load as before, and no limit or check was added. Answered:
  `SceneState` and its marks are computed for the screen and are not serialised (a search for `SceneState` finds only
  `include/`, `src/gui/` and the test), so a saved `.mmp` is read exactly as before; the bounds test asserts the old
  readings for a scene off the grid and for a phase list shorter than the column list; no limit was added, so no other
  caller can be rejected by it; the grid family (`SessionGridViewTest`, `SessionGridRecordTest`,
  `SessionSubSceneGridTest`, `SessionCellPlaybackMenuTest`) passes (EXIT=0 in `logs/10-test-green-family.log`).
- ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable, the verdict is FIXED; the REAL evidence is the file:line
  list at the top of this report.
- Realtime, undo, commands: no audio-thread code is touched (only `src/gui/SessionGridCells.cpp` and two headers), so
  nothing new allocates, frees, locks, waits or logs per period on the audio thread; no undo step is added because no
  command or edit path is touched; no control command is added, so the ControlCommandsSnapshot canary does not move.

## Other findings

- `session.stop_slot` stops with the *press's* quantisation, not the current global one
  (`src/core/SessionScheduler.cpp:365-370`: "The mode and quantisation of the *press* decide how the slot behaves").
  That is documented engine behaviour, not a defect; it is what made the first version of my driver see an immediate
  stop. Left alone.
- `window.screenshot`'s description promises `width`/`height` arguments (`src/gui/ControlCommandsShell.cpp:396`) but its
  schema accepts only `path` and `window` (`:400-402`); the reply reports the real image size. Documentation drift in an
  unrelated command - not fixed here.
