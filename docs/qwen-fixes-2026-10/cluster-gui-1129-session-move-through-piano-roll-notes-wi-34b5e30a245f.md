FIXED

# Cluster gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f

The note area's keyboard walk extended its selection only with **Alt+Shift+Arrow**. The reported session pressed
`Alt+Right`, `Alt+Up`, then plain `Shift+Right` to extend, and the cursor note moved a grid step instead: bare
`Shift+Left/Right` fell through to `NoteCanvas::nudgeForKey`
(`src/gui/noteeditor/NoteCanvasKeys.cpp:102`), which nudges the selection by one grid step for no modifier, Shift,
or Ctrl+Alt. The walk's extension now belongs to plain `Shift+Left/Right` as well as `Alt+Shift+Left/Right`, which
is the key the report expected and the key the note lanes already use (`include/NoteLaneKeys.h:37`: "Left / Right the
previous / next note (Shift adds it to the selection)").

## Evidence for the verdict

- `src/gui/noteeditor/NoteCanvasAccess.cpp:119` (`isEditKey`) claimed an arrow only with Alt or Ctrl, so a bare
  `Shift+Right` was never the note area's edit key.
- `src/gui/noteeditor/NoteCanvasAccess.cpp:142` (`moveKey`) therefore never ran for it, and
  `NoteCanvasKeys.cpp:158-160` (`keyPressEvent`) handed it to `nudgeForKey`, whose Shift branch nudges
  (`NoteCanvasKeys.cpp:104-116`). That is the observed 1.1.1 -> 1.1.2 move of the focused note.
- The report's expected outcome says "press ... Shift+Right to extend the selection". The run reported here wrote
  its expectation from the owner's control text, and the note lanes' contract is Shift-extends, so the requirement
  is plain Shift on the walk; the old Alt+Shift-only reading came from the implementation comment, not from the
  control. The verdict is therefore REAL, not FALSE-POSITIVE, and it was not already fixed on this branch
  (`git log -6 -- src/gui/noteeditor/NoteCanvasKeys.cpp src/gui/noteeditor/NoteCanvasAccess.cpp` stops at
  `58f2e8a734`, which is the nudge-modifier fix of another cluster).

## The fix

- `src/gui/noteeditor/NoteCanvasAccess.cpp:84-90`: `shiftsTheWalk(key, mods)` - exactly Shift on Left/Right.
- `src/gui/noteeditor/NoteCanvasAccess.cpp:119`: the key is claimed (ShortcutOverride included, as for Alt+arrows).
- `src/gui/noteeditor/NoteCanvasAccess.cpp:142`: the walk runs with `extend = true` (the existing
  `moveCursor(Step, true)` -> `selectOnly(..., additive)` -> `note.select` path), so the cursor moves to the reached
  note and the selection keeps the note it came from.
- Kept unchanged on purpose: bare `Left/Right` still nudge a grid step, `Shift+Up/Down` stays the octave nudge
  (the only key that nudge has), `Ctrl+Left/Right` still resize, `Alt+Up/Down`/`Home`/`End`/`Alt+Shift` unchanged.
- Contract text updated with the behaviour: the file header comment (`NoteCanvasAccess.cpp:25-32`), the canvas's
  screen-reader description (`src/gui/noteeditor/NoteCanvas.cpp:118-122`), `docs/NOTE-EDITOR.md:108-110` and the user
  manual (`data/manual/index.html:1112`).

## Test matrix

| Path | Case | Where |
|---|---|---|
| normal | `Alt+Right` (first note), `Alt+Up` (chord tone above), plain `Shift+Right` (next note in time joins the selection); the chord tone does not move | `CanvasKeyboardTest::shiftExtendsTheNoteWalkWithoutAlt` |
| repeat / exhaustion | a second `Shift+Right` past the last note: nothing changes, the area says "No note there" | same test |
| sibling kept | `Shift+Up` still nudges the whole selection an octave (both selected notes) | same test |
| shortcut claim | the canvas claims `Shift+Right` over a window shortcut (`claimedBy`) | `CanvasKeyboardTest::altArrowsWalkTheNotesInTimeThenPitch` |
| no clip | with no clip open `Shift+Right` is refused like every other walk key | `CanvasKeyboardTest::theCursorKeysAreRefusedWhenNoClipIsOpen` |
| reconfiguration | grid/zoom take no part: the walk is ordered by `notekeys::neighbour` over the clip's notes (unchanged) | the same code path as `Alt+Shift` |
| audio thread | not applicable: a `QKeyEvent` handler on the GUI thread; no process/render code touched, no allocation, lock or I/O added | diff |
| platforms | `QKeyEvent`/`Qt::KeyboardModifiers` only, no Qt-6-only API, no platform API | diff |

## Commands and exit codes

`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f`,
`LOG=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f.r1/logs`.

| Phase | Command | EXIT | What the log shows |
|---|---|---:|---|
| RED build (cwd `$WT`) | `cmake --build $WT/build --target CanvasKeyboardTest -j4 > $LOG/build-1.log 2>&1; echo EXIT=$?` | 0 | test target built with the new test only |
| RED run (cwd `$WT/build/tests`) | `ctest -R '^CanvasKeyboardTest$' --output-on-failure > $LOG/test-1.log 2>&1; echo EXIT=$?` | 8 | `Totals: 17 passed, 2 failed`; `shiftExtendsTheNoteWalkWithoutAlt` failed on the 1-note selection, and the `claimedBy(Shift+Right)` line failed |
| GREEN build (cwd `$WT`) | `cmake --build $WT/build --target zene NoteEditorFlTest LaneReadoutTest NoteEditorTest CanvasKeyboardTest ItemListPanelTest PianoRollBenchmarkTest -j4 > $LOG/build-2.log 2>&1; echo EXIT=$?` | 0 | `zene` and the note-editor test family rebuilt |
| GREEN run (cwd `$WT/build/tests`) | `ctest -R '^(CanvasKeyboardTest\|NoteEditorFlTest\|LaneReadoutTest\|NoteEditorTest\|ItemListPanelTest\|PianoRollBenchmarkTest)$' --output-on-failure > $LOG/test-2.log 2>&1; echo EXIT=$?` | 0 | `100% tests passed out of 6`; the QtTest totals are `19 passed, 0 failed, 0 skipped` (also run directly: `./CanvasKeyboardTest`, 19 passed) |
| reverse patch (cwd `$WT`) | `git diff -- src/gui/noteeditor/NoteCanvasAccess.cpp src/gui/noteeditor/NoteCanvasKeys.cpp src/gui/noteeditor/NoteCanvas.cpp data/manual/index.html docs/NOTE-EDITOR.md > $LOG/fix.patch` | 0 | the product hunks, no test hunk |
| reverse apply | `git apply -R $LOG/fix.patch` | 0 | working tree back to base product code |
| reversed build | `cmake --build $WT/build --target zene NoteEditorFlTest LaneReadoutTest NoteEditorTest CanvasKeyboardTest ItemListPanelTest PianoRollBenchmarkTest -j4 > $LOG/build-3.log 2>&1; echo EXIT=$?` | 0 | rebuilt with the fix reverted |
| reversed run | `ctest -R '^(CanvasKeyboardTest\|NoteEditorFlTest\|LaneReadoutTest\|NoteEditorTest\|ItemListPanelTest\|PianoRollBenchmarkTest)$' --output-on-failure > $LOG/test-3.log 2>&1; echo EXIT=$?` | 8 | only `CanvasKeyboardTest` failed; 5 of 6 passed |
| restore patch | `git apply $LOG/fix.patch` | 0 | product code back |
| restored build | `cmake --build $WT/build --target zene NoteEditorFlTest LaneReadoutTest NoteEditorTest CanvasKeyboardTest ItemListPanelTest PianoRollBenchmarkTest -j4 > $LOG/build-4.log 2>&1; echo EXIT=$?` | 0 | rebuilt with the fix |
| restored run | `ctest -R '^(CanvasKeyboardTest\|NoteEditorFlTest\|LaneReadoutTest\|NoteEditorTest\|ItemListPanelTest\|PianoRollBenchmarkTest)$' --output-on-failure > $LOG/test-4.log 2>&1; echo EXIT=$?` | 0 | `100% tests passed out of 6` |
| GUI harness driver | `QT_QPA_PLATFORM=offscreen python3 $LOG/gui-harness-1129.py $WT/build/zene $LOG > $LOG/gui-harness-6.log 2>&1; echo EXIT=$?` | 0 | `PASS`; `selected after the walk: ['62@192', '64@0']`; `window.screenshot` 1600x1000 |
| shared note-editor harness | `QT_QPA_PLATFORM=offscreen python3 $WT/tests/control-note-editor.py $WT/build/zene $LOG/note-editor-shots > $LOG/gui-harness-3.log 2>&1; echo EXIT=$?` | 1 | one FAIL unrelated to this cluster: `a real instrument is available for the conversion (devices=[])` - see "Other findings" |
| gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOG/gate-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f > $LOG/submit-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS - submit`: commits on the branch, working tree clean, report, tests added or changed, gates - and the five ASK items answered in `## Self-check` below |

## GUI evidence

The socket has no key-injection command (and a bug fix may not add one), so the driver rides the commands the fixed
key path runs - `moveCursor` ends in `note.select` with the cursor note plus the selection - and photographs the
resulting state of the real `zene` binary under `offscreen`:

- `$LOG/gui-1129-note-walk-extension.png`, 1600x1000, sha256
  `e843d057ca2676d7fe53697fbabcd3f3f9b42d03e77ec1e3a377080b437de11e`: the note editor on the chord clip with the
  inspector reading `SELECTED NOTES 2 note(s)`, `KEY Multiple values`, and the velocity lane reading
  `2 selected: 100 %` - the chord tone and the next note in time, the state `Alt+Right`, `Alt+Up`, `Shift+Right`
  leaves behind. The key handling itself is proven by `CanvasKeyboardTest::shiftExtendsTheNoteWalkWithoutAlt`.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `test-3.log`,
  ctest EXIT 8 with `CanvasKeyboardTest` failing. Restored: `test-4.log`, ctest EXIT 0. Before the fix at all:
  `test-1.log`, EXIT 8.
- **The test is deterministic.** It drives `QTest::keyClick` into the real `NoteCanvas` and asserts the clip's own
  selection flags and positions immediately; there is no timer, sleep, wall-clock value, second thread or
  event-loop wait, and the clip is rebuilt in `init()` with fixed notes (keys 60/64 at tick 0, key 62 at tick 192).
- **The fix is at the cause and complete.** Every entry into the walk was checked: `isEditKey` (ShortcutOverride
  claim, `NoteCanvasAccess.cpp:119`), `moveKey` (`:142`), the shared `moveCursor`/`selectOnly`/`note.select` path
  (unchanged), and `nudgeForKey` (`NoteCanvasKeys.cpp:102`), which still receives the keys it used to own and is
  asserted to keep the octave nudge. The sibling surface of the same family - the expression/MPE lane walk
  (`NoteLaneKeys.cpp`, `ExpressionKeys::move`) - already extends on Shift, so the canvas now matches it instead of
  contradicting it.
- **No collateral damage.** The change is view state only: `note.select` is `not_mutating`, so no project format,
  save journal or undo step changes, and old projects load and render as before. No limit or check was added, so no
  other caller can be rejected. Bare `Left/Right` (nudge), `Shift+Up/Down` (octave), `Ctrl+Left/Right` (resize),
  `Ctrl+Up/Down` (velocity), `Ctrl+Alt` (fine nudge), `Alt+arrows`, `Home/End`, `Insert`, `Enter`, `Ctrl+Shift+L`
  are untouched; the one behaviour that changed is the one the report named. The manual, the canvas description
  and `docs/NOTE-EDITOR.md` say so.
- **Verdict, not a claim-only closure.** This is a code change with a red/green test (above), so the
  ALREADY-FIXED/FALSE-POSITIVE evidence clause does not apply; the "why not FALSE-POSITIVE" reasoning is under
  "Evidence for the verdict".
- **Undo and realtime.** No command was added or changed and no undo step was introduced or removed (the walk still
  goes through the same non-mutating `note.select`). Nothing new runs on the audio thread: the added code is a key
  predicate on the GUI thread, with no allocation, lock, I/O or signal.

## Other findings

- `tests/control-note-editor.py` fails one check in this headless environment, independent of this cluster:
  `plugin.list {kind: instrument, loadable_only: true}` answers no devices, so its automation-conversion fixture
  finds no `tripleoscillator` (`devices=[]`). Probe: `$LOG/gui-harness-4-probe.log` -
  `plugin.list ok=True devices=0`, and unfiltered `devices=2 names=['sine_fcac', 'noise_white']`. Not touched here.
- The inspector's `SELECTED NOTES` readout rebuilds on its own deferred timer (`InspectorPanel::m_pending`), so a
  screenshot taken immediately after a selection command shows the previous count. The driver waits 0.8 s before
  `window.screenshot` for that reason; not changed here.
