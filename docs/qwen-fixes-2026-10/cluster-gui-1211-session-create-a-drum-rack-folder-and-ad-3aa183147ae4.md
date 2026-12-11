FIXED

# Cluster gui-1211-session-create-a-drum-rack-folder-and-ad-3aa183147ae4: the drum-rack pad window does not reliably route Ctrl+Z

**Verdict: FIXED (REAL).** Luna's cause is correct. The Folder menu opened the pad panel as an
unparented top-level window (`src/gui/TrackFolderMenu.cpp:109` before the fix:
`showDrumRackPanel(nullptr, trackId)`) and the panel itself carried no undo route
(`src/gui/DrumRackPanel.cpp`, whole file: no `QShortcut`, no key handling - only the project
undo behind MainWindow's Edit > Undo action, `src/gui/MainWindow.cpp:437-451,1783-1794`).
Reproduced in the test harness before any product change: with the panel focused (its
Add Pad... button holding focus, as after the sweep's clicks), Ctrl+Z left both pads in place
(`logs/test-2-red.log`, then `logs/test-9-proof-red.log`: `Actual (pads().size()): 2, Expected: 1`).

## The fix (at the cause)

1. `src/gui/DrumRackPanel.cpp:92-109` - the panel now carries its own Undo/Redo shortcuts
   (the standard `QKeySequence::Undo`, and Redo bound to the standard key plus both
   `Ctrl+Shift+Z` and `Ctrl+Y`, deduplicated so the shortcut is never ambiguous with itself).
   Each runs the same `control.undo` / `control.redo` command MainWindow's actions declare,
   through the panel's existing `run(label, ...)` helper, so the outcome lands in the status
   line ("Undo: done") and the pad list redraws at once. This is one journal step each way -
   no new command, no new undo machinery.
2. `src/gui/TrackFolderMenu.cpp:110-117` - the panel is parented to the main window when one
   exists (`getGUI()->mainWindow()`, nullptr otherwise, e.g. socket-only sessions), instead of
   `nullptr`. Closing the panel now hands the keyboard back to the main window, so a Ctrl+Z
   pressed after closing it reaches MainWindow's undo action as it did before the panel opened.

Callers and siblings checked:

- `showDrumRackPanel` has exactly one caller (`src/gui/TrackFolderMenu.cpp:116`); the sibling
  `showLayerRack` (`src/gui/LayerRackPanel.cpp:270-277`, called from
  `src/gui/InstrumentCommandMenus.cpp:182` with a menu host) was already parented - the drum
  rack's `nullptr` was the anomaly, now matched. LayerRackPanel itself was not changed: this
  finding names the drum-rack panel, and adding its own shortcuts there is a separate unit.
- With a main window present, MainWindow's application-wide Undo action
  (`Qt::ApplicationShortcut`, `src/gui/MainWindow.cpp:450`) and the panel's window-scoped
  shortcut must not cancel out or double-fire: covered by
  `ctrlZInThePanelUndoesExactlyOnceWithAMainWindowPresent`, which stands up a `QMainWindow`
  with an application-scoped Ctrl+Z action mirroring MainWindow's and asserts exactly one
  pad step is undone (passes, `logs/test-10-proof-green.log`).
- Text fields keep their keys: with a pad's name field focused, Ctrl+Z undoes the typed text
  (verified empirically, `logs/test-5-probe.log`), and the trigger-key spin box likewise does
  not fire the project shortcut. This matches the codebase contract in
  `include/PanelShortcuts.h:107-109` ("A text-entry widget with the focus keeps its keys") and
  is asserted in the new test. The sweep's keys were pressed with the panel (Add Pad...) focused.
- No header change: the shortcuts are parented to the panel in its constructor and live as
  long as it does. No new files, so no `tests/fork-sources.txt` /
  `tests/upstream-modifications.txt` change (both changed product files already existed;
  feature_check's fork-sources and all-sources gates PASS).

## Test matrix

| Path | Case | Test |
| --- | --- | --- |
| normal | folder menu opens panel, Add Pad... adds snare (key 37), Ctrl+Z in panel removes it, Ctrl+Shift+Z restores it, second Ctrl+Z removes it again - one step each | `DrumRackPanelTest::ctrlZInThePanelRemovesTheLastPadAdded` |
| main window present | application-scoped main-window Undo plus the panel route undo exactly once, not zero (ambiguous) and not twice | `ctrlZInThePanelUndoesExactlyOnceWithAMainWindowPresent` |
| failure / exhaustion | Ctrl+Z with a text field focused undoes the text, pads and key unchanged; key box likewise leaves pads/key unchanged | same first test (final section) |
| reconfiguration | panel opened through the real Folder > Drum Rack Pads... menu each time; undo/redo move the journal both ways and the panel redraws from `track.drum_rack_get_state` | both tests |
| audio thread | none: GUI-thread shortcut handling only, no render/process code touched, nothing allocated per period | n/a |
| platforms | `QShortcut`/`QKeySequence` Qt 5.15- and 6-safe; Redo bound to both spellings because the standard key differs by platform (measured here: `QKeySequence::Redo` is `Ctrl+Y`, `logs/test-4-diag.log:72`) | n/a |

Deterministic: no sleeps, timers or wall clock - `QTest::keyClick` on the real button/fields,
synchronous journal state read back through `track.drum_rack_get_state`, `QVERIFY` on focus
after `activateWindow()`.

## Commands and EXIT codes (copied from the logs)

LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1211-session-create-a-drum-rack-folder-and-ad-3aa183147ae4.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (test only) | `cmake --build build --target DrumRackPanelTest -j 4 > LOG/build-2-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG/test-2-red.log 2>&1` | 8 (`pads().size(): 2` vs expected 1 after Ctrl+Z in the panel) |
| GREEN build | `cmake --build build --target DrumRackPanelTest zene -j 4 > LOG/build-6-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG/test-6-green.log 2>&1` | 0 |
| GUI harness + screenshot | `cd build/tests && ZENE_DRUMRACK_SHOT=LOG/drumrack-ctrlz-after-undo.png ./DrumRackPanelTest ctrlZInThePanelRemovesTheLastPadAdded > LOG/test-7-gui-shot.log 2>&1` | 0 |
| Family build | `cmake --build build --target DrumRackPadsTest PanelShortcutsTest -j 4 > LOG/build-7-family.log 2>&1` | 0 |
| Family run | `cd build/tests && ctest -R '^(DrumRackPanelTest\|DrumRackPadsTest\|PanelShortcutsTest)$' --output-on-failure > LOG/test-8-family.log 2>&1` | 0 |
| 4b: save product patch | `git diff -- src/gui/DrumRackPanel.cpp src/gui/TrackFolderMenu.cpp > LOG/fix.patch` | 0 |
| 4b: reverse | `git apply -R LOG/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target DrumRackPanelTest -j 4 > LOG/build-8-proof-red.log 2>&1` | 0 |
| **4b: RED again** | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG/test-9-proof-red.log 2>&1` | **8** (`Actual (pads().size()): 2, Expected (1): 1` at DrumRackPanelTest.cpp:473) |
| 4b: restore | `git apply LOG/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target DrumRackPanelTest zene -j 4 > LOG/build-9-proof-green.log 2>&1` | 0 |
| **4b: GREEN again** | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG/test-10-proof-green.log 2>&1` | **0** (8 passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1` (unpiped) | 0 - 8/8 PASS, `RESULT: PASS` |

### GUI harness and screenshot

Driven through the changed entry points themselves, not a control command: the test builds the
Folder menu with `addTrackFolderMenu`, triggers "Drum Rack Pads...", clicks the panel's real
Add Pad... button (sample chooser answered by the test seam), focuses that button and presses
Ctrl+Z with `QTest::keyClick`. The screenshot is taken by the test's existing
`saveShotIfAsked` helper immediately after that Ctrl+Z: it first tries the control socket's
`window.screenshot window=active` and, on this offscreen platform with no active window, falls
back to the panel's own `grab()` (`logs/test-7-gui-shot.log:80` records the grab path).

`LOG/drumrack-ctrlz-after-undo.png`, sha256
`df02b57567f3390bb9855d00078142b5ace0257ce7e5c24134b3164a2bf8767d` - I opened the image: it shows
the panel with the single remaining pad (bassdrum01, trigger key 36), the Add Pad... button,
and the status line "Undo: done" - i.e. the state Ctrl+Z in the panel now produces (the snare
pad at key 37 is gone). Driver command: `ZENE_DRUMRACK_SHOT=<path> ./DrumRackPanelTest
ctrlZInThePanelRemovesTheLastPadAdded` from `build/tests`, EXIT=0 (`logs/test-7-gui-shot.log`).

## Self-check

1. **Fails without the fix, passes with it.** Step 4b above: product patch reversed, rebuild
   EXIT=0, ctest EXIT=8 (`pads().size(): 2`, expected 1); restored, rebuild EXIT=0, ctest
   EXIT=0. The pre-fix run against untouched product code also fails the same way
   (`logs/test-2-red.log`, EXIT=8).
2. **Deterministic.** No wall-clock timing, sleeps or races: `QTest::mouseClick` /
   `keyClick` on the real widgets, `activateWindow()` + `setFocus` before the key, journal
   state read back synchronously. The panel's 500 ms refresh timer is never relied on -
   each step calls `panel->refresh()` explicitly.
3. **Complete, at the cause.** The cause was the panel's missing undo route and unparented
   window; both halves are fixed where they live (`DrumRackPanel.cpp` shortcuts,
   `TrackFolderMenu.cpp` parenting). The only caller of `showDrumRackPanel` and the sibling
   `showLayerRack` parenting were checked (above). Redo got the same route because
   MainWindow offers Undo and Redo as a pair; the platform spelling difference was measured
   (`logs/test-4-diag.log:72`) and both spellings bound.
4. **No collateral damage.** No command, schema, save format or project data changed
   (`git diff --stat`: DrumRackPanel.cpp +20, TrackFolderMenu.cpp +10/-1, test +122). Undo
   stays one honest journal step (`control.undo`); no control command added, so no
   ControlCommandsSnapshot change. Old projects load exactly as before. The three-test family
   passes (`logs/test-8-family.log`).
5. **Not claimed:** ALREADY-FIXED / FALSE-POSITIVE. The pre-existing
   `ctrlZTakesBackThePadEffectsOneAtATime` test calls `ProjectJournal::undo()` directly and
   never pressed a key in the panel, which is why the defect survived it.
6. **Unverified:** no TSan on this box (per brief). The change is GUI-thread only and holds
   no new shared state. The after-close leg is covered by construction (parenting to the
   main window) and by the main-window-present test; no window manager exists in the
   offscreen harness to observe focus handoff directly.

## Other findings (not fixed here)

- `src/gui/LayerRackPanel.cpp` has the same shape (own top-level window, no local undo keys)
  though it is already parented via its menu host. If a sweep shows the same symptom there,
  it wants the same two shortcuts; left alone here as outside this finding.
- With a pad's name or trigger-key field focused, Ctrl+Z keeps its text-entry meaning
  (codebase contract, `include/PanelShortcuts.h:107-109`), so the project undo needs focus
  elsewhere in the panel. Noted for the sweep's benefit; not changed.
