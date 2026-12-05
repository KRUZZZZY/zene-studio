FIXED

# Cluster gui-1201-session-notes-d-pr1 - the Note Editor's key column showed no pitch label

## Verdict and what was real

REAL, in two parts: the missing fallback label (round 1) and the viewport boundary that suppressed it again
(round 2, the review's finding).

Round 1, at this branch's base (`e7d694fc07`), the key column's label painter dropped every name that was not
a C once the rows were shorter than 16 px:

- `src/gui/noteeditor/NoteEditorParts.cpp:109` (base): `if (name.isEmpty() && !c && m_state.grid.rowHeight() < 16) { return; }`
  - `c` is `key % 12 == 0`, so at 14 px rows (the default, `include/NoteGrid.h:180`) only C rows reached
    `drawText`.
- `NoteGrid::rebuildRows` (`src/gui/noteeditor/NoteGrid.cpp:195-216`) shrinks the row list to the fold, so a
  fold whose pitch classes exclude C (`NoteFold::Scale` on D major, or `Fold to used keys` over D/F#/A) shows
  dozens of rows and not one C. The notes keep their names (`NoteCanvasGestures.cpp:275-281`), the key strip
  had none.

## Round 2: the boundary the review found

The round-1 fallback added `NoteKeyboardView::referenceRow`, which asked "does any row on screen name itself?"
over `paintEvent`'s paint range `[firstRow, lastRow]`. That range deliberately includes two rows that are not
really on screen:

- a row cut by the top edge (`row * rowHeight - scrollY < 0`), and
- a row that starts exactly at the bottom edge: `lastRow = min(rowCount - 1, (height + scrollY) / rowHeight)`,
  so a row with `top == height()` is in the range.

A C row in either place returned `-1` ("a row names itself") and suppressed the fallback, while no name was
visible anywhere in the strip - the finding the review filed at
`src/gui/noteeditor/NoteEditorParts.cpp:115` ("a C row exactly below the viewport was counted as visible"). It
is real: a row at `top == height()` paints no glyph at all, and a row cut by an edge keeps only the middle of
its row rect, where its text is centred.

Reproduced this session with the product code at its round-1 state (fallback present, clipped-row rule
removed): the original slot passes and the boundary slot fails,
`FAIL! : NoteEditorTest::anOffscreenCDoesNotHideTheKeyReference() 'inkPixels(image, labelBand(image, 71)) > 0'
returned FALSE. (an offscreen C must not suppress the visible reference)` (`logs/test-8-round1-only.log`,
EXIT 1). Against the base product code both slots fail (`logs/test-2-red.log`, EXIT 8).

## Fix (at the cause)

- `src/gui/noteeditor/NoteEditorParts.cpp:115-116`: `referenceRow` now skips a row that is not shown whole
  (`top < 0 || top + rowHeight > height()`) before it may count as "a row names itself". Only fully shown rows
  can suppress the fallback, and the fallback itself is the first fully shown row
  (`(scrollY + rowHeight - 1) / rowHeight`, clamped), so a clipped row is never the reference either.
- `src/gui/noteeditor/NoteEditorParts.cpp:53-56,89,102,109-125`: the 16 px threshold is named
  (`kNameEveryKeyRowHeight`), `paintEvent` computes the reference row once per paint and passes
  `row == reference` to `paintLabel`, which draws the reference row in addition to the rows it drew before.
  The pen rule is untouched, so the reference reads in `pal.textMuted` like every other non-C name.
- `include/NoteEditorParts.h:69-72`: the two private declarations and their comments state the rule ("no fully
  shown row names itself"); declaration and definition changed together and every target that includes the
  header was rebuilt.
- `docs/NOTE-EDITOR.md:179-184`: §4 states it for users, including that a row clipped by an edge does not
  count, since its own label can fall outside the column.

Nothing else changes: rows taller than 16 px name every key as before, a C row is still named below 16 px, the
drum view's named keys are still named (and get no extra label), the accent marks, hit tests, auditioning,
wheel and drag handling are untouched. No command, schema, undo class, save format or engine code changed; the
diff is one GUI painter, its header and the doc line that describes them.

## Regression tests

`tests/src/gui/NoteEditorTest.cpp`, two slots that render the real widget with `QWidget::grab()`:

| Slot | Line | What it holds |
|---|---|---|
| `theKeyColumnNamesARowWhenNoCIsOnScreen` | 532-557 | at 14 px rows: C5's row IS named (the probe's own control - the detector reads a label when one is drawn); D major folded through the toolbar's own **Fold to scale** button (no C row at all) names the first row shown whole and no other row; at 24 px the same row is named again |
| `anOffscreenCDoesNotHideTheKeyReference` | 559-570 | the boundary: 14 px rows, the strip resized to exactly 11 rows and scrolled so C5 sits at `y == height()` (`QCOMPARE(g.yOfKey(60), keyboard->height())`), then key 71's row - the first shown whole - must carry the name |
| `inkPixels(image, band)` | 83-107 | pixels of a band that differ from the colour filling most of it - a label's glyphs, and zero when the row painted none |
| `labelBand(image, key)` | 1307-1312 | where a row's name is painted: right of the scale mark (6 px at most), inside the row's own fill |
| `foldToDMajorFromTheToolbar()` | 1291-1302 | sets the grid's scale context to D major (the call the toolbar's scale menu makes from `scale.get_state`) and clicks the toolbar's "Fold to scale" button - the user's path, not `setFold` |
| `firstWhiteKeyBelow(g, row)` | 1315-1324 | the plain row the first slot proves stays unlabelled; only a white row is filled with one colour across the band, so its ink is a label and nothing else |

The oracle is the rendered frame: no wall clock, no sleep, no event-loop wait. `grab()` paints synchronously
and every state change (`setScrollY`, `setRowHeight`, the fold button, the resize plus `emit stateChanged()`)
is applied before the grab.

## Commands and exit codes - round 2 (this session)

| Step | Command | EXIT |
|---|---|---|
| product diff vs the branch base exported | `git diff e7d694fc07 -- src/gui/noteeditor/NoteEditorParts.cpp include/NoteEditorParts.h > logs/fix.patch` - `logs/fix.patch` (78 lines) | 0 |
| reverse it (checked, then applied) | `git apply -R --check logs/fix.patch` / `git apply -R logs/fix.patch` | 0 / 0 (product files then identical to `e7d694fc07`: empty `git diff --stat`) |
| RED build (base product code, test + app) | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-1-red.log` | 0 |
| RED test | `ctest -R '^NoteEditorTest$' --output-on-failure` (cwd `build/tests`) - `logs/test-2-red.log` | 8 (both slots FAIL: 53 passed, 2 failed) |
| RED GUI harness (`before`) | `QT_QPA_PLATFORM=offscreen python3 logs/gui-shot.py build/zene logs/cluster-gui-1201-key-column-before.png <worktree>` - `logs/gui-shot-3-before.log` | 0 (4/4 checks; strip empty of names) |
| restore the fix | `git apply logs/fix.patch` | 0 |
| GREEN build (test) | `cmake --build build --target NoteEditorTest -j4` - `logs/build-4-green.log` | 0 |
| GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-5-green.log` | 0 |
| GREEN, both slots alone | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest theKeyColumnNamesARowWhenNoCIsOnScreen anOffscreenCDoesNotHideTheKeyReference` - `logs/test-6-slots-green.log` | 0 (4 passed, 0 failed, 0 skipped) |
| round-1-only build (the clipped-row rule removed, fallback kept) | `cmake --build build --target NoteEditorTest -j4` - `logs/build-7-round1-only.log` | 0 |
| round-1-only slots - the review's finding | the slot command above - `logs/test-8-round1-only.log` | 1 (original slot PASS, boundary slot FAIL) |
| final build (fix restored, app too) | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-9-green-restored.log` | 0 |
| final test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-10-green-final.log` | 0 |
| GUI harness, after | `QT_QPA_PLATFORM=offscreen python3 logs/gui-shot.py build/zene logs/cluster-gui-1201-key-column.png <worktree>` - `logs/gui-shot-11-after.log` | 0 (4/4 checks) |
| family build (header consumers) | `cmake --build build --target NoteEditorFlTest NoteEditorStepInputTest CanvasKeyboardTest NoteGridTest StepGridPanelTest StepGridFillTest LaneReadoutTest PianoRollBenchmarkTest PanelShortcutsTest AccessibilityWalkTest DesignTokensTest TouchLayoutTest -j4` - `logs/build-12-family.log` | 0 |
| family test | `ctest -R '^(NoteEditorTest\|NoteEditorFlTest\|NoteEditorStepInputTest\|CanvasKeyboardTest\|NoteGridTest\|StepGridPanelTest\|StepGridFillTest\|LaneReadoutTest\|PianoRollBenchmarkTest\|PanelShortcutsTest\|AccessibilityWalkTest\|DesignTokensTest\|TouchLayoutTest)$' --output-on-failure` - `logs/test-13-family.log` | 0 (13/13) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check-14 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `logs/gates-14.log` | 0 (8/8 rows PASS) |

Screenshots (1600x1000 PNG written by the control socket's `window.screenshot`, both from this session):

- after (`logs/cluster-gui-1201-key-column.png`, 144024 bytes) sha256
  `1dfb8f23fcebbc8b286f30fca60fb86589020108d9d6342bc8c16873581ce1b3` - the note editor folded to D major at
  `row_height: 14`, `rows: 75`, visible keys `top_key: 91` to `bottom_key: 47`: the key strip names `F#7` on
  its first whole row and stays quiet below, and the note keeps its own name.
- before, product change reversed (`logs/cluster-gui-1201-key-column-before.png`, 143653 bytes) sha256
  `157d1996c74dc8c543085608e0cd71c1adeb5103714e237b19fa3cb4e642a83d` - the same scene and the same state
  (`row_height: 14`, `rows: 75`, `top_key: 91`, `bottom_key: 47`), with no name anywhere in the strip.
- The two images differ in exactly one region, `x 248-265, y 181-188`: the reference name the fix draws in the
  key column (measured with a per-pixel diff this session). Every other pixel is identical.

The harness (`logs/gui-shot.py`) starts the real `build/zene` with `--control-socket` through
`tests/control_socket_harness.py` and drives only registered commands: `window.set_view {view: edit}`,
`track.add`, `clip.add`, `window.note_editor_set {clip}` (an empty clip fits the 14 px default), `note.add`
keys 62/66/69, `scale.root_set {root: D}`, `scale.set {scale: Major}`, `window.note_editor_set {fold: scale}`
(the command the toolbar's Fold button sets, without `clip` so the rows are not re-fit over the notes), a
bounded poll of the editor's own state, then `window.screenshot`. Its four checks (fold, `row_height == 14`,
the 75 D-major rows, the visible key range) are printed with the state it read. It is evidence, not a ctest.

## Round 1 evidence (previous session; logs in the `.r1` log folder)

RED, product change not yet written: `logs/test-8-red.log` EXIT 8 (`no row of the key column is named: G10
(the top row) and E10 are both blank`). GREEN: `logs/test-10-green.log` EXIT 0, both slots
`logs/test-11-slots-green.log` EXIT 0. 4b: reverse EXIT 0, RED `logs/test-18-red-reverted.log` EXIT 8,
restore EXIT 0, GREEN `logs/test-21-green-restored.log` EXIT 0. Family 13/13, gates 8/8. The same screenshot
pair (identical sha256 to this session's `before`, and the same `F#7` label after).

## Test matrix

| Path | Case | Where it is held |
|---|---|---|
| normal | 14 px rows with a C on screen: the C row is named, others are not | `theKeyColumnNamesARowWhenNoCIsOnScreen`, first assertion (the probe's control), and the existing `theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys` |
| failure | 14 px rows, D-major fold, no C row anywhere: nothing used to be named | the same slot's second assertion - the RED run (`logs/test-2-red.log`) |
| boundary | a C row exactly at `y == height()`: it must not count as visible | `anOffscreenCDoesNotHideTheKeyReference`; fails with the fallback alone (`logs/test-8-round1-only.log`) |
| reconfiguration | row height 14 → 24 px and fold none → scale through the toolbar button | the first slot's last assertion and `foldToDMajorFromTheToolbar()`; `foldingChangesTheRowsNotTheNotes` still holds the fold's row counts |
| exhaustion / empty | no rows at all (an empty fold falls back to all 128 keys) | `referenceRow`'s `lastRow < firstRow` guard; `aDeletedClipLeavesAnEmptyEditorThatStillPaints` and `openingAnEmptyClipFallsBackToTheDefaultKey` |
| audio thread | not applicable: `paintEvent`/`paintLabel`/`referenceRow` run on the GUI thread and touch no engine state | self-check bullet below |
| platform | Qt 5.15 and MSVC: `std::clamp`, `QImage::pixel`, `QHash` only, no Qt-6-only API or POSIX path | self-check bullet below |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  this session twice over: the whole product change reversed gives `logs/test-2-red.log` EXIT 8 (both slots),
  and the round-1-only state - the fallback without the clipped-row rule - gives
  `logs/test-8-round1-only.log` EXIT 1 with the boundary slot alone failing, which is the review's finding
  reproduced. Restored: `logs/test-10-green-final.log` EXIT 0 and `logs/test-6-slots-green.log` EXIT 0 (4
  passed, 0 skipped). Every `git apply` and `git apply -R` above exited 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The oracle is the pixels the widget
  paints. `QWidget::grab()` renders synchronously on the test's own thread; the boundary slot injects its two
  inputs instead of waiting for them - `NoteGrid::setScrollY(rowOfKey(71) * 14)` and
  `keyboard->resize(width, 11 * 14)` - and asserts the resulting geometry (`g.yOfKey(60) == keyboard->height()`)
  before the grab, so the C row is at the edge by construction. The first slot folds through the toolbar
  button's own click and sets the scale context through `NoteGrid::setScaleMask` (the call the toolbar makes
  from `scale.get_state`). The probe band is derived from the grid (`yOfKey`, `rowHeight`) and the scale
  mark's own width, not from a hard-coded pixel.
- **The fix is at the cause and complete: every caller and sibling checked.** `referenceRow`'s only caller is
  `NoteEditorParts.cpp:89`; it and `paintLabel` are declared/defined together (`include/NoteEditorParts.h:69-72`)
  and every target that includes the header was rebuilt (the 13-test family plus `zene`,
  `logs/build-12-family.log`, `logs/build-9-green-restored.log`). The rule is now consistent in all three
  places that state it: the guarded scan and the anchor (`NoteEditorParts.cpp:112-124`), the header contract
  and `docs/NOTE-EDITOR.md:179-184`. The other key column in the fork, the pattern editor's
  `StepGridCanvas::paintRows` (`src/gui/noteeditor/StepGridCanvas.cpp:82-99`), names every row with no height
  rule, so there is no sibling to keep consistent; the note canvas's labels
  (`NoteCanvasGestures.cpp:275-281`) and the drum view's named keys are untouched, and a visible named key
  still suppresses the extra reference row.
- **No collateral damage.** Nothing serialised changed: no model, save format, command id, schema or undo
  class, and no command was added. A project saved under the old build loads and repaints identically; an
  unfurled 14 px view with a C on screen paints exactly as before; a view whose rows are too few to fill the
  widget still names the first whole row. No limit or check was added. Thirteen neighbouring GUI test
  binaries pass (`logs/test-13-family.log`, EXIT 0) and all eight gates pass (`logs/gates-14.log`, EXIT 0). No
  sibling command family is affected: no `ControlCommands*`, `ControlReversibilityTable` or `ControlRegistry`
  file is in the diff.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict, so nothing to cite; the base code was read with
  `git show e7d694fc0:src/gui/noteeditor/NoteEditorParts.cpp`.
- **Registration:** the changed test file `tests/src/gui/NoteEditorTest.cpp` is inherited and declared on the
  last line of `tests/upstream-modifications.txt` with its reason; the two product files are already fork
  sources (`tests/fork-sources.txt`) and no new file was added, so nothing else is registered. The
  `fork-sources` and `no-upstream-regression` gates pass (`logs/gates-14.log`, EXIT 0).
- **Audio thread, undo and commands:** the changed code is a `QWidget::paintEvent`, its label helper and the
  row-selection helper it calls - GUI thread only, no allocation on the audio path, no lock, no logging, no
  engine state read or written. No undo step is created or coalesced by painting, and no command was added, so
  `ControlCommandsSnapshot` and the reversibility classes are unchanged.
- **Qt 5.15 / MSVC portability:** the change uses `std::clamp` (`<algorithm>`, already included), `QRgb`,
  `QImage::pixel` and `QHash` in the test only; no Qt-6-only API, no POSIX path, no `windows.h` names.
- **The review's other notes.** `git status --porcelain` is empty on this branch; the only ignored paths are
  `build/` and `tests/__pycache__/`, and the CTest `Testing/` directories live inside the ignored `build/`
  tree, so nothing untracked is left behind. The log folder for this round
  (`...gui-1201-session-notes-d-pr1-e7d694fc07a6.r2/logs`) was write-probed before use and every log above was
  written there, so no review logs had to go under `build/`.

## Other findings (not changed here)

- `NoteCanvas::noteLabel` reads the track's key name for a note (`NoteCanvasGestures.cpp:275-281`), so a drum
  map's names appear on the notes as well as in the key column. That duplication is the existing behaviour the
  finding mentions ("labels appeared on notes only"); the sweep's control was the key column, so it stands.
- The pattern editor's step grid names every row at a fixed `CellHeight` with no height rule
  (`StepGridCanvas.cpp:82-99`). It has no short-row mode, so nothing there needs the reference row.
