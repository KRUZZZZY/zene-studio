FIXED

# cluster new-p16-167: piano-roll painting overflows while computing pixel coordinates

## Verdict: REAL, and fixed here

The expression the finding names is unchanged at HEAD 34b5e30a24 and it overflows `int` with data a project can
hold. Nine places in the roll's paint path carry it (HEAD line numbers; the finding's 3798 is the same expression
in an older revision):

- the main note loop `src/gui/editors/PianoRoll.cpp:3825-3826`
  `const int x = ( pos_ticks - m_currentPosition ) * m_ppb / TimePos::ticksPerBar();`, with the note width at
  `:3820` and the detuning length at `:3823`;
- the ghost-note loop `:3776-3777` (width `:3774`), the step-recording loop `:3958-3959` (width `:3956`), the
  slide connector `:3853`;
- the local `xCoordOfTick` lambda `:3380-3382` (bar lines, beat lines, quantization lines, the clip bounds and
  the knife line);
- the selection frame `:3989-3992`, and the detuning curve `:1129` and `:1194`.

Why it is reachable. The widest zoom is `m_ppb = 8 * DEFAULT_PR_PPB = 8 * 12 * 16 = 1536` pixels per bar (zoom
table `PianoRoll.cpp:155-156`, `DEFAULT_PR_PPB` `:153`, `DefaultStepsPerBar = 16` `include/TimePos.h:40`), and a
project may hold notes up to `MaxSongLength = 9999 * 192 = 1919808` ticks (`include/Song.h:81`), which
`Note::loadSettings` enforces as `pos <= MaxSongLength - 1` and `pos + len <= MaxSongLength`
(`src/core/Note.cpp:676-680`):

- a note at 1919807 ticks seen from tick 0 gives `1919807 * 1536 = 2948823552`, past `INT_MAX` (2147483647);
- the longest note a project can hold, 1919808 ticks, gives `2948825088`, which wraps to `-1346142208`: the width
  came out **-7011157 pixels**, so the note failed the "in the visible area" test and vanished. Measured below
  (test-7, test-14: "the note spanning the whole song painted nothing at the widest zoom");
