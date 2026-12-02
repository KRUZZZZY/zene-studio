FIXED

# gui-1201-main-velocity-d-val3-697aa92bb98f — the note lane selector clips the Velocity label

Cluster `gui-1201-main-velocity-d-val3-697aa92bb98f` (sweep finding 050/m0-train-58, `src/gui/noteeditor/NoteEditorToolbar.cpp:348`
as the line number stood when the finding was filed). Fixed on branch `bugs/qwen-gui-1201-main-velocity-d-val3-697aa92bb98f`,
2026-12-01. Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-gui-1201-main-velocity-d-val3-697aa92bb98f`.

## Decision: REAL

The lane chooser under the piano keys was a `QComboBox` whose width was pinned to 84 px
(`m_laneBox->setFixedWidth(84)`, the old line 348) while its own style spends 40 of those pixels before the name:
2 px frame + 6 px left padding + 16 px right padding (the `QComboBox { padding: 2px 16px 2px 6px; }` stylesheet on
the next line) + the 16 px dropdown arrow. The width Qt leaves for the name — `QStyle::SC_ComboBoxEditField` — was
**44 px** for every lane, measured on this build with a standalone probe of the same box (84 px, the same stylesheet,
offscreen Qt 6.12.0):

| name it drew | name's advance | name room in the old box |
|---|---|---|
| Velocity (the reported lane, and the one it starts on) | 43 px (offscreen fallback font) | 44 px |
| Pressure | 49 px | 44 px → cut |
| Micro-pitch | 64 px | 44 px → cut |
| Release velocity | 89 px | 44 px → cut |
| Mod wheel (CC 1) | 97 px | 44 px → cut |

"Velocity" is 43 px against 44 px of room in the *offscreen fallback* font the tests run with, which is why the sweep's
screenshot (the app's own UI font, i.e. `/home/kruzzzzy/.local/share/zene-bunny-fix/ux-sweep/buttons/runs/m0-train-58/shots/0003-after.png`,
bottom left of the note editor) shows `Velocit`: one glyph too wide. Every longer name the same box offers is cut by
5–53 px. So the finding is real, and it is the whole class of names, not only the one the sweep saw.

The reported defect is in the *rendered label*, not in the lane's data: `window.note_editor_set {lane}` and the
`NoteEditor::setLane` / `setControllerLane` setters all set the index correctly (`src/gui/noteeditor/NoteEditor.cpp:317`,
`:344`); only the box's fixed width was wrong.

## The fix (product file: `src/gui/noteeditor/NoteEditorToolbar.cpp`)

The width is now asked of the box's own style instead of being a constant, and it follows the name the box draws.

- `laneChooserWidth()` (`src/gui/noteeditor/NoteEditorToolbar.cpp:134-147`): the full box width a name needs —
  `QStyle::sizeFromContents(CT_ComboBox, …, QSize(fontMetrics().horizontalAdvance(text), fontMetrics().height()), box)`.
  The style that answers it is the widget's (i.e. `QStyleSheetStyle`, which knows the stylesheet padding); the frame,
  padding and arrow are therefore never guessed. Measured: it returns name + 42 px, which leaves name + 2 px of field —
  exactly what Qt's own size hint reserves for a combo.
- `kLaneBoxWidth` (`:149-151`): the old 84 px is kept as the *floor*, so the short names ("Pan", "Chance", "Timbre")
  look exactly as they did and the box stays as narrow as the lanes were laid out.
- `buildLaneChooser()` (`:368-382`): `setFixedWidth(84)` is gone; a `fitLaneBox` lambda sets
  `max(kLaneBoxWidth, laneChooserWidth(...))` for the current name, runs once at build time (after the stylesheet is
  set, so the style knows the padding) and again on `NoteEditor::stateChanged`, guarded by the name it last fitted so a
  scroll or zoom (which also emits `stateChanged`) does nothing.

Why `stateChanged` and not one call site: the lane can be changed from three places and they do not share a path —
the box's own `currentIndexChanged` lambda (`NoteEditorToolbar.cpp:386`), `NoteEditor::setLane`
(`NoteEditor.cpp:317`, whose `setCurrentIndex` is not blocked) and `NoteEditor::setControllerLane`
(`NoteEditor.cpp:344`, whose `setCurrentIndex` *is* wrapped in a `QSignalBlocker`, so the box's own signal never runs).
All three end in `emit stateChanged()`, so the width follows the state the editor reports, and a fourth path (a command
handler added later) would be covered too. No member was added to `include/NoteEditor.h`, so no header-dependent
target changed.

Consequences measured, not guessed: for the nine note-lane names the box is 84–131 px wide (Velocity 85, Pressure 91,
Micro-pitch 106, Velocity spread 127, Release velocity 131), and the named controllers up to 139 px
("Mod wheel (CC 1)"). A name wider than the keys widens the keys' grid column by that much while it is selected; that is
the price of not cutting the name, and it is bounded by the longest name the chooser offers. Nothing else about the
editor body changed: the box keeps `Qt::AlignTop`, the 44 px touch height (`tokens::targetSize()`), its stylesheet, its
tooltip, its popup list width (`setMinimumWidth` on the view is unchanged) and the controller-lane behaviour.

Realtime / undo / commands: the change is widget layout on the GUI thread only — no process, render or play-handle code
is touched, so nothing new runs on the audio thread. No undo step, no control command, so the
`ControlCommandsSnapshot` canary is untouched (`tests/src/gui/ControlCommandsSnapshotTest.cpp` was not run here and its
canary data was not edited; the only command surface involved, `window.note_editor_set`, is unchanged).
No saved data is involved: no state field was added, and no project or clip format changed.

## Regression test (`tests/src/gui/NoteEditorTest.cpp`)

`NoteEditorTest::theLaneChooserDrawsItsWholeName` (`tests/src/gui/NoteEditorTest.cpp:1028-1053`), with two helpers in
that file's anonymous namespace: `laneChooser()` (`:75-83`, finds the box by the accessible name it already announces)
and `laneFieldWidth()` (`:85-94`, the `SC_ComboBoxEditField` width Qt clips the name to — the same rectangle
`QComboBox::paintEvent` draws into, and *not* the API the fix uses, so the test does not mirror the implementation).

It asserts, for the lane it starts on ("Velocity", the reported one) and then for **every** item the chooser offers
(140 names: the nine note lanes, the eight named controllers and all 128 CC numbers; separators skipped), that the width
of the name's field is at least the rendered advance of the name. After each `setCurrentIndex` the editor's own
`stateChanged` path runs, which is the reconfiguration path a command or `setLane` takes.

### Test matrix

| path | how it is covered |
|---|---|
| normal | the start lane's name fits (first assertion), then every name the box offers fits (loop) |
| failure | a name wider than the box: on the old code the loop fails at "Pressure" (49 px needed, 44 drawn) — this is the RED run |
| exhaustion | all 140 items are visited, including the longest ("Bank select LSB (CC 32)") and the separators are skipped |
| reconfiguration | each index change goes through `currentIndexChanged` → `setLane`/`setControllerLane` → `stateChanged` → the fit; the socket path `window.note_editor_set {lane}` is the same `setLane`, and the GUI harness below drives exactly that |
| audio thread | not applicable: no process/render/play-handle code is touched; the widget is GUI-thread only |
| supported platforms | `QStyle::sizeFromContents(CT_ComboBox, …)` and `QFontMetrics::horizontalAdvance` exist in Qt 5 and 6 (the tree already uses Qt 5.14 APIs such as `Qt::SkipEmptyParts` and `QComboBox::textActivated` in `src/gui/`); no platform-specific code, so the Qt 5 / MSVC CI builds the same source |

Determinism: no sleeps, no timers, no wall clock. Every measurement is a synchronous Qt style/metric call on a widget
the fixture has already shown (`QTest::qWaitForWindowExposed`), plus one `QCoreApplication::processEvents()` after each
index change so the layout has settled (the same idiom the existing test in this file uses at line 987).

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-main-velocity-d-val3-697aa92bb98f.r1/logs`.

