FALSE-POSITIVE

# Cluster gui-1201-session-apply-a-note-transform-from-the--e7d694fc07a6: "Ctrl+Z leaves randomized note velocities in place"

## Verdict: FALSE-POSITIVE (not reproducible in the product; the sweep's Ctrl+Z most likely never reached the app)

No product file changed. The keyboard-to-journal path that Luna asked to have traced works in the sweep's own layout,
and the sweep's after-state is the one a missing undo would leave, not a failed restore.

## Code evidence (file:line, this worktree)

- Ctrl+Z is the application-wide shortcut of Edit > Undo: `src/gui/MainWindow.cpp:400-401`
  (`addAction(..., QKeySequence::Undo, &MainWindow::undo)`), `:407` (`setData("control.undo")`), `:409`
  (`setShortcutContext(Qt::ApplicationShortcut)`). `MainWindow::undo` (`:1721-1724`) calls
  `Engine::projectJournal()->undo()`.
- The transform is one journal step: `src/gui/NoteTransformActions.cpp:88` invokes `note.randomize` through the
  registry; its reversal is the MidiClip checkpoint (`src/core/ControlReversibilityTableNoteScale.cpp:85-95`).
- The roll's own key handlers do not take Ctrl+Z (`PianoRoll` has no ShortcutOverride; `NoteCanvasKeys.cpp:65-79`
  and `NoteLaneKeys.cpp:117-124` claim only their own keys). See the sibling report
  `cluster-gui-1129-session-apply-a-note-transform-from-the--34b5e30a245f.md`, which closed the same symptom.

## What the sweep's own record shows (m0-train-58, chunk-03/events.jsonl)

- The classic roll was a **detached top-level X window**: `gui.py mark` lists `0x200108 'Piano-Roll - ' class zene
  480,260 640x480 popup:false` (`SubWindow::setDetached` makes the roll a `Qt::Window`, `src/gui/SubWindow.cpp:253-265`).
  The earlier guard test keyed only the shell window, so it did not cover this layout.
- The sequence was: click the Note Tools menu entry, click `742 490` (almost certainly the QInputDialog's OK), then
  `gui.py key Ctrl+Z` ("pressed ctrl-z", exit 0), then the screenshot `shot-73.png`.
- `shot-73.png` shows the docked Note Editor reading "2 selected: 102 % to 119 %" and the Inspector "SELECTED NOTES 2
  note(s)". My test shows that after a real undo the clip has no selected notes (the second selection readout was `""`
  after Ctrl+Z, `test-1.log`), so a shot still reading "2 selected: 102 % to 119 %" is the state of a Ctrl+Z that did
  not reach the shortcut map, not of an undo that restored too little. The harness sends the key with an external
  injector (`gui.py key`) whose focus handling is not in this repository, so I could not tell why it did not arrive
  (unverified; e.g. X focus not restored to the roll after the modal prompt closed).

## Evidence that it works (observed this session)

`tests/src/gui/PianoRollUndoKeyTest.cpp` (changed: key delivery moved into `pressCtrlZIn(QWidget*)`; new case
`ctrlZInADetachedPianoRollWindowRestoresRandomizedVelocities`). The new case reproduces the sweep's layout: the Note
Editor open on the same clip (`NoteEditor::setClip`), the classic roll detached into its own top-level window
(`SubWindow::setDetached(true)`, asserted with `isWindow()`), two selected notes at velocity 100, Note Tools >
"Randomize velocities..." (prompt answered by `setNoteTransformPrompt`, 0.5), then a real `QTest::keyClick` of Ctrl+Z on
**the detached roll's own QWindow**. It asserts the velocities moved, then that Ctrl+Z restores all of them to 100.

Result on the unmodified product code: PASS (`test-3-direct.log`: 4 passed, 0 failed; ctest `test-3.log` EXIT=0). The
existing shell-embedded case still passes.

Not a red/green regression: there is no product change, so step 4b does not apply. The test pins the contract in the
sweep's layout. Deterministic: no sleeps or timing; it waits only through `QTest::qWaitForWindowExposed/Active` and
`QTRY_VERIFY`; the prompt is injected; selection is set directly; the assertion is on velocities, not on the random values.

## Test matrix

| Path | Covered by |
|---|---|
| normal: Randomize then Ctrl+Z, roll embedded in the shell | existing case, passes |
| normal: roll detached to its own window, Note Editor on the same clip | new case, passes |
| failure / exhaustion / reconfiguration | not touched: no product change, no limit, no command |
| audio thread | nothing changed |
| platforms | offscreen QPA only; the sweep ran on XWayland (xcb), not reproducible here |

## What I could not verify

- How the sweep's injector delivered Ctrl+Z on xcb and which window had X focus after the prompt closed.
- A real (non-injected) `QInputDialog` closing before the key; the test injects the answer.

## Commands (LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-session-apply-a-note-transform-from-the--e7d694fc07a6.r1/logs`)

- `cmake --build build --target PianoRollUndoKeyTest -j4 > build-1.log`: EXIT=0 (by Haiku).
- `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure > test-1.log`: EXIT=8. This run had an exploratory
  Note Editor readout assertion (since removed): after a successful undo the selection is empty, `Actual: ""`,
  `Expected: "2 selected: 100 %"`; the clip's velocities had been restored (`QTRY_VERIFY2(allAtStart)` passed).
- Rewritten test: `build-2.log` EXIT=0, `ctest ... > test-2.log` EXIT=0.
- With the Note Editor on the clip: `build-3.log` EXIT=0, `ctest ... > test-3.log` EXIT=0,
  `./PianoRollUndoKeyTest > test-3-direct.log` EXIT=0 (`Totals: 4 passed, 0 failed`).
- `python3 feature_check.py <worktree> > gate-1.log`: EXIT=0, RESULT: PASS (all eight rows PASS).

## Self-check

- Red with the fix reverted / green with it: not applicable, no product file changed (FALSE-POSITIVE). The test is a
  guard that passes on the unmodified code (`test-3-direct.log`).
- Cause / siblings: no product change. Checked: `MainWindow::undo`, the Edit > Undo shortcut context, the roll's and
  Note Editor's key filters, the detached-window path (`SubWindow::setDetached`), `note.randomize`'s checkpoint.
- Collateral damage: none; one test file changed, already registered in `tests/CMakeLists.txt`,
  `tests/fork-sources.txt`, `tests/all-sources.txt`.
- Contract: `src/gui/MainWindow.cpp:400-409,1721-1724` (see above).
- Realtime / undo / commands: nothing touched; no command added.
- Gate: `gate-1.log` EXIT=0, RESULT: PASS.

## Other findings

- After Ctrl+Z restores a randomized selection's velocities, the clip's notes come back unselected (selection is not part
  of the checkpoint), so the Inspector and Note Editor selection readouts empty. Observed in `test-1.log`; not part of
  this finding and not changed.

Delegation: Haiku ran the three build-and-test cycles (and the direct test binary run); I designed the test, read the
sweep's event log and screenshot, ran the gate, and read every result.