- and with the finding's own scenario, a note `2^23 + 12 = 8388620` ticks out of view, the product
  `12884920320` wraps to `18432`, `18432 / 192 = 96` pixels: the red run below painted that off-screen note at
  frame pixel (161, 389) - inside the viewport (64 px of white keys + 96 + `drawNoteRect`'s `++x`).

`Note::loadSettings` caps a *loaded* note at 1919808 ticks, so the 8388620-tick note is model-level data (the
second test says so); the song-long note above is loadable data and shows the same defect with a visible result.
Both are signed-overflow undefined behaviour, so the compiler is free to do worse than wrap.

## Fix

One file-local helper, `xOffsetOfTick( int tick, int currentPosition, int ppb )`
(`src/gui/editors/PianoRoll.cpp:146-167`): the tick delta is subtracted and multiplied by the zoom in `qint64`,
divided by the ticks per bar, and the result clipped to +/-`MaxTickPixelOffset` (2^24 pixels - far outside any real
viewport, and small enough that the coordinates computed around it stay in `int`). Clipping keeps the sign, so the
existing visibility checks still reject a shape that is outside the view.

Every tick-to-pixel product in the roll's painting now goes through it: the `xCoordOfTick` lambda
(`:3406`), the ghost loop (`:3797`, `:3798`), the main loop and its detuning length (`:3842`, `:3845`, `:3848`),
the slide connector (`:3874`), the step-recording loop (`:3977`, `:3978`), the selection frame (`:4009`, `:4010`)
and the detuning curve (`:1154`, `:1219`). The visibility tests and every drawn coordinate are unchanged for any
value that was already in range, so nothing else about the painting changed.

Siblings I checked and deliberately left alone (they are not this defect): `resizeGripWidth`
(`:3350`) and the mouse-press/move hit tests (`:1965-1966`, `:2773-2774`) and `updatePositionLinePos` (`:5037`)
are interaction/widget-placement code, not painting - see Other findings; `TimeLineWidget::paintEvent`
(`src/gui/editors/TimeLineWidget.cpp:224`) is a different widget's paint.

## Tests

In the existing piano-roll test file, `tests/src/gui/PianoRollBenchmarkTest.cpp`:

- `aNoteSpanningTheSongStaysVisibleAtTheWidestZoom` (`:334`) - loadable data: a clip of `MaxSongLength` with one
  note spanning it, painted at the widest zoom, must differ from the same clip with the note removed. Without the
  fix both frames are identical: the note's width wrapped negative.
- `aNoteFarOutsideTheViewportPaintsNothing` (`:286`) - the finding's scenario: adding a note `2^23 + 12` ticks out
  of view must leave the frame identical. Without the fix it paints at (161, 389).

Both drive the real `PianoRollWindow`, set the horizontal zoom through the window's zoom combo box
(`zoom->setValue(zoom->size() - 1)` = the widest), and compare `window.grab()` frames of the same window and the
same clip with and without the note; the clip length is pinned (`setAutoResize(false)` + `changeLength`) so the
out-of-bounds shade cannot move between frames, and `differingPixel` (`:168`) reports the first pixel that changed.

## Commands and EXIT codes (all logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-167.r1/logs)

- Build the test with the test only (product unchanged): `cmake --build build --target PianoRollBenchmarkTest -j4`
  (build-1.log) EXIT=0.
- RED before any fix: `cd build/tests && QT_QPA_PLATFORM=offscreen ./PianoRollBenchmarkTest
  aNoteFarOutsideTheViewportPaintsNothing` (test-1.log) EXIT=1, `FAIL! ... the note 8388620 ticks out of view
  painted the frame at 161,389`.
- With the position half fixed: build-2.log EXIT=0, test-2.log EXIT=0.
- Family targets built (PianoRollRecordTest, PianoViewFocusTest, StepRecorderWidgetTest): build-3-family-targets.log
  EXIT=0. (test-3-family.log was EXIT=8 only because those three binaries did not exist yet: "Not Run"; after
  building them, test-4-family.log `ctest -R "PianoRoll|PianoView|StepRecorder"` EXIT=0, 4/4 passed.)
- RED for the width half (position half already fixed): build-7-width-test.log EXIT=0, test-7-width-red.log
  EXIT=1, `FAIL! ... the note spanning the whole song painted nothing at the widest zoom`. That is the loadable
  case above, and it is why the width products are fixed too.
- GREEN with the whole fix: build-8-green.log BUILD_EXIT=0, test-8-green.log EXIT=0.

Procedure step 4b, run on the final tree (product diff = `src/gui/editors/PianoRoll.cpp` only, 130 lines):

- `git diff -- src/gui/editors/PianoRoll.cpp > .../logs/fix.patch` EXIT=0; `git apply -R .../logs/fix.patch`
  EXIT=0.
- Rebuild: `cmake --build build --target PianoRollBenchmarkTest -j4` (build-13-red.log) BUILD_EXIT=0.
- Run: `cd build/tests && QT_QPA_PLATFORM=offscreen ./PianoRollBenchmarkTest
  aNoteFarOutsideTheViewportPaintsNothing aNoteSpanningTheSongStaysVisibleAtTheWidestZoom` (test-14-red.log)
  TEST_EXIT=2, two FAILs: `the note 8388620 ticks out of view painted the frame at 161,389` and `the note spanning
  the whole song painted nothing at the widest zoom`.
- `git apply .../logs/fix.patch` EXIT=0; rebuild PianoRollBenchmarkTest and zene (build-14-green.log) BUILD_EXIT=0.
- Run the same two (test-15-green.log) TEST_EXIT=0, `Totals: 4 passed, 0 failed`; the whole binary
  (test-13-final-whole-file.log) EXIT=0, `Totals: 10 passed, 0 failed`.
- Family: `cd build/tests && ctest -R "PianoRoll|PianoView|StepRecorder" --output-on-failure` (test-16-family.log)
  CTEST_EXIT=0, 4/4 passed (PianoRollBenchmarkTest, PianoRollRecordTest, PianoViewFocusTest,
  StepRecorderWidgetTest).
- Each regression on its own, on the same final tree: reverted build-15-red-pertest.log BUILD_EXIT=0,
  `./PianoRollBenchmarkTest aNoteSpanningTheSongStaysVisibleAtTheWidestZoom` (test-17-red-span.log) EXIT=1
  and `./PianoRollBenchmarkTest aNoteFarOutsideTheViewportPaintsNothing` (test-18-red-far.log) EXIT=1;
  restored build-16-green-pertest.log BUILD_EXIT=0, the same two (test-19-green-span.log,
  test-20-green-far.log) EXIT=0 each.

Round 2 (reviewer point test-proves-nothing), logs in
/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-167.r2/logs: the same cycle with the 800% capture -
`git show c107db0777 -- src/gui/editors/PianoRoll.cpp > logs/fix.patch` EXIT=0 and
`git apply -R logs/fix.patch` EXIT=0; `cmake --build build --target zene PianoRollBenchmarkTest -j4`
(build-2-reverted.log) BUILD_EXIT=0; both regressions (test-1-red.log) TEST_EXIT=2 with the same two
FAIL lines; the 800% capture (gui-2-before-fix.log) EXIT=0; `git apply logs/fix.patch` EXIT=0;
`cmake --build build --target zene PianoRollBenchmarkTest -j4` (build-3-restored.log) BUILD_EXIT=0;
both regressions (test-2-green.log) TEST_EXIT=0, `Totals: 4 passed, 0 failed`; `ctest -R
"PianoRoll|PianoView|StepRecorder"` (test-3-family.log) CTEST_EXIT=0; the 800% capture
(gui-3-after-fix.log) EXIT=0.

GUI capture of the changed entry point (`PianoRoll::paintEvent`) at the zoom the overflow needs. The classic
roll's horizontal zoom is a persisted preference - `PianoRoll`'s constructor reads `ui/pianorollzoom`
(`src/gui/editors/PianoRoll.cpp:358`) and its destructor writes it back (`:484`) - so the driver
`logs/gui-drive-pianoroll-zoom.py` starts the real `build/zene` through `tests/control_socket_harness.py` with
that preference at its widest level (index 7 = 800% = `8 * 12 * 16 = 1536` pixels per bar), the state a user who
zoomed the roll to 800% has on the next start. It then drives, over the control socket: `track.add`,
`clip.add`, `note.add_many` with ONE note (key 60, position 0, length 1919808 = `MaxSongLength`, the longest note
a project may hold; the log records `clip length=1919808` and the note), `window.note_editor_set {clip}` (opens
the clip in both editors), `window.toggle {editor: classic_piano_roll}` (`visible: true`) and
`window.screenshot {path, window: "active"}`.

- With the fix: `shots/piano-roll-800-after-fix.png` (640x480, the roll window itself), sha256
  `f5b3ab78e9ed468ce11706938ab0b77ff24f889e57167bd29b397f91cff80653`. The zoom combo in the capture reads
  **800%** and the note paints as a bar across the whole C4 row, i.e. 15358464 pixels of note in a 640-pixel
  window. Command: `QT_QPA_PLATFORM=offscreen python3 logs/gui-drive-pianoroll-zoom.py build/zene logs/shots
  after-fix` (gui-3-after-fix.log) EXIT=0.
- With the product change reverted, the same driver and the same steps: `shots/piano-roll-800-before-fix.png`,
  sha256 `1e938d43d1e07e7d3ebb781628e9b0a96f4260d46a9f70b95623fadef50e6e31` (gui-2-before-fix.log) EXIT=0. The
  C4 row is empty: the note's width wrapped to -7011157 pixels and the roll dropped it as "not in the visible
  area". This pair is the repaired behaviour on screen.
- The two runs' main-window captures (`shots/piano-roll-800-{before,after}-fix-main.png`) hash identically
  (`41b3d2ee08da9b574ac570dcc7304b86fc9bd170f73a880bcba4bbd435ac40e3`) because the classic roll floats in a
  window of its own: the only pixels that differ between the runs are inside the roll, which is the change.
- The round-1 capture (100% zoom, 12-tick notes) was replaced by these; it showed a normal frame, not the
  repaired state (reviewer point test-proves-nothing).

Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-1.log)
GATES_EXIT=0, every row PASS ("RESULT: PASS"); re-run with this report in the worktree before commit
(gates-2-with-report.log) GATES_EXIT=0, the same eight PASS rows.

