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

1. `src/gui/DrumRackPanel.cpp:92-109` (round 1 form; superseded by the Round 2 section below,
   which removes the QShortcut route entirely) - the panel now carries its own Undo/Redo shortcuts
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

## Round 2 (reviewer send-back): the panel shortcut was ambiguous with MainWindow's, and Qt-6-only

The reviewer was right on both points, and both are now fixed at the cause:

1. **[not-fixed] Ambiguity in a real main-window session.** Round 1's panel `QShortcut`
   (WindowShortcut, Ctrl+Z) competed with MainWindow's installed application-wide Undo action
   (`Qt::ApplicationShortcut`, `src/gui/MainWindow.cpp:437-451`): Qt declares the pair
   ambiguous and fires neither. Round 1's test never installed its stand-in action
   (`mainWindow.addAction(...)` was missing), so it could not see this. Reproduced exactly
   before the round-2 fix: `QAction::event: Ambiguous shortcut overload: Ctrl+Z`,
   `pads().size() 2` vs expected 1 (`r2/logs/test-1-red.log:95-99`, ctest EXIT=8).
   **Resolution:** the panel no longer owns any `QShortcut` at all. Undo/Redo are taken in
   `DrumRackPanel::keyPressEvent` (`src/gui/DrumRackPanel.cpp`, helpers `isUndoKey` /
   `isRedoKey` / `hasPrimaryModifier`): a key the focused control does not take (button,
   label, the panel itself) arrives at the panel and is taken once - there is no second
   shortcut claimant, so nothing can be ambiguous and nothing double-fires, with or without
   a main window present. A key a text field takes stays with the text field (asserted).
2. **[ci-compile] Qt-6-only API.** Round 1 bound Redo with `QShortcut::setKeys`, absent in
   Qt 5.15. The round-2 code uses no `QShortcut` and no Qt-6-only API: `keyPressEvent`
   override, `QKeyEvent::key()`/`modifiers()`, `Qt::Key_Z/Y/ControlModifier` - all Qt 5.15-safe.
3. **After-close focus handoff demonstrated.** The main-window test now also presses Ctrl+Y in
   the panel (redo, exactly one step) and, after closing the panel, Ctrl+Z on the main window
   itself, which undoes through the installed application-wide action
   (`ctrlZInThePanelUndoesExactlyOnceWithAMainWindowPresent`, final section). The action is
   installed with `mainWindow.addAction(mainUndo/mainRedo)` as MainWindow installs its own.

Round-2 RED/GREEN (LOG2 = `.../gui-1211-session-create-a-drum-rack-folder-and-ad-3aa183147ae4.r2/logs`):

