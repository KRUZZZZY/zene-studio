FIXED

# Cluster new-p23-157: the beat step strip's index is computed in float

Branch `bugs/qwen-new-p23-157` (base `34b5e30a2`). Verdict: REAL, fixed at the cause.

## Verdict evidence

- **The defect.** `src/gui/clips/MidiClipView.cpp:621-625` before this fix:
  `float tmp = ((float(pos.x()) - BORDER_WIDTH) * float(m_clip->m_steps)) / float(width() - BORDER_WIDTH*2);`
  followed by `int step = int( tmp )` (`:625`), then `noteAtStep(step)` and `addStepNote(step)`. `m_steps`
  is an `int` (`include/MidiClip.h:166`), so the product is the pixel offset times the step count.
- **The count is reachable.** `MidiClip::loadSettings` accepts any `steps` in `[1, INT_MAX / (2 * ticksPerBar)]`
  (`src/tracks/MidiClip.cpp:547-549`), which is 5,592,405 at 192 ticks per bar; the test loads exactly that.
- **Why float is wrong and how far off it is.** A `float` mantissa is exact only up to 2^24 = 16,777,216
  steps; the product `(x - 2) * steps` reaches 1.14e10 on a 16-bar clip at 128 px per bar, and both the
  product and the division round. The quotient's relative error (~1.2e-7) is therefore up to ~0.7 of a
  step for a count at the loader's limit, so `int(tmp)` truncates to the step next to the pixel's step.
  Measured in a scratch computation over the strip of such a view (2045 interior columns): 107 columns
  name a different step than integer arithmetic, the first at x = 259 (`exact 1431521`, `float 1431522`).
  The finding says the index is "off by hundreds"; that is an overstatement - at the largest count a
  project may load the drift is one step - but it is still the wrong step, and the wheel edits it.
- **The click path had the same defect.** `MidiClipView::mousePressEvent` (`:552-555` before the fix)
  computed the same index in `float` over the same strip, so a click at the same pixel also edited the
  neighbouring step. Both sites are fixed together; the step menu (`:303-304`) and the paint loop
  (`:787`) already widened to `qint64` (cluster new-p14-176).
- **Observed on this tree (RED).** With the product change reversed (`fix.patch`), the wheel case leaves the
  note under the wheel at volume 0 (`Actual 0`, `Expected 5`) because the neighbour got the bump, and the
  click case reports `'clip->noteAtStep(exact) == nullptr' returned FALSE` - the click never reached the
  step under the pointer (`test-2-red.log`, `test-6-red-4b.log`).

## Fix

- `src/gui/clips/MidiClipView.cpp:623-624` (wheelEvent): the index is
  `static_cast<qint64>(pos.x() - BORDER_WIDTH) * m_clip->m_steps / std::max(1, width() - BORDER_WIDTH * 2)`;
  the two uses go through `static_cast<int>` (`:631`, `:635`). The `step >= m_clip->m_steps` guard (`:626`), the
  direction, the volume clamp and the `notesChanged()`/`setModified()`/`updatePatternTrack()` calls are
  unchanged.
- `src/gui/clips/MidiClipView.cpp:552-553` (mousePressEvent, the sibling on the same strip): the same
  64-bit index, `stepIndex` at `:565` for `noteAtStep` (`:566`), `addStepNote` (`:570`) and `setStep` (`:575`), and the existing debug
  message prints it as `%lld`.
- `std::max(1, ...)` keeps the guard the step menu already had: the old float division by a zero width
  produced `inf` and an undefined `int` conversion in the degenerate 4-px view; now that case returns
  through `step >= m_clip->m_steps`. Nothing else changes: for every count whose float product was exact
  the index is the same integer as before, and the negative-x index (left border) keeps C++ truncation
  semantics.
- No loader, save-format, command, undo or audio-path change. Both handlers run on the GUI thread only.

## Regression test

`tests/src/gui/MidiClipStepMenuTest.cpp` (the existing beat-step-strip test file):

- `aSmallBeatClipWheelsTheStepUnderTheCursor` (`:335`) - control: a 16-step beat clip at 128 px per bar with
  the strip painted (`legacysebb`), one wheel notch at `width / 8`; the step under the pointer reaches
  volume 5. It passes before and after the fix on purpose: it shows the event really enters the wheel's
  step branch.
- `aWheelFarAcrossAHugeBeatClipEditsTheStepUnderTheCursor` (`:371`) - the bug: the clip loads
  `LoaderMaxSteps` (5,592,405) steps over 16 bars, the test takes the first pixel where
  `firstFloatStepDivergence` (`:145`) says the float and 64-bit indices differ, puts a note at rest at the
  exact step, and wheels there. The exact step must reach volume 5 and the float-named neighbour must have
  no note.
- `aClickFarAcrossAHugeBeatClipTogglesTheStepUnderTheCursor` (`:411`) - the sibling: at the same pixel, a
  left click must turn the exact step off, and must not touch the float-named neighbour.