RED — the test against the unfixed product code (log `test-1-red.log`):

```
cmake --build build --target NoteEditorTest -j4 > logs/build-1-red.log 2>&1        EXIT=0
cd build/tests && ./NoteEditorTest theLaneChooserDrawsItsWholeName > logs/test-1-red.log 2>&1   EXIT=1
```

`FAIL!  : NoteEditorTest::theLaneChooserDrawsItsWholeName() 'room >= needed' returned FALSE. ("Pressure" needs 49 px,
the chooser draws 44)   Loc: [../../tests/src/gui/NoteEditorTest.cpp(1048)]`

GREEN — with the fix (logs `build-3-green.log`, `test-2-green.log`):

```
cmake --build build --target NoteEditorTest zene -j4 > logs/build-3-green.log 2>&1  EXIT=0
cd build/tests && ./NoteEditorTest theLaneChooserDrawsItsWholeName > logs/test-2-green.log 2>&1  EXIT=0
```

(The first attempt at the fix did not compile — a `const auto` holding a `mutable` lambda — `logs/build-2-green.log`
EXIT=2; corrected, then the GREEN build above.)

4b — the test catches the bug. `logs/proof-4b.sh` ran the whole sequence; its output is `logs/test-6-4b-proof.log`:

```
git diff -- src/gui/noteeditor/NoteEditorToolbar.cpp > logs/fix.patch   PATCH_EXIT=0
git apply -R logs/fix.patch                                            REVERT_EXIT=0
cmake --build build --target NoteEditorTest -j4 > logs/build-5-red-reverted.log 2>&1   BUILD_RED_EXIT=0
cd build/tests && ./NoteEditorTest theLaneChooserDrawsItsWholeName > logs/test-4-red-reverted.log 2>&1  TEST_RED_EXIT=1
git apply logs/fix.patch                                               REAPPLY_EXIT=0
cmake --build build --target NoteEditorTest zene -j4 > logs/build-6-green-reapplied.log 2>&1  BUILD_GREEN_EXIT=0
cd build/tests && ./NoteEditorTest theLaneChooserDrawsItsWholeName > logs/test-5-green-reapplied.log 2>&1  TEST_GREEN_EXIT=0
```