| Step | Command | EXIT |
| --- | --- | --- |
| RED build (installed-action test, round-1 product code) | `cmake --build build --target DrumRackPanelTest -j 4 > LOG2/build-1-red.log 2>&1` | 0 |
| RED run | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG2/test-1-red.log 2>&1` | 8 (`Ambiguous shortcut overload: Ctrl+Z`, pads 2 vs 1) |
| GREEN build | `cmake --build build --target DrumRackPanelTest zene -j 4 > LOG2/build-8-proof2-green.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG2/test-9-proof2-green.log 2>&1` | 0 |
| GUI harness + screenshot | `ZENE_DRUMRACK_SHOT=LOG2/drumrack-ctrlz-after-undo.png ./DrumRackPanelTest ctrlZInThePanelRemovesTheLastPadAdded > LOG2/test-3-gui-shot.log 2>&1` | 0 |
| Family (final binary) | `ctest -R '^(DrumRackPanelTest\|DrumRackPadsTest\|PanelShortcutsTest)$' > LOG2/test-10-family-final.log 2>&1` | 0 |
| 4b: save round-2 product patch | `git diff -- src/gui/DrumRackPanel.cpp include/DrumRackPanel.h > LOG2/fix.patch && git apply -R LOG2/fix.patch` | 0 |
| 4b: rebuild reverted | `cmake --build build --target DrumRackPanelTest -j 4 > LOG2/build-7-proof2-red.log 2>&1` | 0 |
| **4b: RED again** | `ctest -R '^DrumRackPanelTest$' > LOG2/test-8-proof2-red.log 2>&1` | **8** (ambiguous again; the no-main-window case still passes, the installed-action case fails) |
| 4b: restore + rebuild | `git apply LOG2/fix.patch` (0); `cmake --build build --target DrumRackPanelTest zene -j 4 > LOG2/build-8-proof2-green.log 2>&1` (0) | 0 |
| **4b: GREEN again** | `ctest -R '^DrumRackPanelTest$' > LOG2/test-9-proof2-green.log 2>&1` | **0** |
| Gates (first: complexity FAIL `DrumRackPanel::keyPressEvent CCN 15`, `LOG2/gates-1.log`; split into helpers, re-ran) | `python3 .../qwen/feature_check.py <worktree> > LOG2/gates-2.log 2>&1` | 0 - 8/8 PASS |

Screenshot (round 2): `LOG2/drumrack-ctrlz-after-undo.png`, sha256
`df02b57567f3390bb9855d00078142b5ace0257ce7e5c24134b3164a2bf8767d` (same bytes as round 1 -
the rendered panel state is identical; I re-opened it: one pad bassdrum01/36, "Undo: done").
Captured with the final binary via the same driver as round 1 (`LOG2/test-3-gui-shot.log`, EXIT=0).

Round-2 self-check: (1) fails-without/passes-with - table above, both directions on the final
patch. (2) deterministic - unchanged from round 1, no sleeps/timers. (3) complete - the
competing routes are resolved by removing the panel shortcut entirely (one claimant per key
in every session shape: panel widget handling in the panel, application action on the main
window), and the sibling `showLayerRack` was re-checked (already parented; left unchanged as
outside this finding). (4) no collateral damage - no command/format change; family passes;
Qt 5.15 surface is `QWidget::keyPressEvent` + `QKeyEvent` only. (5) not ALREADY-FIXED.
(6) unverified: no Qt 5.15 toolchain on this box to compile against - the API used is
checked against the Qt 5/6 common surface by construction (no `setKeys`, no
`QKeySequence::setKeys`, no Qt-6-only calls remain in the diff); no TSan on this box.

## Round 3 (reviewer send-back + diagnostic checkpoint): fix window activation, not key routing

**Round 3 supersedes the key-routing fix of rounds 1 and 2** (the `QShortcut`, then the
`keyPressEvent` Undo/Redo with `hasPrimaryModifier` / `isUndoKey` / `isRedoKey`). Both competed
with MainWindow's application-wide Undo/Redo (`Qt::ApplicationShortcut`,
`src/gui/MainWindow.cpp:437-451`); a second claimant on the same key is what made Ctrl+Z
ambiguous. The real defect is activation: Qt answers an `ApplicationShortcut` action only while
some window of the application is active (an action's shortcut context matcher returns false with
no active window), and the pad panel left none active in two places:

1. After the sample question. `DrumRackPanel::chooseSample` returned from the file dialog with
   the activation on another window or on none, so the next Ctrl+Z reached no action.
2. After the panel closed. It was a top-level window with nothing to give the activation to.

### The fix (at the cause)

- `src/gui/DrumRackPanel.cpp` `chooseSample`: after the dialog or the `sampleChooser` seam
  returns, chosen or cancelled, `activateLater(this)` raises and activates the panel.
- `src/gui/DrumRackPanel.cpp` `DrumRackPanel::closeEvent` (declared in
  `include/DrumRackPanel.h`): on an accepted close, `activateLater(parentWidget()->window())`
  hands the activation to the main window the panel is parented to (`TrackFolderMenu.cpp:113-116`
  parents it to `getGUI()->mainWindow()`).
- `activateLater` posts the raise/activate on the event loop (`QMetaObject::invokeMethod`
  with a functor and `Qt::QueuedConnection`, Qt 5.10+, so Qt 5.15 is fine). A direct call was
  measured to lose: the first green attempt (`logs/test-1-green.log`, 2 of 8 failing) activated
  on the spot and the window system's "no active window" for the dialog/closed window arrived
  after it (active window was the other widget, then `<null>`).
- Removed from the panel: `keyPressEvent`, `hasPrimaryModifier`, `isUndoKey`, `isRedoKey`, the
  `QKeyEvent` include. No `QShortcut`, no `setKeys`, nothing Qt-6-only remains. A socket-only
  session has no main window and so no keyboard user for the panel; no fallback is kept (the
  checkpoint allows one only if needed, and none is).
- Siblings: `showDrumRackPanel` has one caller; `LayerRackPanel` was not changed (other unit).

### Tests (`tests/src/gui/DrumRackPanelTest.cpp`)

The two earlier key-routing tests (`ctrlZInThePanelRemovesTheLastPadAdded`,
`ctrlZInThePanelUndoesExactlyOnceWithAMainWindowPresent`) are replaced, because they tested the
removed key handler and pre-activated the panel by hand. Replacements use a `HostedRack`
fixture: a `QMainWindow` carrying an `ApplicationShortcut` Undo action installed with
`addAction`, and the panel opened with `showDrumRackPanel(&host, folder)`. Nothing activates the
panel.

| Case | Test | Asserts |
| --- | --- | --- |
| dialog takes activation, cancelled then chosen | `padAddKeepsThePanelActiveSoCtrlZRemovesTheLastPad` | seam activates another top-level window (precondition asserted: it really is active); afterwards `activeWindow()==panel`; Ctrl+Z at the active window leaves 1 of 2 pads |
| panel closes | `closingThePanelHandsTheActivationToTheMainWindow` | after `close()`, `activeWindow()==host`; Ctrl+Z at it leaves 1 of 2 pads |

Deterministic: no sleeps or timers; `processEvents()` only delivers the window system's
activation events. Audio thread: untouched (GUI-thread widget code only).

### Commands and EXIT codes (LOG3 = `.../gui-1211-session-create-a-drum-rack-folder-and-ad-3aa183147ae4.r3/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| build, first attempt (direct activation) | `cmake --build build --target DrumRackPanelTest zene -j4 > LOG3/build-1-green.log 2>&1` | 0 |
| run | `cd build/tests && ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG3/test-1-green.log 2>&1` | 8 (2 failures: active window was another widget / null) |
| build, queued activation | `cmake --build build --target DrumRackPanelTest zene -j4 > LOG3/build-2-green.log 2>&1` | 0 |
| run | `ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG3/test-2-green.log 2>&1` | 0 |
| 4b: save and reverse product | `git diff -- src/gui/DrumRackPanel.cpp include/DrumRackPanel.h > LOG3/fix.patch && git apply -R LOG3/fix.patch` | 0 |
| 4b: rebuild reversed | `cmake --build build --target DrumRackPanelTest zene -j4 > LOG3/build-3-proof-red.log 2>&1` | 0 |
| **4b: RED** | `ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG3/test-3-proof-red.log 2>&1` | **8**: `padAdd...` `activeWindow()` is a `QWidget`, expected the panel (DrumRackPanelTest.cpp:507); `closingThe...` `activeWindow()` is null, expected the host (:541). The other 6 functions pass |
| 4b: restore | `git apply LOG3/fix.patch` | 0 |
| 4b: rebuild restored | `cmake --build build --target DrumRackPanelTest DrumRackPadsTest PanelShortcutsTest zene -j4 > LOG3/build-4-proof-green.log 2>&1` | 0 |
| **4b: GREEN** | `ctest -R '^DrumRackPanelTest$' --output-on-failure > LOG3/test-4-proof-green.log 2>&1` | **0** |
| family | `ctest -R '^(DrumRackPanelTest\|DrumRackPadsTest\|PanelShortcutsTest)$' --output-on-failure > LOG3/test-5-family.log 2>&1` | 0 (3/3 passed) |
| GUI harness + screenshot | `ZENE_DRUMRACK_SHOT=LOG3/drumrack-ctrlz-after-undo.png ./DrumRackPanelTest padAddKeepsThePanelActiveSoCtrlZRemovesTheLastPad > LOG3/test-6-gui-shot.log 2>&1` | 0 (3 passed, 0 skipped) |

