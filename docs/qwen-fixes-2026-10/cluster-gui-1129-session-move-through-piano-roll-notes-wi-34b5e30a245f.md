FIXED

# Cluster gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f

**Round 2, answering the review.** The one send-back was that the GUI capture came from direct selection
commands (`note.select`) rather than the reported keyboard walk. It is now the opposite: the real `zene` binary runs
on a virtual X display and `Alt+Right`, `Alt+Up` and `Shift+Right` are delivered as X keyboard events (`xte`), so
`NoteCanvas::keyPressEvent` runs, and `window.screenshot` captures the cursor ring moving C5 -> E5 -> D5 with the
selection growing on the last key (see "GUI evidence"). The product code, the regression test and its red/green
result are unchanged; this round re-ran them (reverse patch, `test-1.log` EXIT 8; restored, `test-2.log` EXIT 0).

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

Round 2 runs, in this round's log folder. The product code is commit `44ccf4adcb` (unchanged since round 1; the
`data/manual/index.html` and `docs/NOTE-EDITOR.md` hunks come with it).

`WT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f`,
`LOG=/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f.r2/logs`.

| Phase | Command | EXIT | What the log shows |
|---|---|---:|---|
| reverse the product hunks (cwd `$WT`) | `git diff 34b5e30a24..HEAD -- src/gui/noteeditor/NoteCanvasAccess.cpp src/gui/noteeditor/NoteCanvasKeys.cpp src/gui/noteeditor/NoteCanvas.cpp data/manual/index.html docs/NOTE-EDITOR.md > $LOG/fix.patch; echo EXIT_DIFF=$?` then `git apply -R $LOG/fix.patch; echo EXIT_REVERSE=$?` | `EXIT_DIFF=0`, `EXIT_REVERSE=0` | 109-line patch, the tree holds the base product code (5 files modified) |
| RED build (cwd `$WT`) | `cmake --build $WT/build --target zene NoteEditorFlTest LaneReadoutTest NoteEditorTest CanvasKeyboardTest ItemListPanelTest PianoRollBenchmarkTest -j4 > $LOG/build-1.log 2>&1; echo EXIT=$?` | 0 | rebuilt with the fix reverted |
| RED run (cwd `$WT/build/tests`) | `ctest -R '^(CanvasKeyboardTest\|NoteEditorFlTest\|LaneReadoutTest\|NoteEditorTest\|ItemListPanelTest\|PianoRollBenchmarkTest)$' --output-on-failure > $LOG/test-1.log 2>&1; echo EXIT=$?` | 8 | only `CanvasKeyboardTest` failed; 5 of 6 passed |
| restore the product hunks | `git apply $LOG/fix.patch; echo EXIT_APPLY=$?` | `EXIT_APPLY=0` | product code back, tree then holds only the report edit |
| GREEN build | `cmake --build $WT/build --target zene NoteEditorFlTest LaneReadoutTest NoteEditorTest CanvasKeyboardTest ItemListPanelTest PianoRollBenchmarkTest -j4 > $LOG/build-2.log 2>&1; echo EXIT=$?` | 0 | rebuilt with the fix |
| GREEN run | `ctest -R '^(CanvasKeyboardTest\|NoteEditorFlTest\|LaneReadoutTest\|NoteEditorTest\|ItemListPanelTest\|PianoRollBenchmarkTest)$' --output-on-failure > $LOG/test-2.log 2>&1; echo EXIT=$?` | 0 | `100% tests passed out of 6` |
| GUI driver, real keys (cwd `$LOG`) | `DISPLAY=:99 QT_QPA_PLATFORM=xcb python3 -u $LOG/gui-walk-driver.py $WT/build/zene $LOG > $LOG/gui-harness-4.log 2>&1; echo EXIT=$?` | 0 | the quoted log under "GUI evidence": the state after each of the three keys and `PASS` |
| gate | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $WT > $LOG/gate-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py $WT gui-1129-session-move-through-piano-roll-notes-wi-34b5e30a245f > $LOG/submit-1.log 2>&1; echo EXIT=$?` | 0 | `RESULT: PASS - submit`: commits on the branch, working tree clean, report, tests added or changed, gates - the five ASK items are answered below |

Round 1 (same product code) is in `...r1/logs`: `build-1.log`..`test-4.log` for the first red/green and the initial
reverse-patch cycle, `gate-1.log`, `submit-1.log`/`submit-2.log`.

## GUI evidence: the reported keys, delivered as real key events

The control socket has no key-injection command (and a bug fix may not add one), so the driver runs the real `zene`
binary on a virtual X display and delivers the report's keys as X keyboard events. They reach
`NoteCanvas::keyPressEvent` through Qt's own path (X server -> `QKeyEvent` -> the widget), not through a command:

- display: `Xvnc :99 -geometry 1600x1000 -depth 24 -SecurityTypes None -rfbport 0 -nolisten tcp -ac -extension GLX
  -extension DRI3 -extension DRI2` (this box has no Xvfb and no xdotool; `xte` from xautomation sends XTest events);
- app: `zene` with `QT_QPA_PLATFORM=xcb` and `DISPLAY=:99` (the harness config: Dummy audio device, fresh HOME). The
  control socket is used for setup only - a chord (C5 and E5) at tick 0 and D5 at tick 192, then
  `window.note_editor_set` to open that clip, which is what opening a clip does - and for the read-backs;
- keys: `xte 'mouseclick 1'` on the note grid (the report's "click the canvas"), then `xte 'keydown Alt_L' 'key Right'
  'keyup Alt_L'`, `xte 'keydown Alt_L' 'key Up' 'keyup Alt_L'` and `xte 'keydown Shift_L' 'key Right' 'keyup
  Shift_L'`, after the driver gives the app window the X input focus and puts the pointer in the grid (libX11
  through ctypes, `gui-walk-driver.py`).