- Determinism: no sleeps, timers or wall-clock values. The inputs are constants (step count, bars, 128 px per
  bar) and the view width the test reads back; the events are `QCoreApplication::sendEvent` of a constructed
  `QWheelEvent`/`QMouseEvent`, and the expected index is `(x - 2) * steps / (width - 4)` in `qint64`. The
  pixel is chosen by pure arithmetic over the width, not by timing.
- Registration: `src/gui/clips/MidiClipView.cpp` (inherited) appended to
  `tests/upstream-modifications.txt`. The test file is an existing fork test already listed in
  `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`.

## Commands and exit codes (all logs in LOGDIR = the run's log folder)

| Step | Command (worktree root unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| build test + product (RED) | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `build-1.log` |
| RED 1 | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `test-1-red.log` |
| build test after the note-at-rest helper | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `build-2.log` |
| RED 2 (product unchanged) | `ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `test-2-red.log` |
| GREEN build | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `build-3-green.log` |
| GREEN test | `ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 0 | `test-3-green.log` |
| GREEN, per-case output | `ctest -V -R '^MidiClipStepMenuTest$'` | 0 (8 passed) | `test-4-green-verbose.log` |
| family | `cmake --build build --target MidiClipStepMenuTest MidiClipLinkedEditTest MidiClipControllersLoadTest -j4`; `ctest -R '^MidiClip' --output-on-failure` | 0; 0 (3/3) | `build-4-family.log`; `test-5-family.log` |
| 4b patch | `git diff -- src/gui/clips/MidiClipView.cpp > LOGDIR/fix.patch` | 0 | `step4b.log` (`DIFF_EXIT=0`) |
| 4b revert | `git apply -R LOGDIR/fix.patch` | 0 | `step4b.log` (`REVERSE_EXIT=0`) |
| 4b RED build | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `step4b.log` (`BUILD_RED_EXIT=0`), `build-5-reversed.log` |
| 4b RED test | `ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `step4b.log` (`TEST_RED_EXIT=8`), `test-6-red-4b.log` |
| 4b restore | `git apply LOGDIR/fix.patch` | 0 | `step4b.log` (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `step4b.log` (`BUILD_GREEN_EXIT=0`), `build-6-restored.log` |
| 4b GREEN test | `ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 0 | `step4b.log` (`TEST_GREEN_EXIT=0`), `test-7-green-4b.log` |
| gates | `FEATURE_CHECK_LOG_DIR=LOGDIR/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, RESULT: PASS (8 rows) | `gates-1.log` |
| GUI harness shot run | `cmake --build build --target MidiClipStepMenuTest -j4`; `cd build/tests && ZENE_SHOT_DIR=LOGDIR/shots ctest -V -R '^MidiClipStepMenuTest$'` | 0; 0 (8 passed, two PNGs) | `build-8-shots.log`; `test-9-shots.log` |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-157` | see Self-check | `submit-check-1.log` |

## GUI proof

The control socket has no wheel verb (`window.screenshot` is the only rendering command; the snapshot lists
no pointer or wheel input), so the interaction is driven on the real widget inside the GUI harness: the test
binary builds the same `MainWindow` through `guitest::startGui` and delivers a real `QWheelEvent` to the
`MidiClipView`, then the run renders the window with the registered `window.screenshot` command
(`ControlRegistry::invoke`, the same handler the socket calls), guarded by `ZENE_SHOT_DIR` so an ordinary run
does nothing extra (`MidiClipStepMenuTest.cpp:448`).

- `LOGDIR/shots/beat-clip-wheel-small.png` - 1600x1000, sha256
  `90abe91dfea1f9f098e183d82ae80f2a528350b7aad470ca8be71a45bc0841d4`. The 16-button strip after the wheel:
  the button of the step under the pointer is lit (teal) and the others are off.
- `LOGDIR/shots/beat-clip-wheel-huge.png` - 1600x1000, sha256
  `e6b3a63adaf355988d3bef95f3dc727d0d8cb324e0b1e768a0abe023a53348a8`. The same window after the wheel on
  the loader-maximum clip; its strip has no button to paint (one button is narrower than a pixel), which is
  why the numeric contract is the test's assertion, not the picture.

Both PNGs are outside git (the run's log folder). The lit button is the *resulting state* of the driven
wheel; the fix's numeric contract at 5,592,405 steps is proven by the test's red/green runs above, not by
the image.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, twice. RED before
  the fix: `test-2-red.log`, EXIT 8 (`Actual (note->getVolume()): 0` / `Expected (5)` and
  `'clip->noteAtStep(exact) == nullptr' returned FALSE`), with the small-clip control passing, so the wheel's
  step branch was entered. RED with the patch reversed in step 4b: `TEST_RED_EXIT=8`, `test-6-red-4b.log`
  (same two failures). GREEN: `test-3-green.log` EXIT 0, `test-4-green-verbose.log` `Totals: 8 passed, 0
  failed`, and after restoring the patch `TEST_GREEN_EXIT=0` (`test-7-green-4b.log`). `git diff`/`git apply`
  and both `git apply -R`/`git apply` calls exited 0 (`step4b.log`).
- **The test is deterministic.** No sleeps, timers, wall-clock bounds or threads. The inputs are constants
  (5,592,405 steps, 16 bars, 128 px per bar, `width / 8` for the control), the expected index is
  `(x - 2) * steps / (width - 4)` in `qint64` on the width the test read back, and the divergence pixel is
  found by arithmetic (`firstFloatStepDivergence`), not by timing. The interaction is
  `QCoreApplication::sendEvent` of a constructed `QWheelEvent`/`QMouseEvent`, the same seam the file's
  existing step-menu test uses for its `QContextMenuEvent`.
- **The fix is at the cause and complete: every caller and sibling checked.**
  - `wheelEvent` (the reported site) and `mousePressEvent` (the other path into the same strip index) both
    compute the index in `qint64` now; both are covered by a test case.
  - The step menu (`:303-304`) and the beat paint loop (`:787`) already widened to `qint64`; they were read
    and are unchanged.
  - `addStepEditsMenu`/`noteAtStep`/`addStepNote`/`setStep` all take an `int` step; the widened value is cast
    once, after the `step >= m_clip->m_steps` guard, so the wider type does not flow further.
  - The only other command family near this code is `note.probability_set`, which the step menu calls; it is
    untouched.
- **No collateral damage.** No loader, save-format, schema or command change; old projects load and save
  byte-identically (`loadSettings`/`saveSettings` untouched, and the test round-trips `steps` through
  `saveSettings`). No limit or check was added: `std::max(1, width() - 4)` only replaces a division by zero
  in the degenerate 4-px view, where the old code converted `inf` to `int` (undefined behaviour). For every
  count where the float product was exact, the index is the same integer as before, which the passing
  small-clip control and the three pre-existing cases in the file show.
- **Realtime, undo and commands.** Both handlers are GUI-thread only; nothing new runs on the audio thread
  and no allocation, lock, wait or log was added to a render path. The click path records exactly the
  journal checkpoint it recorded before (`m_clip->addJournalCheckPoint()` in its `else` branch); the wheel
  path's journal behaviour is unchanged (it never recorded one). No control command was added or altered, so
  `ControlCommandsSnapshot` does not move.
- **Registration and gates.** `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
  `check-namespace`, `no-tautology`, `doc-figures`, `complexity` and `file-length` are all PASS
  (`gates-1.log`, `RESULT: PASS`, EXIT 0); the inherited file is registered with its reason in
  `tests/upstream-modifications.txt`.
- **Portability.** The events are built with `QWheelEvent(QPointF pos, QPointF globalPos, QPoint pixelDelta,
  QPoint angleDelta, Qt::MouseButtons, Qt::KeyboardModifiers, Qt::ScrollPhase, bool)` and
  `QMouseEvent(QEvent::Type, QPointF localPos, QPointF globalPos, Qt::MouseButton, Qt::MouseButtons,
  Qt::KeyboardModifiers)`, both present in Qt 5.12+ and Qt 6; no Qt-6-only API, no `windows.h` names, no
  `std::filesystem`.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.** The pre-fix float index is quoted above
  (`:621-625` and `:552-555`), and the RED runs on this tree (`test-2-red.log`, `test-6-red-4b.log`, both
  EXIT 8) show the wrong step being edited, so there is nothing already fixed and nothing false about the
  finding - only its "off by hundreds" is corrected to one step in the evidence above.
- **Pre-submit check.** `submit_check.py <worktree> new-p23-157` reports `RESULT: PASS - submit`, EXIT 0
  (`submit-check-1.log`): commits on the branch, clean tree, report, tests and gates all PASS. The proof
  manifest is `LOGDIR/proof.json` (unit `new-p23-157`, commit `5103383934`, two `regression-test`
  artifacts with red 8 / green 0, two `screenshot` artifacts with their sha256, and the gates log).
- **Not claimed.** The screenshot cannot show the numeric drift itself (at 5,592,405 steps no step button is
  a whole pixel wide), so the wide case's proof is the red/green test output; the images show the entry point
  and the resulting state of the small strip.

## Other findings

- `MidiClipView::wheelEvent` acts on the step strip when `fixedClips() || pixelsPerBar() >= 96`
  (`:616`), but `paintEvent` draws the strip only when `fixedClips() || (pixelsPerBar >= 96 &&
  m_legacySEPattern)` (`:755`). Without the `legacysebb` setting the wheel therefore edits steps the user
  cannot see. Pre-existing, not changed here.
- The wheel's y test is the clip's *bottom* band (`pos.y() > height() - m_stepBtnOff.height()`, `:617-618`)
  while the click's is the *top* band (`:544-545`) and the strip is painted at the top
  (`const int y = BeatStepButtonOffset;`, `:788`). The two handlers disagree about where the strip is.
  Pre-existing, not changed here.
- `TimePos::stepPosition` (`include/TimePos.h:153`) multiplies `step * ticksPerBar()` in `int`; the loader's
  limit only leaves room for ONE `cloneSteps()` doubling, and `MidiClip::cloneSteps` (`src/tracks/MidiClip.cpp:630`)
  doubles `m_steps` without a bound check. A second doubling would overflow it. Pre-existing, not changed here.