Screenshot `LOG3/drumrack-ctrlz-after-undo.png`, sha256
`27c22b4350a0fde929d131855204a9e037b359030ed4cce21c9bd6136e8547d8`: I opened it. It shows the
panel after the sequence (dialog steals activation, panel is active again, Ctrl+Z at the active
window): one pad, bassdrum01 at key 36. Its status line reads "Add Pad: done" (stale, because
the Undo now runs through the main window's action, not through the panel's own `run`). The
capture used the test's `grab()` fallback (offscreen has no active window for `window.screenshot`
at that moment: `test-6-gui-shot.log`).

### Round 3 self-check

- **Both reviewer points.** Ambiguity: the panel no longer claims Ctrl+Z/Y at all, so the only
  claimant is the application-wide action, and the test installs that action with `addAction`.
  Qt 5.15: `QShortcut::setKeys` and the key handler are gone; the new API is
  `QMetaObject::invokeMethod(context, functor, Qt::QueuedConnection)` (Qt >= 5.10) and
  `QCloseEvent`.
- **After-close handoff** is now demonstrated by its own test, red without the fix (active
  window null).
- **Not independently verified:** no real window manager here (offscreen platform), so the
  activation semantics of a native file dialog on X11/Windows/macOS are by design, not observed.
  `TrackFolderMenu`'s `getGUI()->mainWindow()` parenting is not reachable from this test (no GUI
  object), so the test parents the panel itself. No Qt 5.15 toolchain here; no TSan.
- **Red/green:** red EXIT 8 with the product reversed, green EXIT 0 restored (table above).
  **Deterministic:** the seam is `DrumRackPanel::setSampleChooser` plus a host `QMainWindow`; no
  sleeps. **Complete:** one caller of `showDrumRackPanel`, both activation gaps (dialog, close)
  covered. **No collateral damage:** no command, schema, save format or project data touched; the
  panel's edit paths and the DrumRackPadsTest / PanelShortcutsTest family pass (`test-5-family.log`).
  Delegation: Haiku ran the five build/test/screenshot batches; I read each log's result lines.
