FIXED

# Cluster gui-1129 - Scale highlighting did not distinguish the root row

## Verdict and what was real

REAL. The piano-roll row painter gave every in-scale key the same fill and never read the tonic the
grid was already carrying. At this branch's base (`34b5e30a2`):

- `src/gui/noteeditor/NoteCanvas.cpp:298` (base): `if (m_state.highlightScale && g.inScale(key)) { fill = pal.scaleRow; }`
  - one condition, no root test, so C5 and the in-scale B4/D5/E5 were painted the same colour.
- `include/NoteGrid.h:95-97`: `void setScaleMask(const std::array<bool, 12>& mask, int root);` /
  `int scaleRoot() const { return m_scaleRoot; }`, written at `src/gui/noteeditor/NoteGrid.cpp:114-118`
  from `scale.get_state`'s root (`src/gui/noteeditor/NoteEditorToolbar.cpp:407`). The value existed; the
  painting path above ignored it.
- Sibling of the same marker: `src/gui/noteeditor/NoteEditorParts.cpp:92` (base) marked every in-scale
  key with the same 3 px accent bar, again with no root test.
- The documented contract in `docs/NOTE-EDITOR.md:175-176` (base) said only "rows in the scale ... are
  tinted, and the key column marks them with an accent bar", which is why no test held the distinction.

Reproduced through the renderer, not by reading: the RED run of the new test printed
`'root != third' returned FALSE. (C5 (#151c1d) must not look like the in-scale E5 (#151c1d))`
(`logs/test-red-1.log`), and the GUI harness driven against the real binary with the product change
reversed shows C5's row exactly like E5's (`cluster-gui-1129-window-before.png`, rows `top_key=68
bottom_key=56`). That is the sweep's observation, at the pixel.

## Fix (at the cause, plus the sibling that paints the same rows)

- `src/gui/noteeditor/NoteCanvas.cpp:91-101`: `scaleRowFill(pal, root)` - the other in-scale rows keep
  `pal.scaleRow`; the tonic's row is mixed 35 % of the way from `scaleRow` to `accent`. Both are theme
  roles, so the distinction follows the dark, light and high-contrast palettes instead of hard-coding a
  second colour, and no palette role, token list or `theme.set_token` surface changed.
- `src/gui/noteeditor/NoteCanvas.cpp:310`: the row painter passes `key % 12 == g.scaleRoot()`, inside the
  existing `highlightScale && inScale(key)` guard - so with no scale set (empty mask) and for keys outside
  the scale nothing changes.
- `src/gui/noteeditor/NoteEditorParts.cpp:53-56,95-99`: the key column's accent mark is `kScaleMark` (3 px,
  unchanged) for in-scale keys and twice as wide for the tonic, so the two halves of the piano roll agree.
- `docs/NOTE-EDITOR.md:175-177`: the contract now states the tonic reads stronger in both halves.

No command was added and no command file, schema, undo class, save format or engine code changed; the diff
is two GUI painters and the doc line that describes them.

## Regression test

`tests/src/gui/NoteEditorTest.cpp` (the existing note-editor GUI test file), two slots that render the
real widgets with `QWidget::grab()` and compare painted pixels:

| Slot | Line | What it holds |
|---|---|---|
| `theScaleHighlightMarksTheRootRowDifferently` | 445-463 | C major in the grid's scale context: the root row (key 60, C5) differs from the in-scale key 64 (E5) **and** from the out-of-scale key 61 (C#5); an in-scale row is still tinted against the out-of-scale one |
| `theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys` | 465-480 | both keys carry the shared mark at column 1; only the tonic's reaches column 4 (`kKeyBarProbe`) |

Helpers: `rowColour(image, key, x)` (tests/src/gui/NoteEditorTest.cpp:1108-1113) and
`highlightCMajorFrom(key)` (:1115-1123), which sets the C-major mask with `NoteGrid::setScaleMask` - the
same call the toolbar makes from `scale.get_state` - and scrolls the row into view.

