FIXED

# Cluster gui-1203-session-c-mixer-input-meters-v01-3b4bd1c257a9 - Input-meter captions clipped by their own rectangle

## Verdict: REAL (fixed)

Base commit `30e6778447`, `src/gui/InputChannelMeters.cpp:139-140` (`InputChannelMeters::paintEvent`, the `row` lambda both
meter rows are painted with):

    p.drawText(QRect(bar.left() - Gap / 2, bar.bottom() + 2, BarWidth + Gap, 20), Qt::AlignCenter | Qt::TextWordWrap,
        p.fontMetrics().elidedText(meters[i].label, Qt::ElideMiddle, BarWidth * 3));

Three things together produce the finding's cut:

- the elision budget is `BarWidth * 3` = **66 px** (`BarWidth` = 22, `:59`), but the rectangle the text is drawn into is
  `BarWidth + Gap` = **28 px** (`Gap` = 6, `:60`);
- `QPainter::drawText(QRect, ...)` clips to that rectangle unless `Qt::TextDontClip` is set, so a 66 px string is cut at
  28 px - mid-glyph, not even at an ellipsis;
- `Qt::TextWordWrap` additionally wraps the 66 px string inside the 28 px box, which is why the surviving fragment read
  "ampl." in the patrol's shot rather than the start of the label.

Measured on this tree (log `test-12-red-without-fix.log`): the finding's own state - the minimal 200x260 window, one
record-armed "Sample" track on input 3 - leaves the caption "Sample - In 3", **63 px** in the Caption face
(`tokens::font(tokens::TextRole::Caption)`), in a row with `width() - 3` = **197 px** free, and the window painted
**28 px** of it. That is V01 ("text cut off ... on a short label with free space") with free space to spare: `F03`
(ellipsis on long user data) does not cover it, because this is a cut, not an ellipsis, and the row had room.

## Fix

`src/gui/InputChannelMeters.cpp` only (paint code, `:140-150` now):

    const int roomLeft = bar.left() - Gap / 2;
    const int roomRight = std::min(i + 1 < meters.size() ? bar.left() + pitch : width(), width());
    const int room = roomRight - roomLeft;
    if (room <= 0) { continue; }  // a column past the row's edge has nothing on screen to caption
    const QString caption = p.fontMetrics().elidedText(meters[i].label, Qt::ElideMiddle, room);
    const int shown = std::min(p.fontMetrics().horizontalAdvance(caption), room);
    const int x = std::clamp(bar.left() + BarWidth / 2 - shown / 2, roomLeft, roomRight - shown);
    p.drawText(QRect(x, bar.bottom() + 2, shown, 20), Qt::AlignLeft | Qt::AlignVCenter, caption);

- The elision budget **is** the drawn rectangle's width: a caption's room runs from its own column to the next column's
  start, and to the row's edge for the last one - so a lone armed track really gets the 197 px the finding saw empty,
  while captions never run into a neighbour's.
- Single line, no word wrap: a caption is never wrapped into a box too short for it.
- The caption stays centred under its bar (`BarWidth / 2`), and only a caption whose centred position would leave the
  room is moved inside it - so "In 1".."In 4" and a fitting armed caption keep the pixel positions they had
  (`6..28` in the 28 px column), and only a caption that used to be cut changes.
- `room <= 0` covers a column past the row's edge (more meters than the window holds): nothing of it is on screen, and
  `std::clamp` is never called with an inverted range.

`QFontMetrics::horizontalAdvance` and `std::clamp` are already used in this tree
(`src/gui/ClipEffectsDialog.cpp:354`, `src/gui/ArrangerRulerTempo.cpp:107`); both Qt 5 and Qt 6 have them. No
Qt-6-only API, no platform-specific code. Nothing allocates, locks, waits or logs on the
audio thread: `paintEvent` is GUI-thread painting of a `QDialog`; `poll()` (`:77-105`) still only reads the
`inputreadings::take(Interface)` snapshots. No command, model, save, load, undo or journal code is touched.

## Callers and siblings checked

