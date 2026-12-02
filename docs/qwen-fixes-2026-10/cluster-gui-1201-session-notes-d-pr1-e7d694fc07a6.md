FIXED

# Cluster gui-1201-session-notes-d-pr1 - the Note Editor's key column showed no pitch label

## Verdict and what was real

REAL. At this branch's base (`e7d694fc07`), the key column's label painter dropped every name that was not
a C once the rows were shorter than 16 px, and the C-only rule was the *only* thing it ever named:

- `src/gui/noteeditor/NoteEditorParts.cpp:109` (base): `if (name.isEmpty() && !c && m_state.grid.rowHeight() < 16) { return; }`
  - `c` is `key % 12 == 0`, so at 14 px rows (the default, `include/NoteGrid.h:180`, `int m_rowHeight = 14;`)
    only C rows reached `drawText` below.
- The neighbouring rows of the same painter: `NoteEditorParts.cpp:95-99` (base) marked in-scale keys with an
  accent bar, so the strip was painted - it simply carried no name.
- The documented contract in `include/NoteEditorParts.h:67-69` (base) said "the key's note name on every C
  and wherever the rows are tall enough", which is exactly the rule that leaves a C-less screen nameless, and
  no test held the case.
- Why a C-less screen happens at 14 px: `NoteGrid::rebuildRows` (`src/gui/noteeditor/NoteGrid.cpp:195-216`)
  shrinks the row list to the fold (`NoteFold::Scale`/`Used`/`Drums`), so a fold whose pitch classes exclude C
  (`NoteFold::Scale` on D major, or `Fold to used keys` over notes on D/F#/A) shows dozens of rows and not one
  C. The notes keep their names (`NoteCanvas::noteLabel`, `src/gui/noteeditor/NoteCanvasGestures.cpp:275-281`),
  the key strip had none - the sweep's observation.

Reproduced through the renderer, not by reading: the RED run of the new test printed
`FAIL! : ... 'inkPixels(image, labelBand(image, top)) > 0' returned FALSE. (no row of the key column is named:
G10 (the top row) and E10 are both blank)` (`logs/test-8-red.log`, EXIT 8), and the real binary with the
product change reversed shows the strip empty of names while the note still reads `D5`
(`cluster-gui-1201-key-column-before.png`).

## Fix (at the cause)

- `src/gui/noteeditor/NoteEditorParts.cpp:53-56`: the 16 px threshold is named (`kNameEveryKeyRowHeight`)
  instead of being a literal in the guard, so the two places that depend on it cannot drift apart.
- `src/gui/noteeditor/NoteEditorParts.cpp:109-119`: `NoteKeyboardView::referenceRow` answers the row that
  carries the reference - `-1` when the rows are tall enough to name every key, and `-1` when a row on screen
  names itself anyway (a C row, or a key the track names through `key_names.*`, which is labelled at any row
  height). Otherwise it is the first row shown whole (`(scrollY + rowH - 1) / rowH`, clamped to the visible
  rows), so a row cut by the top edge never carries half a glyph.
- `src/gui/noteeditor/NoteEditorParts.cpp:89,102,123-129`: the painter computes that row once per paint and
  passes `row == reference` to `paintLabel`, which now draws the reference row in addition to the rows it drew
  before. The pen rule is untouched, so the reference row reads in `pal.textMuted` like every other non-C name.
- `include/NoteEditorParts.h:66-72`: the two private declarations and their comments say what the painter does
  now (declaration and definition changed together; every target that includes the header was rebuilt).
- `docs/NOTE-EDITOR.md:179-183`: the contract §4 states the rule, so the doc and the painter agree.

Nothing else changes: rows taller than 16 px name every key as before, a C row is still named below 16 px, the
drum view's named keys are still named (and get no extra label), the accent marks, hit tests, auditioning,
wheel and drag handling are untouched. No command, schema, undo class, save format or engine code changed; the
diff is one GUI painter, its header and the doc line that describes them.

## Regression test

`tests/src/gui/NoteEditorTest.cpp`, one slot that renders the real widget with `QWidget::grab()`:

| Piece | Line | What it holds |
|---|---|---|
| `theKeyColumnNamesARowWhenNoCIsOnScreen` | 532-557 | at 14 px rows: C5's row IS named (the probe's own control - the detector reads a label when one is drawn); D major folded through the toolbar's own **Fold to scale** button (no C row at all) names the first row shown whole and no other row; at 24 px the same row is named again |
| `inkPixels(image, band)` | 83-107 | pixels of a band that differ from the colour filling most of it - a label's glyphs, and zero when the row painted none |
| `labelBand(image, key)` | 1307-1312 | where a row's name is painted: right of the scale mark (6 px at most), inside the row's own fill |
| `foldToDMajorFromTheToolbar()` | 1291-1302 | sets the grid's scale context to D major (the call the toolbar's scale menu makes from `scale.get_state`) and **clicks the toolbar's "Fold to scale" button** - the user's path, not `setFold` |
| `firstWhiteKeyBelow(g, row)` | 1315-1324 | the plain row the test proves stays unlabelled; only a white row is filled with one colour across the band, so its ink is a label and nothing else |

