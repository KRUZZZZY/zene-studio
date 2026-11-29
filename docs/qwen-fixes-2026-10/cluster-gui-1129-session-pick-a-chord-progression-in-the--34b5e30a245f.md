FIXED

# Cluster gui-1129-session-pick-a-chord-progression-in-the--34b5e30a245f: Ctrl+Z does not undo a progression written from its panel

Finding: `src/gui/MainWindow.cpp:407` (Luna's pointer; the Undo action is built at `MainWindow.cpp:398-408`). With the
Progression panel open, Ctrl+Z left the 12 written notes in the clip while Edit > Undo restored it.

## Verdict: REAL, but the cause is in the panel, not in MainWindow

Luna's guess (shortcut routing in MainWindow) is half right: the shortcut never reaches MainWindow's action, but
MainWindow is not what stops it.

- `MainWindow.cpp:398-408`: Undo/Redo are `QAction`s with `Qt::ApplicationShortcut`, so they fire from any of the
  application's windows. The panel (`ChordProgressionPanel`, a non-modal `QDialog`, `ControlCommandsShell.cpp:356-359`)
  is such a window. The stack observer (`MainWindow.cpp:498-505`, from gui-1030) keeps the action enabled, so the
  action is not disabled either.
- `ChordProgressionPanel.cpp` has an editable `QSpinBox` (Octave, `m_octave`). A `QAbstractSpinBox` forwards
  `ShortcutOverride` to its `QLineEdit`, and a line edit accepts the override for Undo/Redo (it wants them for its own
  text). An accepted override suppresses the shortcut map, so the key is delivered to the line edit and the window's
  Undo action never runs. With the keyboard focus on the Write button or the suggestion table the key does reach the
  action (checked by the test below: those two cases pass on the unfixed code).
- The sweep drove the panel with real key events through Xvnc with no window manager (`gui.py` `key`: vncdotool, sent
  to whichever window holds X focus), which is where focus can sit in the Octave field after "octave 4" was set.

I did not run the Xvnc harness itself (it lives outside this worktree). The reproduction below is in-process with
`QTest::keyClick` sent to the widget that holds the focus, which asks that widget for its `ShortcutOverride` the way a
real key press does.

## Fix (at the cause)

`src/gui/ChordProgressionPanel.cpp`: a small event filter, `UndoShortcutPassthrough` (file-local, no header change),
is installed on `m_octave`. It declines `ShortcutOverride` for the Undo and Redo standard keys (`ignore()` and
consume), so the key falls through to the window's Edit > Undo / Redo. Every other key (digits, arrows, Ctrl+A, ...) is
untouched. Consequence: while the Octave field has the focus, Ctrl+Z / Ctrl+Y go to the project history, not to the
field's own text history. That is the contract the finding states ("Ctrl+Z removes them").

Nothing else changes: no command added (no `ControlCommandsSnapshot` change), nothing on the audio thread, undo is
still the one journal step `chord.progression_generate` already makes, saved data is not involved.

## Regression test

`tests/src/gui/MainWindowTest.cpp`, `ctrlZUndoesAProgressionWrittenFromItsPanel` (real `MainWindow`, real journal, real
panel opened through `window.progression`): a clip with one note is selected, the panel writes I-V-vi-IV (12 notes) by
clicking Write, then the Undo shortcut (taken from the action) is sent to the focused control, for each of: the Write
button, the Octave spin box, the suggestion table. The clip must be back to its one note each time. Small helpers
(`selectClip`, `openProgressionPanel`, `writeProgressionFrom`, `focusPanelControl`, `captureProof`) keep each function
under CCN 10. `pressShortcut` gained an optional target widget (default unchanged: the main window).

Determinism: no timers or sleeps; the key goes through `QTest::keyClick` synchronously; activation uses `QTRY_VERIFY`
on state, not on time. `captureProof` writes PNGs only when `ZENE_GUI_PROOF_DIR` is set (review record), otherwise it
does nothing.

Honest note on the first draft: it sent the key to the panel window instead of the focused widget; that bypasses the
spin box's override and passed without the fix (`test-3-direct.log`, exit 0). It was corrected to target the focused
widget before the RED run below, which is the version that is committed. A second iteration of the fix installed the
filter on the spin box's line edit, which did not work (the spin box calls `edit->event()` directly, skipping the
line edit's filters; `test-12-dbg.log`); the filter is on the spin box.

## Evidence (exact commands, exit codes)

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-pick-a-chord-progression-in-the--34b5e30a245f.r1/logs`

| Step | Command | EXIT |
| --- | --- | --- |
| RED (no fix in tree), build | `cmake --build build --target MainWindowTest -j4` (`build-3-red.log`) | 0 |
| RED, direct | `./MainWindowTest ctrlZUndoesAProgressionWrittenFromItsPanel` in `build/tests` (`test-4-direct.log`) | 1 |
| GREEN, build | `cmake --build build --target zene -j4` (`build-14-green-zene.log`), `--target MainWindowTest` (`build-15-green.log`), `--target ChordProgressionPanelTest` (`build-16-green-panel.log`) | 0, 0, 0 |
| GREEN, family | `ctest -R '^(MainWindowTest\|ChordProgressionPanelTest)$' --output-on-failure` in `build/tests` (`test-13-green.log`) | 0 |
| GREEN, direct with proof capture | `ZENE_GUI_PROOF_DIR=<logs>/proof-shots ./MainWindowTest ctrlZUndoesAProgressionWrittenFromItsPanel` (`test-14-green-direct.log`) | 0 |
| 4b: revert product | `git diff -- src/gui/ChordProgressionPanel.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 |
| 4b: build reverted | `--target zene` (`build-17-red-zene.log`), `--target MainWindowTest` (`build-18-red.log`) | 0, 0 |
| 4b: RED | `ctest -R '^MainWindowTest$' --output-on-failure` (`test-15-red.log`) | **8** |
| 4b: RED, direct | `./MainWindowTest ctrlZUndoesAProgressionWrittenFromItsPanel` (`test-16-red-direct.log`) | **1** |
| 4b: reapply | `git apply <logs>/fix.patch` | 0 |
| 4b: build/test reapplied | `--target zene` (`build-19-green-zene.log`), `--target MainWindowTest` (`build-20-green.log`), `ctest -R '^MainWindowTest$'` (`test-17-green.log`) | 0, 0, 0 |
| final (after a whitespace-only line split) | `--target zene` (`build-21-final-zene.log`), `--target MainWindowTest` (`build-22-final.log`), `ctest -R '^(MainWindowTest\|ChordProgressionPanelTest)$'` (`test-18-final.log`) | 0, 0, 0 |
| gates | `python3 .../feature_check.py <worktree>` (`gates-1.log`) | 0 (RESULT: PASS, all eight rows PASS) |

RED failure: `FAIL! : MainWindowTest::ctrlZUndoesAProgressionWrittenFromItsPanel() '(chordtest::notesOf(clip) ==
before)' returned FALSE. (progressionOctave)`, `Loc: tests/src/gui/MainWindowTest.cpp(389)`: the Write-button case
passes, the Octave case fails, as the root cause predicts. Before the 4b run, the test also failed on the same
assertion with the product fix absent (`test-4-direct.log`). The test calls only code that exists on the branch base.

The rest of the `MainWindowTest` family is unchanged: `Totals: 3 passed` for the direct run (initTestCase, the new
function, cleanupTestCase), and the whole binary passes under ctest (`test-17-green.log`, `test-18-final.log`).

## Round 2: the GUI proof (review: "screenshots do not show the restored one-note clip")

The reviewer was right that the round-1 captures did not show the result. Cause, verified in the code: the Inspector's
clip section does not follow the model by signal; `InspectorPanel::syncToggles()` re-reads the note count and the live
Length field on a 250 ms poll (`src/gui/shell/InspectorPanel.cpp:285`, `:451-465`; `syncClipLabels()`,
`src/gui/shell/InspectorSections.cpp:209-224`; documented design, `docs/bunny-fixes-2026-10-05/gui/batch-19.md`). The
round-1 capture ran straight after the key press, before the poll fired, so the window still drew "Notes 12" and "Length
4.0.0" from the written state although the model was already restored (the test's assertion on the model passed). That is
refresh latency of an intentionally polled view (a real user sees it within 250 ms), not a product defect, so no product
code changed in round 2.

Fix to the proof only (`tests/src/gui/MainWindowTest.cpp`, `captureProof`, still a no-op unless `ZENE_GUI_PROOF_DIR` is
set): before taking a screenshot it waits (`QTRY_COMPARE`) until the Inspector's Notes row shows the clip's real note
count (`inspectorNotesText()` reads the row next to the "Notes" caption), then captures the active window (the panel) and
the main window. It now captures twice per focus case: `1-written` and `2-undone`. The regression assertion itself is
unchanged and never depends on the poll.

What the captures show (`<logs r2>/proof-shots/`, viewed this session):
- `progression-undo-progressionOctave-1-written-window.png`: Inspector `Length 4.0.0`, `Notes 12`; the arranger clip is
  four bars wide.
- `progression-undo-progressionOctave-2-undone-window.png` (after Ctrl+Z sent to the focused Octave spin box): Inspector
  `Length 1.0.0`, `Notes 1`; the arranger clip is one bar wide. This is the restored one-note clip.
- The `-panel.png` files show the panel with the focused Octave field. The panel's status line keeps saying "Wrote 12
  notes into clip-N." after the undo: it is the panel's log of its last write (`ChordProgressionPanel::writeTo`), not a
  live view of the clip, and it is not changed by this bug fix.

Round-2 commands (log folder `.../gui-1129-...r2/logs`; product file identical to commit 5a10e571b6, checked with `git diff --quiet 5a10e571b6 -- src/gui/ChordProgressionPanel.cpp`, exit 0):

| Step | Command | EXIT |
| --- | --- | --- |
| build | `cmake --build build --target zene -j4` (`build-1-zene.log`), `--target MainWindowTest` (`build-2-green.log`) | 0, 0 |
| GREEN | `ctest -R '^(MainWindowTest\|ChordProgressionPanelTest)$' --output-on-failure` in `build/tests` (`test-1-green.log`) | 0 |
| GREEN + capture | `ZENE_GUI_PROOF_DIR=<logs>/proof-shots ./MainWindowTest ctrlZUndoesAProgressionWrittenFromItsPanel` (`test-2-green-direct.log`) | 0 |
| 4b revert | `git diff 5a10e571b6~1 5a10e571b6 -- src/gui/ChordProgressionPanel.cpp > <logs>/fix.patch && git apply -R <logs>/fix.patch` | 0 |
| 4b build reverted | `--target zene` (`build-3-red-zene.log`), `--target MainWindowTest` (`build-4-red.log`) | 0, 0 |
| 4b RED | `ctest -R '^MainWindowTest$' --output-on-failure` (`test-3-red.log`) | **8** |
| 4b RED direct | `./MainWindowTest ctrlZUndoesAProgressionWrittenFromItsPanel` (`test-4-red-direct.log`) | **1** (`FAIL! ... (progressionOctave)`, `Loc: MainWindowTest.cpp(393)`) |
| 4b reapply | `git apply <logs>/fix.patch` | 0 |
| 4b build/test reapplied | `--target zene` (`build-5-green-zene.log`), `--target MainWindowTest` (`build-6-green.log`), `ctest -R '^MainWindowTest$'` (`test-5-green.log`) | 0, 0, 0 |

## Self-check

- Regression test fails without the fix and passes with it: yes (`test-15-red.log` exit 8 and `test-16-red-direct.log`
  exit 1 reverted; `test-17-green.log` exit 0 reapplied).
- Deterministic: yes, see above; no sleeps or timing.
- Fix at the cause, siblings checked: the spin box is the only editable text control in the panel (the scale and key
  are non-editable combo boxes, the table is built with `setEditTriggers(QAbstractItemView::NoEditTriggers)`, `ChordProgressionPanel.cpp:140`). Redo is covered by
  the same filter (the Redo standard key).
- No collateral damage: the filter looks only at `ShortcutOverride` for two keys on one widget; typing and every other
  shortcut on the spin box behave as before. The one intended change: Ctrl+Z / Ctrl+Y on the focused Octave field now run
  Edit > Undo / Redo rather than the field's own text history.
- Realtime, undo, commands: nothing on the audio thread; undo is the existing single journal step; no control command added.
- Not checked live: a real key press in Xvnc with no window manager (the sweep's harness); only the in-process Qt test.

## Other findings

- Other dialogs in the shell with an editable spin box or line edit (for example `ModulatorPanel`, `UndoHistoryPanel`'s
  siblings) very likely have the same Ctrl+Z capture while a text field is focused. Not checked and not changed here.

Delegation: In round 2 Haiku ran the green, capture and 4b revert/reapply sequence. In round 1 Haiku built and ran the red/green and the 4b revert-and-reapply sequences and found how the sweep driver
sends keys. A first Haiku build run failed on a test compile error (mine); the in-session debugging builds and the
final build/test/gate run were done by me because the Haiku start budget was used up.