The oracle is the rendered frame: no wall clock, no sleep, no event-loop wait. `grab()` paints
synchronously and `emit stateChanged()` before it is the editor's own repaint trigger.

## Commands and exit codes (logs in the run's log folder)

| Step | Command | EXIT |
|---|---|---|
| first RED build | `cmake --build build --target NoteEditorTest -j4` - `logs/build-red-1.log` | 2 (my test's unused variable; `-Werror`) |
| RED build | `cmake --build build --target NoteEditorTest -j4` - `logs/build-red-2.log` | 0 |
| RED test | `ctest -R '^NoteEditorTest$' --output-on-failure` (cwd `build/tests`) - `logs/test-red-1.log` | 8 (both new slots FAIL: C5 `#151c1d` == E5 `#151c1d`) |
| GREEN build | `cmake --build build --target NoteEditorTest -j4` - `logs/build-green-1.log` | 0 |
| GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-green-1.log` | 0 |
| GREEN, the two slots alone | `QT_QPA_PLATFORM=offscreen ./NoteEditorTest theScaleHighlightMarksTheRootRowDifferently theKeyColumnMarksTheRootKeyMoreStronglyThanTheOtherScaleKeys` - `logs/test-green-2-two-slots.log` | 0 (4 passed, 0 failed) |
| family build | `cmake --build build --target DesignTokensTest NoteGridTest StepGridPanelTest StepGridFillTest CanvasKeyboardTest LaneReadoutTest NoteEditorFlTest NoteEditorStepInputTest AccessibilityWalkTest PanelShortcutsTest PianoRollBenchmarkTest -j4` - `logs/build-family-1.log` | 0 |
| family test | `ctest -R '^(NoteEditorTest\|NoteEditorFlTest\|LaneReadoutTest\|CanvasKeyboardTest\|NoteGridTest\|PanelShortcutsTest\|PianoRollBenchmarkTest\|NoteEditorStepInputTest\|DesignTokensTest\|StepGridPanelTest\|StepGridFillTest\|AccessibilityWalkTest)$' --output-on-failure` - `logs/test-family-2.log` | 0 (12/12) |
| zene (GUI harness) build | `cmake --build build --target zene -j4` - `logs/build-zene-1.log` | 0 |
| GUI harness, after | `QT_QPA_PLATFORM=offscreen python3 logs/gui-shot.py build/zene logs/cluster-gui-1129-window.png after` - `logs/gui-screenshot-2.log` | 0 (11/11 checks) |
| 4b export the product diff | `git diff -- src/gui/noteeditor/NoteCanvas.cpp src/gui/noteeditor/NoteEditorParts.cpp > logs/fix.patch` | 0 |
| 4b reverse it | `git apply -R logs/fix.patch` | 0 |
| 4b RED build | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-red-3.log` | 0 |
| 4b RED test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-red-3.log` | 8 (both slots FAIL, same messages) |
| 4b RED GUI harness | `... gui-shot.py build/zene logs/cluster-gui-1129-window-before.png before` - `logs/gui-screenshot-3-before.log` | 0 (11/11 checks; the picture shows the gap) |
| 4b restore | `git apply logs/fix.patch` | 0 |
| 4b GREEN build | `cmake --build build --target NoteEditorTest zene -j4` - `logs/build-green-4.log` | 0 |
| 4b GREEN test | `ctest -R '^NoteEditorTest$' --output-on-failure` - `logs/test-green-4.log` | 0 |
| 4b GREEN GUI harness | `... gui-shot.py build/zene logs/cluster-gui-1129-window.png after` - `logs/gui-screenshot-4-after.log` | 0 (11/11) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` - `logs/gates-1.log` | 0 (8/8 rows PASS) |

Screenshots (1600x1000 PNG, written by `window.screenshot`):

- after (`logs/cluster-gui-1129-window.png`, 134573 bytes) sha256
  `36242d9adfcd7ca299ae0a32f425042dd45215a7712c804086adc00f7fc57777` - C MAJOR in the header, C5's row
  visibly stronger than D5/E5/F5 and its key mark wider.
- before, product change reversed (`logs/cluster-gui-1129-window-before.png`, 134951 bytes) sha256
  `88eed6c71d78f1c329542c7511ff33cecc35ef204c353ea83b4348c7314b13c4` - every in-scale row the same tint.
- The fixed build regenerated the after image byte for byte (same sha256) after the 4b restore, so the
  picture belongs to the committed code.

The harness (`logs/gui-shot.py`) starts the real `build/zene` with `--control-socket` through
`tests/control_socket_harness.py`, then drives `window.set_view edit`, `scale.root_set {root: C}`,
`scale.set {scale: Major}`, `track.add`, `clip.add`, `note.add` (keys 60 and 64),
`window.note_editor_set {clip, zoom: 2}`, waits (bounded, 10 s) for the editor's own 30 Hz scale poll to
report `scale: "C Major"`, and calls `window.screenshot`. Every step is a registered socket command; it
is evidence, not a ctest.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted
  twice: the first RED run before any product edit (`logs/test-red-1.log`, EXIT 8) and the 4b reversed
  patch (`logs/test-red-3.log`, EXIT 8, `'root != third' returned FALSE. (C5 (#151c1d) must not look like
  the in-scale E5 (#151c1d))`); restored, `logs/test-green-4.log` EXIT 0 and
  `logs/test-green-2-two-slots.log` EXIT 0 (4 passed). Both `git apply` calls and the patch export exited 0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The oracle is the pixel the widget
  paints: `QWidget::grab()` renders synchronously on the test's own thread, and the scale context is set
  directly through `NoteGrid::setScaleMask` (the call the toolbar makes) with `emit stateChanged()` before
  the grab. Nothing polls, sleeps or waits; the values compared are the two colours, and the probe column
  is derived from the grid (`xOfTick(600) + 6`) so it cannot land on a grid line.
- **The fix is at the cause and complete: every caller and sibling checked.** `pal.scaleRow` has exactly
  one user (`NoteCanvas.cpp`), now routed through `scaleRowFill`; the other painter of the same rows, the
  key column (`NoteEditorParts.cpp`), got the same root test in the same change; the pattern editor's step
  grid (`StepGridCanvas.cpp:91`) uses its own `base`/`dim` shading and a different scale context
  (see Other findings). `NoteGrid::inScale`/`nearestInScale`, the fold paths and the `scale.*` commands are
  untouched and behave as before. Both product files are already registered fork sources
  (`tests/fork-sources.txt:2526,2536`), so registration needed only the note-editor test line, appended to
  `tests/upstream-modifications.txt` for this cluster.
- **No collateral damage.** Nothing serialised changed: no model, save format, command id, schema or undo
  class. The change is inside the `highlightScale && inScale(key)` guard, so a project with no scale (empty
  mask) paints exactly as before, and a mask whose root's pitch class is absent tints its rows as before
  (no highlight) instead of introducing a new colour. No limit or check was added. Twelve neighbouring GUI
  test binaries (`logs/test-family-2.log`, EXIT 0) and all eight gates (`logs/gates-1.log`, EXIT 0) pass.
- **ALREADY-FIXED / FALSE-POSITIVE:** not the verdict, so nothing to cite; the code above is the base
  revision's, read with `git show HEAD:src/gui/noteeditor/NoteCanvas.cpp`.

## Other findings (not changed here)

- The pattern editor's step grid tints its in-scale rows from a pitch-class set with no root
  (`src/gui/noteeditor/StepGridPanel.cpp:414`, painted at `StepGridCanvas.cpp:91`), so the same distinction
  is absent there. That is a different surface with its own `base`/`dim` shading, and the reported control
  was the piano roll, so it is left alone rather than widened into this fix.
- `scale.*`'s context is documented as process state, not serialised (`src/core/ControlCommandsScale.cpp:21-28`),
  so a saved project does not carry the key/scale the note editor highlights - unrelated to this finding.