The oracle is the rendered frame: no wall clock, no sleep, no event-loop wait. `grab()` paints synchronously
and both state changes (`setScrollY`, `setRowHeight`) are followed by `emit stateChanged()`, the editor's own
repaint trigger, before the grab.

## Commands and exit codes (logs in the run's log folder)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target NoteEditorTest -j4` - `logs/build-7-red.log` | 0 |
| RED test (test only, no product change) | `ctest -R '^NoteEditorTest$' --output-on-failure` (cwd `build/tests`) - `logs/test-8-red.log` | 8 (the new slot FAILS: no row is named) |
| GREEN build | `cmake --build build --target NoteEditorTest -j4` - `logs/build-9-green.log` | 0 |
| GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-10-green.log` | 0 |
| GREEN, the new slot alone | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest theKeyColumnNamesARowWhenNoCIsOnScreen theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys` - `logs/test-11-slots-green.log` | 0 (4 passed, 0 failed, 0 skipped) |
| family build (header consumers) | `cmake --build build --target NoteEditorFlTest NoteEditorStepInputTest CanvasKeyboardTest NoteGridTest StepGridPanelTest StepGridFillTest LaneReadoutTest PianoRollBenchmarkTest PanelShortcutsTest AccessibilityWalkTest DesignTokensTest TouchLayoutTest -j4` - `logs/build-12-family.log` | 0 |
| family test | `ctest -R '^(NoteEditorTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|CanvasKeyboardTest\|NoteGridTest\|StepGridPanelTest\|StepGridFillTest\|LaneReadoutTest\|PianoRollBenchmarkTest\|PanelShortcutsTest\|AccessibilityWalkTest\|DesignTokensTest\|TouchLayoutTest)$' --output-on-failure` - `logs/test-13-family.log` | 0 (13/13) |
| zene (GUI harness) build | `cmake --build build --target zene -j4` - `logs/build-14-zene-fixed.log` | 0 |
| GUI harness, after | `QT_QPA_PLATFORM=offscreen python3 logs/gui-shot.py build/zene logs/cluster-gui-1201-key-column.png <worktree>` - `logs/gui-shot-16-after.log` | 0 (4/4 checks) |
| GUI harness, first attempt (kept: it is why the fold names no clip) | the same command - `logs/gui-shot-15-after.log` | 1 (`row_height=32`: folding with `clip` re-opened it and re-fit the rows, so the harness now folds without it) |
| 4b export the product diff | `git diff -- src/gui/noteeditor/NoteEditorParts.cpp include/NoteEditorParts.h > logs/fix.patch` | 0 |
| 4b reverse it | `git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-17-red-reverted.log` | 0 |
| 4b RED test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-18-red-reverted.log` | 8 (same slot, same message) |
| 4b RED GUI harness (`before`) | `python3 logs/gui-shot.py build/zene logs/cluster-gui-1201-key-column-before.png <worktree>` - `logs/gui-shot-19-before.log` | 0 (4/4 checks; the strip is empty of names) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-20-green-restored.log` | 0 |
| 4b GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-21-green-restored.log` | 0 |
| 4b GREEN GUI harness (`after`) | `python3 logs/gui-shot.py build/zene logs/cluster-gui-1201-key-column.png <worktree>` - `logs/gui-shot-22-after-restored.log` | 0 (4/4 checks; `F#7` on the first whole row) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-24 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `logs/gates-24.log` | 0 (8/8 rows PASS) |
| gates, after the registration line and the doc | the same command - `logs/gates-28.log` | 0 (8/8 rows PASS) |