The reverted run: `Totals: 2 passed, 1 failed` with the same `("Pressure" needs 49 px, the chooser draws 44)` failure;
the re-applied run: `Totals: 3 passed, 0 failed`.

Family — rebuilt and rerun from `build/tests` (logs `build-4-family.log`, `test-3-family.log`):

```
cmake --build build --target NoteEditorTest NoteEditorFlTest NoteEditorStepInputTest TouchLayoutTest NoteGridTest \
  LaneReadoutTest AccessibleShellSizingTest CanvasKeyboardTest -j4 > logs/build-4-family.log 2>&1   EXIT=0
cd build/tests && ctest -R "NoteEditorTest|NoteEditorFlTest|NoteEditorStepInputTest|TouchLayoutTest|NoteGridTest|LaneReadoutTest|AccessibleShellSizingTest|CanvasKeyboardTest" \
  --output-on-failure > logs/test-3-family.log 2>&1                                                 EXIT=0
```

`100% tests passed out of 8` (TouchLayoutTest measures the note editor toolbar at 44 px targets, AccessibleShellSizingTest
measures the shell's minimum width, NoteEditorTest is the changed file, NoteGridTest/LaneReadoutTest/CanvasKeyboardTest
are the lane and keyboard neighbours).

## Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1   EXIT=0
```

```
feature-check kads-gui-1201-main-velocity-d-val3-697aa92bb98f (base 697aa92bb, 3 changed files; logs in .../logs/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## GUI evidence (the change is under `src/gui`)

The GUI harness for this panel, driven over the control socket, is the repository's own
`tests/control-note-editor.py` (registered as ctest `ControlNoteEditor`):

```
cd <worktree> && QT_QPA_PLATFORM=offscreen python3 tests/control-note-editor.py build/zene <logs>/shots > logs/gui-driver-1.log 2>&1   EXIT=0
```

It ends `PASS: note editor control-surface driver (every check held)`. Its screenshot step drives the entry point that
was fixed — `window.note_editor_set {clip, tool: draw, lane: velocity, ghosts, fit}` (the product's path into
`NoteEditor::setLane`) — and then captures the window with the product's own `window.screenshot`:

- `logs/shots/note-editor-edit-view.png`, 1600x1000, sha256 `acd39e6a91a79def4624a876bf42cdba848b06c209649334524e331fbe560270`
  — the lane chooser at the bottom left of the note editor reads **Velocity** in full (it starts on that lane), where
  the sweep's `0003-after.png` read `Velocit`.

A second, wider case, to show the same box with the longest note-lane name, driven the same way
(`window.note_editor_set {lane: "release"}`) with the scratch driver `logs/release-lane-shot.py`
(`logs/gui-driver-2-release-lane.log` EXIT=0):

- `logs/shots/note-editor-release-lane.png`, 1600x1000, sha256 `d7658d45d50550ac78aef9ac6e1ebf7f1266bbef54ed9885be2944a527d11b87`
  — the chooser reads **Release velocity** in full, and the key column under it widened to the box (131 px), with the
  note area still laid out to the right of it.

## Registration

- `src/gui/noteeditor/NoteEditorToolbar.cpp` is already a fork file (`tests/fork-sources.txt:2546`); no manifest change
  was needed for it.
- `tests/src/gui/NoteEditorTest.cpp` is inherited and already listed in `tests/upstream-modifications.txt`; one line was
  added for this cluster's change to it (`tests/upstream-modifications.txt`, last line, reason given there).
- No new file was added to the repository, so no other registration applies. The report you are reading is a `.md`
  under `docs/`, which no scope manifest covers.

## Not verified, and limits

- Only the offscreen platform was measured. The two font-dependent numbers in this report (43 px for "Velocity" in the
  test environment, 44 px of room in the old box) come from the offscreen font; the sweep screenshot shows the same
  defect in the app's session font, where the name is a few pixels wider. The fix does not depend on either number: it
  asks the style for the width of whatever name and font it is given.
- No TSan on this box, and nothing here is threaded: the change is widget layout on the GUI thread.
- Accessible mode (44 px targets) was not re-screenshotted; the box's minimum height still comes from
  `tokens::targetSize()` and `AccessibleShellSizingTest` passes, but a wide lane name in accessible mode was not
  measured.
- The visual effect of the wider column for the longest controller names ("Bank select LSB (CC 32)", ~190 px) was not
  screenshotted; the two captures above cover the reported lane and the longest note lane.

## Other findings

- The sweep's note-editor toolbar screenshot shows the same defect in the *previous* report's "Other findings"
  (`docs/qwen-fixes-2026-10/cluster-gui-1129-session-b-accessible-mode-large-targets--34b5e30a245f.md:78`), which noted
  the clipped `Veloci` and did not fix it. This cluster is that follow-up; nothing else from that note is in scope here.
- `docs/050-features/Q050-141.md:32` records the lane box as a 0.5.0 touch target; its 44 px minimum height is
  untouched, only the width now follows the name.

## Self-check

Answers to `submit_check.py`'s five ASK items for a fix, in its order:

1. **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** 4b above:
   `TEST_RED_EXIT=1` on the reversed patch (`"Pressure" needs 49 px, the chooser draws 44`,
   `test-4-red-reverted.log`), `TEST_GREEN_EXIT=0` after re-applying it (`test-5-green-reapplied.log`), each with its
   own rebuild (`BUILD_RED_EXIT=0`, `BUILD_GREEN_EXIT=0`). `fix.patch` holds only the product file, so the test itself
   was identical in both runs.
2. **The test is deterministic: no wall-clock timing, sleeps or races.** No sleeps, timers or wall clock: Qt style and
   font-metric calls on widgets the fixture has already shown (`qWaitForWindowExposed`), plus one
   `QCoreApplication::processEvents()` after each index change so the layout has settled (the same idiom the existing
   test in this file uses at line 987). Nothing is threaded; the seam is the box's own geometry after its own signal
   path ran, and the values checked are Qt's `SC_ComboBoxEditField` width against `QFontMetrics::horizontalAdvance` of
   the name on screen.
3. **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent.** The hard-coded 84 px is gone from the file (one `kLaneBoxWidth` floor remains, named and commented);
   all three lane-change paths (`currentIndexChanged`, `setLane`, `setControllerLane` — the last one blocks the box's
   signals) reach the fit through `stateChanged`; the other `QComboBox` user in this editor (`m_gridBox`, in the toolbar
   row that sizes itself through `ShellOverflowRow`) is untouched, as is the toolbar's own width behaviour; the two
   existing tests that read the chooser (`NoteEditorTest::anyControllerNumberCanBeChosenFromTheLane`,
   `ControlNoteEditor`) still pass, as do the toolbar, keyboard, lane-readout and shell-sizing tests (the 8-test family
   above).
4. **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not
   hit other callers that legitimately exceed it.** No format, project or saved-state field was touched, so old projects
   load as before; the only limit added is a *floor* (84 px), which cannot reject anything: the width only ever grows to
   the name's own need. Undo is untouched (one honest step per edit, no new step). No control command was added or
   changed, so `ControlCommandsSnapshot` is unaffected; the command the harness drives, `window.note_editor_set`, is
   unchanged.
5. **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract.** Not
   applicable: the verdict is FIXED, and the code that shows the defect is quoted above
   (`src/gui/noteeditor/NoteEditorToolbar.cpp:348` as filed — `m_laneBox->setFixedWidth(84)` — with the 40 px the
   style's frame, padding and arrow take out of it).

Also checked, from the completion list: **registration and gates** — `feature_check.py` RESULT: PASS, exit 0 (table
above), and the two changed files are registered as described under Registration, both list files ending with a
newline; **realtime** — no process, render or play-handle code is in the diff, so nothing on the audio thread
allocates, locks, waits, logs or emits a signal as a result; **not verified** — the limits listed under "Not verified,
and limits" above (session-font pixel numbers, accessible mode, the longest controller names).
