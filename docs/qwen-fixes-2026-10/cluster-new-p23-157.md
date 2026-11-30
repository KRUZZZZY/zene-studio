FIXED

# Cluster new-p23-157: the beat step strip's index is computed in float

Branch `bugs/qwen-new-p23-157` (base `34b5e30a2`). Verdict: REAL, fixed at the cause. Round 2 added the
GUI captures the reviewer asked for; the product fix is unchanged.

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

`tests/src/gui/MidiClipStepMenuTest.cpp` (the existing beat-step-strip test file). Four cases drive the strip
through its real widgets; each one *creates* the step by the interaction it drives, so the resulting state is
readable on screen as well as in the assertion.

- `aSmallBeatClipWheelsTheStepUnderTheCursor` (`:329`) - control: a 16-step beat clip at 128 px per bar with
  the strip painted (`legacysebb`), no note in the clip; one wheel notch at `width / 8` must create the note
  at the step under the pointer (volume 5) and must not touch the next step.
- `aSmallBeatClipClicksTheStepUnderTheCursor` (`:365`) - the click's control on the same strip: a left click
  at the same pixel creates the note at the step under the pointer.
- `aWheelFarAcrossAHugeBeatClipEditsTheStepUnderTheCursor` (`:399`) - the bug: the clip loads
  `LoaderMaxSteps` (5,592,405, `:102`) steps over 16 bars, the test takes the first pixel where
  `firstFloatStepDivergence` (`:146`) says the float and 64-bit indices differ, and wheels there with the
  clip empty. The exact step must gain a note at volume 5 and the float-named neighbour must stay empty.
- `aClickFarAcrossAHugeBeatClipTogglesTheStepUnderTheCursor` (`:442`) - the sibling: at the same pixel on an
  empty clip, a left click must create the note at the exact step and none on the float-named neighbour.
- Determinism: no sleeps, timers, `QTest::qWait` or wall-clock values anywhere in the file (checked: no
  `QSKIP`, `QEXPECT_FAIL`, `qSleep`, `QTest::qWait`, `sleep`). The inputs are constants (step count, bars,
  128 px per bar) and the view width the test reads back; the events are `QCoreApplication::sendEvent` of a
  constructed `QWheelEvent`/`QMouseEvent`, and the expected index is `(x - 2) * steps / (width - 4)` in
  `qint64`. The pixel is chosen by pure arithmetic over the width, not by timing.
- Registration: `src/gui/clips/MidiClipView.cpp` (inherited) appended to
  `tests/upstream-modifications.txt`. The test file is an existing fork test already listed in
  `tests/CMakeLists.txt`, `tests/fork-sources.txt` and `tests/all-sources.txt`.

## Commands and exit codes

LOGDIR = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-157.r1/logs` (round 1),
LOGDIR2 = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-157.r2/logs` (round 2). Every command below was
redirected to the named log and followed by `; echo EXIT=$?`, which is the code in the last column.