Screenshots (1600x1000 PNG written by the control socket's `window.screenshot`):

- after (`logs/cluster-gui-1201-key-column.png`, 144198 bytes) sha256
  `3694a5e2768da85920e6b09569f38cdd792e2816f6909787035d1fced6db92be` - the note editor folded to D major at
  `row_height: 14`, `rows: 75`, visible keys `top_key: 91` to `bottom_key: 47`: the key strip names `F#7` on
  its first whole row and stays quiet below, and the note keeps its `D5`.
- before, product change reversed (`logs/cluster-gui-1201-key-column-before.png`, 143653 bytes) sha256
  `157d1996c74dc8c543085608e0cd71c1adeb5103714e237b19fa3cb4e642a83d` - the same scene with the same state
  (`row_height: 14`, `rows: 75`, `top_key: 91`, `bottom_key: 47`) and no name anywhere in the strip.
- The two images differ inside exactly three small regions: `x 248-265, y 181-188` - the `F#7` name this
  fix draws in the key column - and `x 796-825, y 56-71`, the note area's own `C/B` readout, which shows a
  random percentage (`2%` in the before run, `3%` in the after run) and has nothing to do with this change.
  Every other pixel of the window is identical between the two builds.

## Test matrix

| Path | Case | Where it is held |
|---|---|---|
| normal | 14 px rows with a C on screen: the C row is named, other rows are not | `theKeyColumnNamesARowWhenNoCIsOnScreen`, first assertion (`qPrintable`/`inkPixels` control), and the existing `theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys` |
| failure | 14 px rows, D-major fold, no C row anywhere: nothing used to be named | the same slot's second assertion - the RED run (`logs/test-18-red-reverted.log`) |
| reconfiguration | row height 14 → 24 px and fold none → scale through the toolbar button | the same slot's last assertion and `foldToDMajorFromTheToolbar()`; `foldingChangesTheRowsNotTheNotes` still holds the fold's row counts |
| exhaustion / empty | no rows at all (an empty fold falls back to all 128 keys) | `referenceRow`'s `lastRow < firstRow` guard; `aDeletedClipLeavesAnEmptyEditorThatStillPaints` and `openingAnEmptyClipFallsBackToTheDefaultKey` |
| audio thread | not applicable: `paintEvent`/`paintLabel` run on the GUI thread and touch no engine state | self-check bullet below |
| platform | Qt 5.15 and MSVC: `std::clamp`, `QImage::pixel`, `QHash` only, no Qt-6-only API or POSIX path | self-check bullet below |

The harness (`logs/gui-shot.py`) starts the real `build/zene` with `--control-socket` through
`tests/control_socket_harness.py` and drives only registered commands: `window.set_view {view: edit}`,
`track.add`, `clip.add`, `window.note_editor_set {clip}` (an empty clip fits the 14 px default), `note.add`
keys 62/66/69, `scale.root_set {root: D}`, `scale.set {scale: Major}`, `window.note_editor_set {fold: scale}`
(the command the toolbar's Fold button sets, without `clip` so the rows are not re-fit over the notes), a
bounded poll of the editor's own state, then `window.screenshot`. Its checks (fold, `row_height == 14`, the 75
D-major rows, the visible key range) are printed with the state it read. It is evidence, not a ctest.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  twice: before any product edit (`logs/test-8-red.log`, EXIT 8) and through the 4b round trip
  (`logs/test-18-red-reverted.log`, EXIT 8, `'inkPixels(image, labelBand(image, top)) > 0' returned FALSE.
  (no row of the key column is named: G10 (the top row) and E10 are both blank)`); restored,
  `logs/test-21-green-restored.log` EXIT 0 and `logs/test-11-slots-green.log` EXIT 0 (4 passed, 0 skipped).
  The patch export, the reverse and the re-apply all exited 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The oracle is the pixels the widget
  paints: `QWidget::grab()` renders synchronously on the test's own thread; the fold is the toolbar button's
  own click, the scale context is set through `NoteGrid::setScaleMask` (the call the toolbar makes from
  `scale.get_state`), the row height and the scroll are set directly and followed by `emit stateChanged()`
  before each grab. The probe band is derived from the grid (`yOfKey`, `rowHeight`) and the scale mark's own
  width (6 px), not from a hard-coded pixel.
- **The fix is at the cause and complete: every caller and sibling checked.** `paintLabel` has one caller
  (`NoteEditorParts.cpp:102`) and both it and `referenceRow` are declared/defined together in
  `include/NoteEditorParts.h:66-72`; every target that includes the header was rebuilt (the 13-test family
  plus `zene`, `logs/build-12-family.log`, `logs/build-14-zene-fixed.log`). The other key column in the fork,
  the pattern editor's `StepGridCanvas::paintRows` (`src/gui/noteeditor/StepGridCanvas.cpp:82-99`), names
  every row with no height rule, so there is no sibling to keep consistent. The note canvas's own labels
  (`NoteCanvasGestures.cpp:275-281`), the drum view's named keys and the accent marks are untouched; a named
  key visible on screen suppresses the extra reference row, so the drum view gains no clutter.
- **No collateral damage.** Nothing serialised changed: no model, save format, command id, schema or undo
  class, and no command was added. The reference row is only chosen when `rowHeight < 16` and no visible row
  names itself, so an unfurled 14 px view with a C on screen (the common case) paints exactly as before, and
  a project saved under the old build loads and repaints identically. No limit or check was added. Thirteen
  neighbouring GUI test binaries pass (`logs/test-13-family.log`, EXIT 0) and all eight gates pass
  (`logs/gates-24.log`, EXIT 0). No sibling command family is affected: no `ControlCommands*`,
  `ControlReversibilityTable` or `ControlRegistry` file is in the diff.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict, so nothing to cite; the base code quoted above was read
  with `git show e7d694fc0:src/gui/noteeditor/NoteEditorParts.cpp`.
- **Registration:** the changed test file `tests/src/gui/NoteEditorTest.cpp` is inherited, so the change is
  declared on the last line of `tests/upstream-modifications.txt` with its reason; the two product files are
  already fork sources (`tests/fork-sources.txt`) and no new file was added, so nothing else is registered.
  The `fork-sources` and `no-upstream-regression` gates pass with it (`logs/gates-28.log`, EXIT 0).
- **Audio thread, undo and commands:** the changed code is a `QWidget::paintEvent` and its label helper - it
  runs on the GUI thread only, allocates nothing on the audio path, takes no lock, logs nothing, and neither
  reads nor writes any engine state. No undo step is created or coalesced by painting, and no command was
  added, so `ControlCommandsSnapshot` and the reversibility classes are unchanged.
- **Qt 5.15 / MSVC portability:** the change uses `std::clamp` (`<algorithm>`, already included), `QRgb`,
  `QImage::pixel` and `QHash` in the test only; no Qt-6-only API, no POSIX path, no `windows.h` names.

## Other findings (not changed here)

- `NoteCanvas::noteLabel` reads the track's key name for a note (`NoteCanvasGestures.cpp:275-281`), so a drum
  map's names appear on the notes as well as in the key column. That duplication is the existing behaviour the
  finding mentions ("labels appeared on notes only"); the sweep's control was the key column, so it stands.
- The pattern editor's step grid names every row at a fixed `CellHeight` with no height rule
  (`StepGridCanvas.cpp:82-99`). It has no short-row mode, so nothing there needs the reference row.