## Test matrix

- Normal path: notes in view paint exactly as before - PianoRollBenchmarkTest's existing slots and the benchmark
  frames (1000-50000 notes) all pass (test-13-final-whole-file.log: `PIANOROLL_BENCH ... frame_ms` and
  `Totals: 10 passed`); PianoRollRecordTest, PianoViewFocusTest and StepRecorderWidgetTest pass.
- Failure path: a note spanning the song (loadable) and a note 2^23+12 ticks out (the finding's scenario) - the two
  new tests, red before the fix and green after.
- Exhaustion/limit path: the widest zoom (1536 px/bar, the maximum of the zoom model) and `MaxSongLength` (the
  longest note a project can hold) are the test's inputs; no other limit is added by the fix.
- Reconfiguration: the zoom is changed through the window's combo box after the clip is set, i.e. the same path a
  user takes (`zoomingChanged()` recomputes `m_ppb`); a second frame after removing the notes proves the frame
  comparison is not trivially equal.
- Audio thread: no audio-thread code is touched - the change is in `paintEvent`/`drawDetuningInfo` only; no
  allocation, lock, wait or log is added (the helper is two arithmetic operations on the stack).
- Supported platforms: plain integer arithmetic plus `<algorithm>`'s `std::clamp`, no Qt-6-only API, no
  platform-specific code; the test uses `QTest::qWaitForWindowExposed` and `QWidget::grab`, both Qt 5.15-safe.

## Self-check

- Regression test fails with the product change reverted and passes with it: yes, on the final tree -
  `git apply -R logs/fix.patch` EXIT=0, build-13-red.log BUILD_EXIT=0, test-14-red.log TEST_EXIT=2 (both new slots
  FAIL), `git apply logs/fix.patch` EXIT=0, build-14-green.log BUILD_EXIT=0, test-15-green.log TEST_EXIT=0.
- Deterministic: no wall clock, sleep or race is used as evidence. The inputs are fixed values (clip lengths, tick
  positions, the zoom combo's last index); the only wait is `QTest::qWaitForWindowExposed`, which the file's
  existing tests already use to get a laid-out window, and the outcome is a pixel comparison of two `grab()`s of
  the same window, so a repaint race cannot produce a false pass. The GUI harness's screenshots hash identically
  across two runs (r1 gui-3.log and gui-4.log), and at 800% the main-window captures of the reverted and
  the restored run are byte-identical while the roll captures differ: the images are stable and the only
  difference is the repaired painting.
- Cause and completeness: the cause is the `int` product of a tick delta and the zoom in the roll's paint path.
  Every such product in that path is converted (nine places, listed above, all in `PianoRoll.cpp`), the header is
  untouched (only `PianoRoll.cpp` changes on the product side), and every caller of the helper is in this file. The
  remaining `* m_ppb` products in the file are interaction/widget code (`resizeGripWidth`, mouse press/move hit
  tests, `updatePositionLinePos`) and `TimeLineWidget`'s own paint - see Other findings.
- No collateral damage: nothing is saved, loaded or serialized differently (the change is painting only), so old
  projects load exactly as before. No limit or check was added: the clip is a *render-time* clamp at 2^24 pixels,
  which no viewport reaches (a 1600 px window is three orders of magnitude below it), so notes, clips, detuning
  nodes and selections at any legal tick keep their previous coordinate to the pixel; the existing tests above,
  including the four pre-existing slots of this file that pass, back that up.
- Verdict is FIXED, so the ALREADY-FIXED/FALSE-POSITIVE item does not apply.
- Undo/realtime: no command, undo step or audio-path code is touched, so undo stays one honest step per user edit
  and the ControlCommandsSnapshot canary is unchanged (no command file in the diff).

## Other findings (not fixed here - outside this finding's scope)

- `PianoRoll::mousePressEvent` (`src/gui/editors/PianoRoll.cpp:1965-1966`) and `mouseMoveEvent`
  (`:2773-2774`) compare `m_currentPosition * m_ppb / ticksPerBar()` and `endPos() * m_ppb / ticksPerBar()` in
  `int`: with a note near `MaxSongLength` at the widest zoom those products overflow too, so the click that should
  grab a note's tail can be classified as a move instead of a resize. Interaction path, no painting, no test.
- `PianoRoll::resizeGripWidth` (`:3350`, product at `:3352`) multiplies a note length by `m_ppb` in `int`; a note
  longer than 1397101 ticks at the widest zoom wraps it (its only callers are the two hit tests above).
- `PianoRoll::updatePositionLinePos` (`:5037`) scales `timeline()->pos()` by `m_ppb` in `int` - the play position
  line's widget placement, not painting.
- `PianoRoll::mouseOverNote` (`:5308`) scales `(relativePos - lastNodeTime)` by `m_ppb` in `int` for the cursor
  shape over a detuning node - interaction, not painting.
- `TimeLineWidget::paintEvent` (`src/gui/editors/TimeLineWidget.cpp:224`) computes its first bar with
  `static_cast<int>(m_begin * m_ppb)`; a ruler scrolled to a large tick can wrap the same way.
- `src/gui/editors/PatternEditor.cpp` / `SongEditor.cpp` use their own pixels-per-bar products; not audited.