| Step | Command (worktree root unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| build test + product (RED) | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `build-1.log` |
| RED 1 | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `test-1-red.log` |
| build test after the note-at-rest helper | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `build-2.log` |
| RED 2 (product unchanged) | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `test-2-red.log` |
| GREEN build | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `build-3-green.log` |
| GREEN test | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 0 | `test-3-green.log` |
| GREEN, per-case output | `cd build/tests && ctest -V -R '^MidiClipStepMenuTest$'` | 0 (8 passed) | `test-4-green-verbose.log` |
| family | `cmake --build build --target MidiClipStepMenuTest MidiClipLinkedEditTest MidiClipControllersLoadTest -j4`; `cd build/tests && ctest -R '^MidiClip' --output-on-failure` | 0; 0 (3/3) | `build-4-family.log`; `test-5-family.log` |
| 4b patch | `git diff -- src/gui/clips/MidiClipView.cpp > LOGDIR/fix.patch` | 0 | `step4b.log` (`DIFF_EXIT=0`) |
| 4b revert | `git apply -R LOGDIR/fix.patch` | 0 | `step4b.log` (`REVERSE_EXIT=0`) |
| 4b RED build | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `step4b.log` (`BUILD_RED_EXIT=0`), `build-5-reversed.log` |
| 4b RED test | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 | `step4b.log` (`TEST_RED_EXIT=8`), `test-6-red-4b.log` |
| 4b restore | `git apply LOGDIR/fix.patch` | 0 | `step4b.log` (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target MidiClipStepMenuTest zene -j4` | 0 | `step4b.log` (`BUILD_GREEN_EXIT=0`), `build-6-restored.log` |
| 4b GREEN test | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 0 | `step4b.log` (`TEST_GREEN_EXIT=0`), `test-7-green-4b.log` |
| GUI shot run (round 1) | `cmake --build build --target MidiClipStepMenuTest -j4`; `cd build/tests && ZENE_SHOT_DIR=LOGDIR/shots ctest -V -R '^MidiClipStepMenuTest$'` | 0; 0 | `build-8-shots.log`; `test-9-shots.log` |
| gates (round 1) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (8 rows) | `gates-1.log` |
| submit check (round 1) | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-157` | 0, `RESULT: PASS` | `submit-check-2.log` |

### Round 2

Round 2 changed only `tests/src/gui/MidiClipStepMenuTest.cpp` (both entry points now create their step and
are captured before and after) and this report; the product commit is the same.

| Step | Command (worktree root unless stated) | EXIT | Log |
| --- | --- | --- | --- |
| rebuild the test while the capture helpers were written | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `build-1.log` … `build-5.log`, `build-9.log` (each ends `EXIT=0`) |
| GUI capture run (drives the wheel and the click, renders `window.screenshot`) | `cmake --build build --target MidiClipStepMenuTest -j4`; `cd build/tests && ZENE_SHOT_DIR=LOGDIR2/shots ctest -V -R '^MidiClipStepMenuTest$'` | 0; 0 (`Totals: 9 passed, 0 failed, 0 skipped`) | `build-9.log`; `test-9-shots.log` (an earlier identical run: `test-5-shots.log`) |
| family | `cmake --build build --target MidiClipStepMenuTest MidiClipLinkedEditTest MidiClipControllersLoadTest zene -j4`; `cd build/tests && ctest -R '^MidiClip' --output-on-failure` | 0; 0 (3/3) | `build-8-family.log`; `test-8-family.log` |
| 4b patch (the fix is committed, so diff against the base) | `git diff 34b5e30a2 -- src/gui/clips/MidiClipView.cpp > LOGDIR2/fix.patch` | 0 | `step4b.log` (`DIFF_EXIT=0`) |
| 4b reverse | `git apply -R LOGDIR2/fix.patch` | 0 | `step4b.log` (`REVERSE_EXIT=0`) |
| 4b RED build | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `step4b.log` (`BUILD_RED_EXIT=0`), `build-6-reversed.log` |
| 4b RED test | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 8 (`Totals: 7 passed, 2 failed, 0 skipped`) | `step4b.log` (`TEST_RED_EXIT=8`), `test-6-red-4b.log` |
| 4b restore | `git apply LOGDIR2/fix.patch` | 0 | `step4b.log` (`APPLY_EXIT=0`) |
| 4b GREEN build | `cmake --build build --target MidiClipStepMenuTest -j4` | 0 | `step4b.log` (`BUILD_GREEN_EXIT=0`), `build-7-restored.log` |
| 4b GREEN test | `cd build/tests && ctest -R '^MidiClipStepMenuTest$' --output-on-failure` | 0 (1/1) | `step4b.log` (`TEST_GREEN_EXIT=0`), `test-7-green-4b.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0, `RESULT: PASS` (8 rows) | `gates-1.log` |
| submit check | `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-157` | 0, `RESULT: PASS - submit` | `submit-check-1.log` |

## GUI proof

The control socket has neither a wheel nor a click verb, so both interactions are driven on the real widget:
the test binary builds the same `MainWindow` through `guitest::startGui`, sends a real `QWheelEvent` (`:399`,
`:329`) or `QMouseEvent` (`:442`, `:365`) to the `MidiClipView` at the pixel under the pointer, and the capture
helper `captureWindowShot` (`:518`) renders the window *after* the event through the registered
`window.screenshot` command (`ControlRegistry::invoke`, the same handler the socket calls). Capture is gated on
`ZENE_SHOT_DIR`, so an ordinary test run writes nothing. `selectClip` (`:481`) selects the clip first so the
Inspector shows its state, and `captureStepMenuAt` (`:496`) opens the clip's own step menu at the same pixel
through a `QContextMenuEvent` and grabs the popup.

Driver command, EXIT 0 for both parts (`test-9-shots.log`, `Totals: 9 passed, 0 failed, 0 skipped`):

    cmake --build build --target MidiClipStepMenuTest -j4 > LOGDIR2/build-9.log 2>&1; echo EXIT=$?
    cd build/tests && ZENE_SHOT_DIR=LOGDIR2/shots ctest -V -R '^MidiClipStepMenuTest$' > LOGDIR2/test-9-shots.log 2>&1; echo EXIT=$?

All captures are 1600x1000 PNGs in `LOGDIR2/shots/`, outside git.

| Artifact | sha256 | What it shows |
| --- | --- | --- |
| `wheel-small-before.png` | `42b3d2b0412769271582afe8e456e2463a44f329d2b46185b270a0156da9803e` | 16-step clip, empty; no step lit |
| `wheel-small-after.png` | `90abe91dfea1f9f098e183d82ae80f2a528350b7aad470ca8be71a45bc0841d4` | after one wheel notch at `width / 8`: the step under the pointer is lit |
| `wheel-small-step.png` | `627391bf24ff61a23b19a705e7e8cbfd183401efaadcddfb9a86cf18e20017f5` | the strip at 2x: before (top) and after (bottom) |
| `click-small-before.png` | `42b3d2b0412769271582afe8e456e2463a44f329d2b46185b270a0156da9803e` | the same clean window before the click (identical bytes: same starting state) |
| `click-small-after.png` | `db02322331a44374075aa665a1ff68d515bcda83376aca793c52fe092d36b31f` | after a left click at the same pixel: one step lit |
| `click-small-step.png` | `36db41f6c2d0008a360e0214bfcc72c58eaefc949733c4fc51f4ce107ebb55d2` | the strip at 2x: before (top) and after (bottom) |
| `wheel-huge-before.png` | `5133704f683e66cb88e726265d1a31176cf73403432db3dcbe2431089eb1d98f` | loader-maximum clip, Inspector `Notes 0` |
| `wheel-huge-after.png` | `f4b824a6c6b43422550a3ef1a4e7da51b34a08f204f6a3c14ebdb41be7b24533` | after the wheel: Inspector `Notes 1` |
| `click-huge-before.png` | `c3dbd86cca8271f46349fcb86f493ecf2216052c8022c66ef93df0796d17c787` | the same clip empty, Inspector `Notes 0` |
| `click-huge-after.png` | `dbd04447e36b46f001357c5ff6c88e87b330149dedfbe72e6ed3c17706e7521a` | after the click: Inspector `Notes 1` |
| `huge-notes-before-after.png` | `dd6b3d37f74593fb54e5207ce9c300517fd4804b61938a9576ef1d92d0bbac0c` | the four huge-clip Inspector crops at 3x, in order (wheel before, wheel after, click before, click after): `Notes 0`, `1`, `0`, `1` |
| `wheel-huge-step.png` | `2e884fb8e6203647f89a25069f2fbe0efb25aa478c7ea04bed0da426a1f41d2d` | the clip's own step menu opened at the wheel pixel: `Step 158611 Chance`, `Step 158611 Ratchet` |

- **The small clip shows the edited step.** Both entry points start from an empty strip and leave exactly one
  lit button, at the pixel under the pointer; the test asserts the same thing numerically (note at the exact
  step, nothing on the next one).
- **The large clip cannot show a lit button, so the resulting state is shown instead.** At 5,592,405 steps no
  button of the strip is a whole pixel wide (`beatStepCountToPaint` caps how many are painted,
  `src/gui/clips/MidiClipView.cpp:764`), which is why round 1's capture looked untouched. The observable
  resulting state is the Inspector's note count, which only the driven interaction can change: the test
  asserts the clip is empty at that step immediately before the event, and the capture after it reads
  `Notes 1` for both the wheel and the click.
- **The step under the wheel is identified by the app itself.** `wheel-huge-step.png` is the clip's step menu
  opened at the wheel's pixel; it names `Step 158611`, i.e. 1-based over the 0-based index 158610 - the exact
  step the fixed wheel edits (the test's `exact`). The pre-fix float index at that pixel was 158611, which the
  same menu renders as `Step 158612`: the neighbour, and the step the RED run finds empty.
- **The crops are derived from the captures above**, by `LOGDIR2/crop.py` (Pillow, 6 px white separator, top =
  before, bottom = after; the script records the crop boxes). Nothing was drawn or annotated into them.

## Self-check

- **The large-clip capture has no visible edited step - answered.** A lit button cannot exist there
  (`:764`); the resulting state is the Inspector count (`huge-notes-before-after.png`,
  `wheel-huge-after.png`, `click-huge-after.png`) plus the app's own step naming at the same pixel
  (`wheel-huge-step.png`). The numeric red/green contract is unchanged (`test-6-red-4b.log` EXIT 8,
  `test-7-green-4b.log` EXIT 0).
- **The click interaction and its resulting state are now captured - answered.** `click-small-before.png` →
  `click-small-after.png` (`click-small-step.png` for the 2x pair) and `click-huge-before.png` →
  `click-huge-after.png`, driven by `aSmallBeatClipClicksTheStepUnderTheCursor` (`:365`) and
  `aClickFarAcrossAHugeBeatClipTogglesTheStepUnderTheCursor` (`:442`); the capture happens after the event,
  not before it.
- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, twice. Round 1 RED
  before the fix (`test-2-red.log`, EXIT 8: `Actual (note->getVolume()): 0` / `Expected (5)` and
  `'clip->noteAtStep(exact) == nullptr' returned FALSE`), and round-2 RED with the committed patch reversed
  (`step4b.log`: `DIFF_EXIT=0`, `REVERSE_EXIT=0`, `BUILD_RED_EXIT=0`, `TEST_RED_EXIT=8`, `APPLY_EXIT=0`,
  `BUILD_GREEN_EXIT=0`, `TEST_GREEN_EXIT=0`; `test-6-red-4b.log` = `Totals: 7 passed, 2 failed`, both failing
  in the huge-clip cases at `MidiClipStepMenuTest.cpp:431` and `:470`). GREEN after restoring the patch:
  `test-7-green-4b.log`, 1/1 passed.
- **The test is deterministic.** No sleeps, timers, wall-clock bounds or threads (verified: no `QSKIP`,
  `QEXPECT_FAIL`, `qSleep`, `QTest::qWait`, `sleep` in the file). The inputs are constants (5,592,405 steps,
  16 bars, 128 px per bar, `width / 8` for the controls), the expected index is `(x - 2) * steps / (width - 4)`
  in `qint64` on the width the test read back, and the divergence pixel is found by arithmetic
  (`firstFloatStepDivergence`, `:146`), not by timing. The interactions are `QCoreApplication::sendEvent` of
  constructed `QWheelEvent`/`QMouseEvent`, the same seam the file's pre-existing step-menu case uses for its
  `QContextMenuEvent`. The captures are gated on `ZENE_SHOT_DIR` and use a `QTimer::singleShot(0, ...)` to
  grab the popup that the same call opened - an event-loop turn, not a delay.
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
  small-clip controls and the three pre-existing cases in the file show.
- **Realtime, undo and commands.** Both handlers are GUI-thread only; nothing new runs on the audio thread
  and no allocation, lock, wait or log was added to a render path. The click path records exactly the
  journal checkpoint it recorded before (`m_clip->addJournalCheckPoint()` in its `else` branch); the wheel
  path's journal behaviour is unchanged (it never recorded one). No control command was added or altered, so
  `ControlCommandsSnapshot` does not move.
- **Registration and gates.** `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
  `check-namespace`, `no-tautology`, `doc-figures`, `complexity` and `file-length` are all PASS
  (`gates-1.log`, `RESULT: PASS`, `EXIT=0`, `5 changed files`); the inherited file is registered with its
  reason in `tests/upstream-modifications.txt`. The worktree is clean (`git status --short --untracked-files=all`
  prints nothing after the commit); the untracked `Testing/` directory the reviewer saw is gone, and no file
  was left behind.
- **Portability.** The events are built with `QWheelEvent(QPointF pos, QPointF globalPos, QPoint pixelDelta,
  QPoint angleDelta, Qt::MouseButtons, Qt::KeyboardModifiers, Qt::ScrollPhase, bool)` and
  `QMouseEvent(QEvent::Type, QPointF localPos, QPointF globalPos, Qt::MouseButton, Qt::MouseButtons,
  Qt::KeyboardModifiers)`, both present in Qt 5.12+ and Qt 6; the capture path uses `QDir` and `QImage`
  (`QPixmap::save`), no Qt-6-only API; no `windows.h` names, no `std::filesystem`.
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE.** The pre-fix float index is quoted above
  (`:621-625` and `:552-555`), and the RED runs on this tree (`test-2-red.log`, `test-6-red-4b.log`, both
  EXIT 8) show the wrong step being edited, so there is nothing already fixed and nothing false about the
  finding - only its "off by hundreds" is corrected to one step in the evidence above.
- **Not claimed.** The window captures cannot show the numeric drift itself, and the large clip's strip shows
  no button at all; the wide case's numeric proof is the red/green test output, and the images show the
  entry point driven and the resulting state it leaves.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p23-157`
  (`LOGDIR2/submit-check-1.log`, `EXIT=0`; re-run after the report commit: `LOGDIR2/submit-check-2.log`,
  `EXIT=0`): `PASS` for commits on the branch, clean tree, report, tests added or changed, and gates;
  `RESULT: PASS - submit`. The proof manifest is `LOGDIR2/proof.json` (unit `new-p23-157`, 15 artifacts: two
  `regression-test` with red 8 / green 0, twelve `screenshot` with their sha256 and driver command, one `log`).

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
