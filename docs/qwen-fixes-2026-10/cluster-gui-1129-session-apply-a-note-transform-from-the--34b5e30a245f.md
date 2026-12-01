FALSE-POSITIVE

# Cluster gui-1129-session-apply-a-note-transform-from-the--34b5e30a245f: "Piano Roll Ctrl+Z leaves randomized velocities applied"

## Verdict: FALSE-POSITIVE (not reproducible; the stated root cause is a by-design split)

Luna's root cause was that `PianoRoll`'s Ctrl+Z key path "only requests a redraw" and does not dispatch undo.
That is true of the piano roll's own handler and it is intended: undo is not the editor's job.

- `src/gui/editors/PianoRoll.cpp:1593-1600` (`keyReleaseEvent`, comment "update after undo/redo") only repaints.
- Ctrl+Z is the application-wide shortcut of the Edit > Undo action: `src/gui/MainWindow.cpp:398-399`
  (`addAction(..., QKeySequence::Undo, &MainWindow::undo)`), `:405` (`setData("control.undo")`) and `:407`
  (`setShortcutContext(Qt::ApplicationShortcut)`). `MainWindow::undo()` (`src/gui/MainWindow.cpp:1674-1677`) calls
  `Engine::projectJournal()->undo()`, the same journal `control.undo` uses (`src/core/ControlCommandsUndo.cpp:51-54`).
- The Note Tools transform is one journal step: `src/gui/NoteTransformActions.cpp:88` invokes `note.randomize` through
  the registry, and the existing `NoteTransformActionsTest::randomizeMovesVelocitiesHumanizeMovesTime`
  (`tests/src/gui/NoteTransformActionsTest.cpp:117-133`) undoes it with one `control.undo`.
- Nothing in `src/gui/editors/PianoRoll.cpp` or `src/gui/noteeditor/*` takes Ctrl+Z away from the shortcut:
  `NoteCanvas::event` (`src/gui/noteeditor/NoteCanvasKeys.cpp:65-79`) accepts ShortcutOverride only for Copy, Cut,
  Paste, Select All, Ctrl+B, edit keys and tool letters, not Undo; `PianoRoll` has no ShortcutOverride handler.

## Evidence that it works (observed this session)

New test `tests/src/gui/PianoRollUndoKeyTest.cpp::ctrlZWithThePianoRollActiveRestoresRandomizedVelocities` drives
the reported repro on the unmodified product code (no product file was changed on this branch): the real
application offscreen with its main window shown, the real `getGUI()->pianoRoll()` showing a clip with two notes at
velocity 100, both selected, Note Tools > "Randomize velocities..." triggered through its QAction (prompt fixed at 0.5),
then `QTest::keyClick(shellWindow, Qt::Key_Z, Qt::ControlModifier)` (a real key through Qt's shortcut map). The test
first asserts the velocities moved, then asserts Ctrl+Z restores all of them to 100.

Result on the unmodified product code: PASS (see Commands). A standalone `PianoRollWindow` with the shell shown also
passed in an earlier run of the same test (embedded vs. standalone variants both pass).

The one condition I saw where Ctrl+Z does nothing: with the shell main window NOT visible, the undo action's
`triggered` never fired (debug counter 0 in `test-3.log`/`test-4.log`, before I added `mainWindow()->show()`), and the
velocities stayed randomized. This matches the reported symptom, but a real session always shows the main window; I
could not confirm that the sweep's session was in that state (the sweep harness's key injection method is not in this
repository, and the run folder holds no trace of this item). Treat it as unverified.

## What I could not verify

- How the sweep delivered Ctrl+Z (a key sent straight to a widget with `sendEvent` bypasses the shortcut map and
  would reproduce the observation by itself). Not inspected.
- Whether Qt's rule "a menu action's ApplicationShortcut needs a visible menubar window" is the reason for the
  hidden-window failure; I only observed the effect, I did not read the Qt source.

## Test registration

`tests/CMakeLists.txt` (source list + `QT_QPA_PLATFORM=offscreen` property), `tests/fork-sources.txt`,
`tests/all-sources.txt`. The test is a guard that pins the contract; it passes without a product change, so it is not
a red/green regression and 4b does not apply (no product file changed; there is nothing to reverse).

## Commands (copied from my logs; LOG = `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-apply-a-note-transform-from-the--34b5e30a245f.r1/logs`)

- `cmake -S . -B build` (by Haiku): refused by the build guard, EXIT=97 (`cfg-1.log`). A reconfigure happened instead
  through `cmake --build build --target PianoRollRecordTest -j4 > build-2.log`: EXIT=0.
- `cmake --build build --target PianoRollUndoKeyTest -j4 > build-3.log`: EXIT=0.
- Standalone window, main window hidden: `cd build/tests && ctest -R PianoRollUndoKeyTest --output-on-failure > test-2.log`:
  EXIT=8, `FAIL! ... 'allAtStart(m_clip)' returned FALSE. (Ctrl+Z left the randomized velocities applied)`
  (test-3/test-4 added counters: `DBG fired=0`, `visibleMain=0`).
- Main window shown, standalone window: `test-5.log`: EXIT=0 (passed).
- Main window shown, embedded `getGUI()->pianoRoll()` (final test): `ctest -R PianoRollUndoKeyTest` -> `test-6.log`
  EXIT=0 and, after removing the diagnostics, `test-7.log` EXIT=0 (`100% tests passed out of 1`).
- `ctest -R NoteTransformActionsTest > test-8.log`: EXIT=0 (passed).
- Gate, first run (new test file untracked, so the list-derivation checks saw it missing): `gate-1.log` EXIT=1
  (`FAIL fork-sources`, `FAIL all-sources-reproduce`); rerun after the commit below.

## Other findings

None.

## Self-check

- Red with the fix reverted / green with it: not applicable, no product file changed (FALSE-POSITIVE); the test is a
  guard that passes on the unmodified code (`test-7.log` EXIT=0). Without the shell shown it fails (`test-2.log`
  EXIT=8), which is a test-environment condition, not a fix.
- Deterministic: no sleeps or timing; it waits only through `QTest::qWaitForWindowExposed/Active` and
  `QTRY_VERIFY`, the prompt is the injected `setNoteTransformPrompt` answer (0.5), selection is set directly.
  The jitter is random, but the test asserts only that some velocity moved and that all return to 100.
- Cause/siblings: no product change. Siblings checked: `PianoRoll::keyReleaseEvent` (repaint only), the new
  NoteEditor's ShortcutOverride filter (does not claim Undo), `PanelShortcuts` router (only acts inside shell panels
  with a bound key), `MainWindow::undo` (same journal as `control.undo`).
- Collateral damage: none, no product or save-format change; only test registration files changed.
- Contract: `src/gui/MainWindow.cpp:398-408,1674-1677` and `src/gui/editors/PianoRoll.cpp:1593-1600` (see Verdict).
- Gate: `gate-2.log` EXIT=0, RESULT: PASS (after the commit; `gate-1.log` EXIT=1 was the untracked test file).

Delegation: Haiku built and ran the test and the gate twice (the first call hit the configure guard and reported it
without working around it; the second built, ran PianoRollUndoKeyTest and NoteTransformActionsTest, and ran
feature_check.py). I ran the diagnostic builds and the design of the test, and read every result myself.