Driver command (cwd `$LOG`): `DISPLAY=:99 QT_QPA_PLATFORM=xcb python3 -u $LOG/gui-walk-driver.py $WT/build/zene $LOG >
$LOG/gui-harness-4.log 2>&1; echo EXIT=$?` - **EXIT 0**. It fails the run when a key does not do what the fix
promises; `gui-harness-4.log` reads:

```
window 0x400011 1600x1000
screenshot gui-1129-walk-0-clicked.png 1600x1000
key Right -> selected ['60@0']
screenshot gui-1129-walk-1-alt-right.png 1600x1000
key Up -> selected ['64@0']
screenshot gui-1129-walk-2-alt-up.png 1600x1000
key Right -> selected ['62@192', '64@0']
screenshot gui-1129-walk-3-shift-right.png 1600x1000
notes after the walk: [(60, 0), (62, 192), (64, 0)]
PASS: Alt+Right, Alt+Up and Shift+Right moved the keyboard cursor and extended the selection
```

| Capture (1600x1000, `window.screenshot`) | sha256 | What it shows |
|---|---|---|
| `gui-1129-walk-0-clicked.png` | `62b680cd75fa4e62ffb3b4d612c7fdb107802642e516cacfafc4d2307e7bc40` | after the click: the note grid carries the keyboard focus ring, nothing selected |
| `gui-1129-walk-1-alt-right.png` | `d893430d526f0c50b30238e5d11a255e8cc59f3d6ae52ccde06b319ad427a8cc` | after Alt+Right: the cursor ring is on C5 (0:60), the first note in time; `1 note(s)` |
| `gui-1129-walk-2-alt-up.png` | `a8713162fa21a2bf8ca98f8ce2fb36507ac5449aad69236c980fa512698d4ef0` | after Alt+Up: the ring has moved to E5 (0:64), the chord tone above |
| `gui-1129-walk-3-shift-right.png` | `6b47abfe92992cefd504cbaa41459ff23e438265ab91767b5bad5dc6e7a22efe` | after Shift+Right: the ring is on D5 (192:62) while E5 stays selected - inspector `SELECTED NOTES 2 note(s)`, `KEY Multiple values`, velocity lane `2 selected: 100 %`; no note moved |

The `-zoom.png` crops of the grid (2x, `sha256 31400eb5...`, `fd74a09d...`, `7891c4fd...`) make the ring legible: it
sits on C5 after Alt+Right, on E5 after Alt+Up, and on D5 after Shift+Right, with E5 keeping the selected edge.

The key path is also pinned deterministically by
`CanvasKeyboardTest::shiftExtendsTheNoteWalkWithoutAlt` (red 8 / green 0, below). The round-1 capture
(`$LOG/../r1/logs/gui-1129-note-walk-extension.png`), which drove `note.select` directly, is replaced by these.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Round 2: reverted, `test-1.log`
  ctest **EXIT 8** with `CanvasKeyboardTest` failing (5 of 6 passed); restored, `test-2.log` ctest **EXIT 0**
  (6 of 6). Round 1, before any fix: `...r1/logs/test-1.log` EXIT 8; fix restored: `test-4.log` EXIT 0.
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
- **The GUI capture is key-driven, not command-driven (round 2).** The app runs on Xvnc `:99` with
  `QT_QPA_PLATFORM=xcb`; `gui-walk-driver.py` clicks the canvas and sends `Alt+Right`, `Alt+Up`, `Shift+Right` as X
  keyboard events through `xte`, so `NoteCanvas::keyPressEvent` is the code that runs. Its exit is **0**
  (`gui-harness-4.log`) and it fails if a key does not select what the fix promises; the five captures are under
  "GUI evidence" with their sha256. Nothing in the walk path is called by a command: only the clip setup and
  `window.note_editor_set` are commands, before the keys.
- **Undo and realtime.** No command was added or changed and no undo step was introduced or removed (the walk still
  goes through the same non-mutating `note.select`). Nothing new runs on the audio thread: the added code is a key
  predicate on the GUI thread, with no allocation, lock, I/O or signal.

## Other findings

- `tests/control-note-editor.py` fails one check in this headless environment, independent of this cluster:
  `plugin.list {kind: instrument, loadable_only: true}` answers no devices, so its automation-conversion fixture
  finds no `tripleoscillator` (`devices=[]`). Probe (round 1):
  `...r1/logs/gui-harness-4-probe.log` - `plugin.list ok=True devices=0`, and unfiltered
  `devices=2 names=['sine_fcac', 'noise_white']`. Not touched here.
- The inspector's `SELECTED NOTES` readout rebuilds on its own deferred timer (`InspectorPanel::m_pending`), so a
  screenshot taken immediately after the key shows the previous count. `gui-walk-driver.py` waits 0.6 s after each
  key before capturing for that reason; not changed here.