- Both rows of the window - the capture channels and the armed tracks - are painted by the **same** `row` lambda
  (`:152-153`), so there is one code path and no second site to keep in step.
- The window's other text output, `describe()` (`:108-120`) and the agent's `window.input_meters`
  (`src/gui/ControlCommandsMixerView.cpp:338-370`), report the **unelided** `Meter::label`; neither is touched, so the
  accessible description and the control reply are exactly as before.
- `InputChannelMeters` is the only painter in `src/gui/InputChannelMeters.cpp`; the other meters (`InputLevelMeter.cpp`,
  `MixerWindows.cpp`'s large meters, `LevelBar`) paint into their own full-width rectangles and do not elide captions.
- The empty-state lines ("No capture input", "No record-armed track") are a full-row `drawText` (`:132`) and are not
  changed.

## Regression test

New `tests/src/gui/InputChannelMetersTest.cpp` (198 lines), slot `theCaptionsAreNotClipped`, with helpers
`armedCaptionBand`, `armedRowBand`, `captionInk` and `saveInputMetersProof`. It is its own binary because
`tests/src/gui/MixerStripFeaturesTest.cpp`, the existing test file for this window, is already at the file-length
ratchet: adding the test there turned gate `file-length` red (`gates-1-feature-check.log`, `NEW: new file over 500
lines: tests/src/gui/MixerStripFeaturesTest.cpp (531)`), so the test lives beside it instead.

The test drives the product, not a helper:

1. it opens the window through the **menu entry itself** - `ShellCommandMenus::populateChannel` and
   `Mixer View > Input Meters...` (`test::menuAction(...)->trigger()`) - and fails if that action is missing;
2. it resizes to the finding's 200x260, renames the song track to "Sample", arms the recorder's route 0 on input 3 and
   calls `window->poll()` - the reported state;
3. it asserts the caption fits the row (`advance <= width - 8`) and that the ink in the caption band is as wide as the
   label's `QFontMetrics` advance (within 8 px): "painted whole". Before the fix the band is 28 px of a 63 px label;
4. it resizes to 420x300 and requires the same full caption, inside the window (reconfiguration path);
5. it disarms, requires `armed()` empty and the row still painted (`No record-armed track`) inside the window
   (exhaustion path).

Determinism: fixed window sizes, fixed strings, the compiled-in Inter face, one `processEvents()` for the window
activation; no timer, sleep, clock, random value, network or audio device. The pixels it measures are painted
synchronously by `QWidget::grab()`. No skip, no `QEXPECT_FAIL`, no weakened assertion.

Test matrix (what was run, and what the test covers):

| path | covered by |
|---|---|
| normal: one armed track, minimum 200x260, free room | step 3, RED before the fix |
| reconfiguration: 420x300 | step 4 |
| exhaustion: no armed track | step 5 |
| crowded columns | same `row` lambda; each caption is elided to its own column and the last one to the row's remaining room, clamped inside it |
| audio thread | not touched: GUI paint only, `poll()` reads the existing atomics |
| platforms | Qt 5/Qt 6 API only (`QFontMetrics::horizontalAdvance`, `QWidget::grab`, `QImage`, `std::clamp`) |
| undo/commands | no command, model, save or undo change |

## Commands and results (all logs in the run's `logs/` folder)

| Step | Command | EXIT / result |
|---|---|---|
| RED, first placement | `cmake --build build --target MixerStripFeaturesTest -j4` | EXIT=0 (`build-1-red-test.log`) |
| RED, first placement | `cd build/tests && ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | EXIT=8, `FAIL! ... 'ink.width() + 8 >= advance' returned FALSE. ("Sample - In 3" is 63 px and the window paints 28 px of it)` (`test-1-red.log`) |
| gates, first placement | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | EXIT=1, `FAIL file-length NEW: new file over 500 lines: tests/src/gui/MixerStripFeaturesTest.cpp (531)` (`gates-1-feature-check.log`) - test moved to its own file |
| registration | `git add tests/src/gui/InputChannelMetersTest.cpp tests/fork-sources.txt tests/CMakeLists.txt`; `bash <logs>/regen-all-sources.sh` | EXIT=0/0, `recipe entries: 3698`, one entry added (`registration.log`; entry diff: only `tests/src/gui/InputChannelMetersTest.cpp`) |
| registration check | `bash tests/all-sources-reproduce.sh` | EXIT=0, `REPRODUCES` (`gates-2-all-sources-reproduce.log`) |
| duplicated fix.patch | `git diff -- src/gui/InputChannelMeters.cpp > <logs>/fix.patch`; `git apply -R <logs>/fix.patch` | EXIT=0; EXIT=0 (`4c-revert.log`) |
| 4b RED build | `cmake --build build --target InputChannelMetersTest -j4` | EXIT=0 (`build-12-red-without-fix.log`) |
| 4b RED | `cd build/tests && ctest -R '^InputChannelMetersTest$' --output-on-failure` | **EXIT=8**, `FAIL!  : InputChannelMetersTest::theCaptionsAreNotClipped() 'ink.width() + 8 >= advance' returned FALSE. ("Sample - In 3" is 63 px and the window paints 28 px of it)` (`test-12-red-without-fix.log`) |
| 4b re-apply | `git apply <logs>/fix.patch` | EXIT=0 (`4c-reapply.log`) |
| 4b GREEN build | `cmake --build build --target InputChannelMetersTest zene -j4` | EXIT=0 (`build-13-green-final.log`) |
| 4b GREEN + screenshot | `cd build/tests && QT_QPA_PLATFORM=offscreen INPUT_METERS_PROOF_PNG=<logs>/shots/input-meters-caption.png ctest -V -R '^InputChannelMetersTest$'` | **EXIT=0**, `1/1 Test #531 ... Passed 2.73 sec`; `QINFO ... captured the Input Meters window with window.screenshot, window=active`; sha256 `8caa01f37f477efd1e1565d22f9a6f5e50beb9c813abd1a7b2b5cb1bdb30667a` (`test-13-green-final.log`) |
| family | `cd build/tests && ctest -R '^(InputChannelMetersTest\|MixerStripFeaturesTest\|InputChannelMeterTest\|InputChannelRingTest\|MixerWindowsTest\|MixerMeteringTest\|MixerModesTest)$' -j2 --output-on-failure` | EXIT=0, 7/7 passed (`test-14-family-final.log`) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **EXIT=0**, `RESULT: PASS` - 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity "no new item in your files", file-length "no new item in your files") (`gates-3-feature-check.log`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen PYTHONPATH=tests python3 tests/control-mixing-strip-features.py build/zene` | EXIT=0, `PASS: strip features control-surface driver (every check held)` - `window.input_meters opens the window and answers its meters: ok` (`gui-1-control-mixing-strip-features.log`) |

### Re-verification in the closing session (fresh logs)

The whole chain was re-run in the session that wrote this section, from the committed tree
(`a89b316fd4`, clean `git status`), so every line below is backed by a log written then. Because the fix is already
committed, the RED patch is the fix's own product diff (`git diff 30e6778447 fb7c3cec17 -- src/gui/InputChannelMeters.cpp`),
which is byte-identical to the working-tree diff the earlier table reverted.

| Step | Command | EXIT / result |
|---|---|---|
| patch | `git diff 30e6778447 fb7c3cec17 -- src/gui/InputChannelMeters.cpp > <logs>/verify-fix.patch` | EXIT=0, 35 lines |
| RED revert | `git apply -R <logs>/verify-fix.patch` | EXIT=0, `git status` shows only `M src/gui/InputChannelMeters.cpp` (`4d-revert.log`) |
| RED build | `cmake --build build --target InputChannelMetersTest -j4` | EXIT=0 (`build-14-red-verify.log`) |
| RED run | `cd build/tests && ctest -R '^InputChannelMetersTest$' --output-on-failure` | **EXIT=8**, `FAIL! : ... 'ink.width() + 8 >= advance' returned FALSE. ("Sample - In 3" is 63 px and the window paints 28 px of it)` at `InputChannelMetersTest.cpp(172)` (`test-15-red-verify.log`) |
| GREEN re-apply | `git apply <logs>/verify-fix.patch` | EXIT=0, `git status` clean (`4d-reapply.log`) |
| GREEN build | `cmake --build build --target InputChannelMetersTest zene -j4` | EXIT=0 (`build-16-green-verify.log`) |
| GREEN run + capture | `cd build/tests && QT_QPA_PLATFORM=offscreen INPUT_METERS_PROOF_PNG=<logs>/shots/input-meters-caption-verify.png ctest -V -R '^InputChannelMetersTest$'` | **EXIT=0**, `Passed 2.67 sec`; `QINFO ... captured the Input Meters window with window.screenshot, window=active`; sha256 `8caa01f37f477efd1e1565d22f9a6f5e50beb9c813abd1a7b2b5cb1bdb30667a` (`test-17-green-verify.log`) |
| family | `cd build/tests && ctest -R '^(InputChannelMetersTest\|MixerStripFeaturesTest\|InputChannelMeterTest\|InputChannelRingTest\|MixerWindowsTest\|MixerMeteringTest\|MixerModesTest)$' -j2 --output-on-failure` | EXIT=0, 7/7 passed (`test-18-family-verify.log`) |
| GUI harness | `QT_QPA_PLATFORM=offscreen PYTHONPATH=tests python3 tests/control-mixing-strip-features.py build/zene` | EXIT=0, `PASS: strip features control-surface driver (every check held)`, `window.input_meters ... ok` (`gui-4-harness-verify.log`) |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | EXIT=0, `RESULT: PASS`, 8 gates PASS (`gates-4-verify.log`) |

The test was proven in both directions twice: once while it sat in `MixerStripFeaturesTest.cpp`
(`4b-apply-revert.log` / `test-4b-red-without-fix.log` EXIT=8, `4b-reapply.log` / `test-7-green-final.log` EXIT=0), and
again after it moved to `InputChannelMetersTest.cpp` (the 4b pair in the table above). An earlier iteration of the test
failed its own exhaustion step because the `No record-armed track` line is centred in the whole row, not in the caption
band (`test-2-green.log`); the test was corrected to scan `armedRowBand` and nothing in the product changed for it.

## Screenshot

`logs/shots/input-meters-caption.png`, 200x260, sha256
`8caa01f37f477efd1e1565d22f9a6f5e50beb9c813abd1a7b2b5cb1bdb30667a`. The driver is the test's own `window.screenshot`
call (`window=active`, the product's command from `src/gui/ControlCommandsShell.cpp:393-427`) after it triggered
`Mixer View > Input Meters...` and armed the track; the image shows the armed row's caption "Sample - In 3" painted in
full at the lower left of the window, where the finding's capture showed "ampl.".

## Self-check

Every item below was re-run in the closing session against the committed tree; the fresh logs are
`build-14-red-verify.log`, `test-15-red-verify.log` (EXIT=8), `build-16-green-verify.log`, `test-17-green-verify.log`
(EXIT=0), `test-18-family-verify.log` (EXIT=0, 7/7), `gui-4-harness-verify.log` (EXIT=0) and `gates-4-verify.log`
(EXIT=0); the exit summary is `gates-6-summary.log`. The closing-session table above carries the commands and exits.

Answers to the pre-submit ASK items, by name:

- *The regression test fails reverted and passes with the fix, with exit codes* - closing-session table, rows RED run
  (EXIT=8) and GREEN run (EXIT=0); also the first two bullets below.
- *The test is deterministic* - third bullet: fixed sizes, compiled-in face, fixed strings and channel, synchronous
  `grab()`; no clock, sleep, timer or random.
- *The fix is at the cause and complete* - fourth bullet: one lambda paints both rows, the elision budget is the drawn
  rectangle's width, `room <= 0` guards an off-row column.
- *No collateral damage* - fifth bullet: no save/load, model, command, undo or journal code touched; the seven-test
  family and the pre-existing input-meters assertion stay green.
- *Verdict evidence for ALREADY-FIXED / FALSE-POSITIVE* - first and last bullets: the base tree's
  `src/gui/InputChannelMeters.cpp:139-140` still cuts the caption, so the verdict is FIXED, not one of those.

- **Verdict REAL, with the code that shows it.** `src/gui/InputChannelMeters.cpp:139-140` at base `30e6778447`: a
  66 px elision (`BarWidth * 3`) drawn into a 28 px rectangle (`BarWidth + Gap`) with `Qt::TextWordWrap`. The RED run
  measures the result on the finding's state: 28 px painted of a 63 px label (`test-12-red-without-fix.log`).
- **The regression test fails without the fix and passes with it, with exit codes.** Without the product change:
  build EXIT=0 (`build-12-red-without-fix.log`), ctest EXIT=8 with the assertion above
  (`test-12-red-without-fix.log`). With it: build EXIT=0 (`build-13-green-final.log`), ctest EXIT=0
  (`test-13-green-final.log`). The revert/re-apply commands are `git apply -R` EXIT=0 / `git apply` EXIT=0
  (`4c-revert.log`, `4c-reapply.log`).
- **The test is deterministic.** Fixed 200x260 and 420x300 sizes, the compiled-in Caption face, fixed strings, fixed
  arm channel; no clock, sleep, timer, random, network or audio device; the measured pixels come from a synchronous
  `grab()`. No skip and no `QEXPECT_FAIL`.
- **The fix is at the cause and complete.** The budget and the drawn rectangle are now the same number by
  construction; the last column uses the free row space; the earlier columns keep their 28 px and their centred
  position; `room <= 0` guards a column that is off the row. Both rows of the window use the one lambda, so both are
  fixed together. The accessible description and `window.input_meters` still carry the full label.
- **No collateral damage.** No save/load, model, command, undo or journal code is touched, so old projects load
  exactly as before and no new limit rejects a caller. A caption that fits its column is painted at the same pixels as
  before (left-aligned inside the 28 px room centred under its bar); only a caption that was being cut changes, and it
  changes to its full text or, when the column really is too narrow, to an ellipsis inside that column. The family run
  of the seven related tests is green (`test-14-family-final.log`), including the pre-existing
  `MixerStripFeaturesTest::theInputMetersWindowShowsEachInput` for the same window.
- **Registration and gates.** The new test file is in `tests/fork-sources.txt` and in the regenerated
  `tests/all-sources.txt` (recipe output; `REPRODUCES`), and `tests/CMakeLists.txt` builds it with
  `QT_QPA_PLATFORM=offscreen`. `feature_check.py` prints `RESULT: PASS`, exit 0 (`gates-3-feature-check.log`). No gate
  limit, baseline or test was weakened.
- **The GUI entry point was driven and captured.** The test triggers the real menu action (not a control command) and
  the screenshot was taken by the product's `window.screenshot`; the GUI harness
  `tests/control-mixing-strip-features.py` passes (exit 0).
- **The verdict is FIXED, not ALREADY-FIXED and not FALSE-POSITIVE.** The base tree's
  `src/gui/InputChannelMeters.cpp:139-140` still had the mismatched budget (66 px into a 28 px rectangle): reverting
  only that file's change makes the new test fail with the finding's own numbers (28 px painted of 63,
  `test-12-red-without-fix.log`), and re-applying it makes it pass (`test-13-green-final.log`). Nothing in the base
  tree already elided or widened the caption.

## Other findings

- `ctest -R '^(Mixer|Input)'` in this build tree reports 27 tests "Not Run" (`test-8-family.log`): those binaries had
  never been built here, not a failure of this change. The seven related targets were built and run afterwards
  (`build-8-family.log`, `test-14-family-final.log`).
- `tests/src/gui/MixerStripFeaturesTest.cpp` is at the 500-code-line ratchet (421 code lines before this job), so the
  regression for this window had to go to its own file; that file is worth splitting the next time it needs a test.
