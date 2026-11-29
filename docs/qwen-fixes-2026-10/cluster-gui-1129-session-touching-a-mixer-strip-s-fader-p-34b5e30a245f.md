FIXED

# cluster gui-1129-session-touching-a-mixer-strip-s-fader-p-34b5e30a245f — "The focused pan knob consumes the selected-strip fader shortcut"

Verdict: **FIXED.** The finding is real and was reproduced before any product change: a click on a
strip's pan knob selects that strip *and* leaves the knob with the keyboard, and the pan knob then
nudged its own model and swallowed Up, so the mixer's selected-strip fader shortcut never ran
(`MixerSelectionIdentityTest` exit **8** without the fix, exit **0** with it, section 4).

Round 2 answers the one send-back: the GUI capture did not show the pan-knob click and the Up key. It now
does - three frames of the real interface, driven by the regression case itself, with the fader before and
after crops whose hashes prove Channel 1 moved and Master did not (section 6).

## 1. The cause, in the code

- The mixer's own shortcuts live on the view: `src/gui/MixerView.cpp:938` (`MixerView::keyPressEvent`)
  sends `Key_Up`/`Key_Plus` to `adjustCurrentFader` (`:940`, `:977`) — the selected strip's fader,
  resolved by `keyboardFader` (`src/gui/MixerView.cpp:541`) so a dimmed "No send" fader moves nothing.
  There is no other definition of the shortcut.
- A strip control that takes the keyboard does not consume the arrows, so they propagate: that is why
  the shortcut works with Mute or Solo focused. A knob is different: `FloatModelEditorBase::keyPressEvent`
  (`src/gui/widgets/FloatModelEditorBase.cpp:423`) handles `Key_Up`/`Key_Down`/`Key_Left`/`Key_Right`
  and calls `ke->accept()`, so the key stops at the knob. `Knob` derives from `FloatModelEditorBase`
  and does not override it.
- The strip's filter (`src/gui/MixerChannelView.cpp:262`, `MixerChannelView::eventFilter`) selected the
  strip on `MouseButtonPress` and on `FocusIn` but intercepting only Tab/Backtab, so nothing handed the
  fader keys to the view. The strip's own contract already said they belong to the mixer:
  `src/gui/MixerChannelView.cpp:276-278` — "the mixer's own shortcuts (Left/Right, Up/Down) follow the
  focus, not a strip clicked earlier" — and `docs/050-features/Q050-068.md:9` says the same for the
  focus-selection.
- Why the existing test did not catch it: `tests/src/gui/MixerSelectionIdentityTest.cpp:295` clicks the
  fader, the pan knob and mute and then does `QTest::keyClick(mixer, Qt::Key_Up)`, i.e. it sends the key
  to the **view**, not to the control the user's keyboard is in. The sweep pressed it in the focused
  knob. The new case sends it where a keyboard sends it.

## 2. The fix (one file, `src/gui/MixerChannelView.cpp`)

`MixerChannelView::eventFilter`'s KeyPress branch (`:281-301`) now hands the mixer's fader keys to the
view after the Tab/Backtab traversal:

- `isSelectedFaderKey` (`:246-257`, file-local) names the keys `MixerView::keyPressEvent` gives the
  fader: `Key_Up`, `Key_Down`, `Key_Plus`, `Key_Minus`.
- For a control in the strip's keyboard order (`focusRank(widget) >= 0`: send, solo, mute, pan, macros,
  fader) that is not the send knob, the strip selects itself if it is not selected already and
  `QCoreApplication::sendEvent(m_mixerView, key)` runs the view's own handler, then the key is accepted
  and the filter returns `true` — the knob no longer sees it.
- The **send knob keeps its keys** (`widget != m_sendKnob`): its model is the selected source's send to
  this strip, and selecting its destination would hide the control being adjusted — the same exemption
  the filter already makes for `FocusIn` (`:274`) and `moveFocusToAdjacentChannel` makes for Ctrl+Tab.
  `MixerModesTest::sendKnobKeepsItsSourceWhileFocused` still passes unchanged (section 4, family run).
- Keys the fader owns itself (PageUp/PageDown/Home/End) are untouched, so `MixerModesTest::mixerControls
  TakeFocusAndAnswerTheKeys` still drives them.
- No header, no new command, no new signal. `include/MixerView.h` is unchanged, so no extra targets
  needed rebuilding for a declaration change.

Realtime: GUI widget event handling only — nothing here runs on the audio thread; no allocation, lock,
wait or log is added to any process/render path. Undo: the click still journals exactly as before
(`FloatModelEditorBase::mousePressEvent`/`mouseReleaseEvent`); a fader step is the same one model move
`MixerView::keyPressEvent` already made, and no undo step is added by the filter.

## 3. The regression test

`tests/src/gui/MixerSelectionIdentityTest.cpp:326`
`MixerSelectionIdentityTest::theFocusedPanKnobLeavesTheArrowKeysToTheSelectedStripsFader` (plus the
local `activateMainWindow()` helper at `:80`, the same one `MixerModesTest` uses, and the capture
helpers `captureWidget()` at `:90` and `showMixerViewForInteraction()` at `:102`):

1. adds a channel and selects Master;
2. `QTest::mouseClick(pan, ...)` (`:357`) — asserts the strip becomes selected (`:358`) **and** that the
   click left the pan knob focused (`:359`), which is the state the sweep was in;
3. `QTest::keyClick(pan, Qt::Key_Up)` (`:364`) — asserts the strip's fader moved up (`:365`), the pan model did not
   move, and the Master fader did not move;
4. `QTest::keyClick(pan, Qt::Key_Down)` (`:380`) — asserts the fader moved back down and Master still did not move.

It also puts the mixer in the sweep's shape (`showMixerViewForInteraction()`: Expanded density with the
pan knob shown, Mix view, `mixerviewoptions::setOptions`, restored at the end) and, only when
`ZENE_GUI_CAPTURE_DIR` is set, saves the frames of section 6 (`captureWidget`). Those helpers add no
assertions and write nothing in a normal run; the capture seam is what makes the GUI evidence come from
the same run that proves the behaviour.

Without the fix it fails at step 3 with
`FAIL! … 'target->m_volumeModel.value() > faderBefore' returned FALSE. (Up did not move the selected strip's fader)`.

## 4. Round 1 commands and exit codes (logs in the `.r1` log folder)

| # | Step | Command | Exit | Log |
|---|---|---|---|---:|---|
| 1 | RED build | `cmake --build build --target MixerSelectionIdentityTest --parallel 4` | 0 | `build-1-red.log` |
| 2 | RED run (test only, no product change) | `cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` | **8** | `test-1-red.log` |
| 3 | GREEN build | `cmake --build build --target MixerSelectionIdentityTest --parallel 4` | 0 | `build-2-green.log` |
| 4 | GREEN run | `cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` | **0** | `test-2-green.log` |
| 5 | Family build (15 targets incl. `zene`) | `cmake --build build --target MixerSendsOnFadersTest MixerModesTest MixerMeteringTest MixerStripFeaturesTest MixerZonesTest MixerPinnedStripsTest MixerInsertLatencyTest MixerWindowsTest MixerBusFreezeMenuTest MixerMaskingReportWindowTest MixerLatencyTextTest KnobKeyboardTest AccessibilityWalkTest MixerChannelPanTest zene --parallel 4` | 0 | `build-3-family.log` |
| 6 | Family run | `cd build/tests && ctest -R '^(MixerSelectionIdentityTest\|MixerModesTest\|MixerMeteringTest\|MixerStripFeaturesTest\|MixerZonesTest\|MixerPinnedStripsTest\|MixerInsertLatencyTest\|MixerWindowsTest\|MixerBusFreezeMenuTest\|MixerMaskingReportWindowTest\|MixerLatencyTextTest\|MixerSendsOnFadersTest\|MixerChannelPanTest\|KnobKeyboardTest\|AccessibilityWalkTest)$' --output-on-failure` | **0** (15/15) | `test-3-family-green.log` |
| 7 | 4b: reverse the product hunks | `git diff -- src/gui/MixerChannelView.cpp > LOG/fix.patch` then `git apply -R LOG/fix.patch` | 0, 0 | `fix.patch` |
| 8 | 4b: rebuild + run reverted | `cmake --build build --target MixerSelectionIdentityTest --parallel 4 && cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` | build 0 (`[100%] Built target MixerSelectionIdentityTest`); test **8** | `build-4-red-reverted.log`, `test-4-red-reverted.log` |
| 9 | 4b: restore the hunks | `git apply LOG/fix.patch` | 0 | — |
| 10 | 4b: rebuild + run restored | same build + ctest as 8 | build 0; test **0** | `build-5-green-reapplied.log`, `test-5-green-reapplied.log` |
| 11 | `zene` rebuilt with the fix | `cmake --build build --target zene --parallel 4` | 0 | `build-6-zene.log` |
| 12 | GUI harness | `cd tests && QT_QPA_PLATFORM=offscreen python3 LOG/gui/mixer-selection-driver.py ../build/zene LOG/gui` | **0** (`PASS: gui-1129 mixer selection driver`) | `gui-harness-1.log` |
| 13 | screenshot digest | `sha256sum LOG/gui/mixer-selected-strip.png` | 0 | `gui-sha256.txt` |
| 14 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1.log` |
| 15 | Pre-submit check, before the commit | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-touching-a-mixer-strip-s-fader-p-34b5e30a245f` | **1** — only "nothing committed", "working tree clean", "report missing" FAILed; gates PASS | `submit-1.log` |
| 16 | Pre-submit check, after the commit | same command | **0** — `RESULT: PASS - submit`, every row PASS | `submit-2.log` |

For rows 8 and 10 the build exit code is not appended to the log (the log is the `&&` chain's); ctest
ran, which requires the build to have returned 0, and the build log ends with
`[100%] Built target MixerSelectionIdentityTest`.

## 4b. Round 2 commands and exit codes (logs in this run's `.r2` log folder)

| # | Step | Command | Exit | Log |
|---|---|---|---|---:|---|
| 17 | Build the case with the capture seam | `cmake --build build --target MixerSelectionIdentityTest --parallel 4` | 0 | `build-1-capture.log`, `build-2-capture.log` |
| 18 | Capture run (the driver: the case alone, captures on) | `cd build/tests && ZENE_GUI_CAPTURE_DIR=<logs>/gui ./MixerSelectionIdentityTest theFocusedPanKnobLeavesTheArrowKeysToTheSelectedStripsFader` | **0** (3 passed) | `test-2-capture-single-case.log`, `test-6-captures-final.log` |
| 19 | Capture hashes + the before/after comparisons | `cd <logs>/gui && sha256sum *.png > <logs>/gui-sha256.txt` then `cmp -s 1-master-fader.png 3-master-fader.png` and `cmp -s 1-target-fader.png 3-target-fader.png` | 0; `cmp` says Master identical, target changed | `gui-sha256.txt` |
| 20 | Whole binary, all cases, captures off | `cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` | 0 (see row 22 for the family) | `test-1-capture.log` |
| 21 | 4b again, with the committed fix: reverse it | `git show bccd10da27 -- src/gui/MixerChannelView.cpp > <logs>/fix.patch` then `git apply -R <logs>/fix.patch` | 0, 0 (`apply.log`) | `fix.patch` |
| 22 | 4b: rebuild + run reverted | `cmake --build build --target MixerSelectionIdentityTest --parallel 4` then `cd build/tests && ctest -R '^MixerSelectionIdentityTest$' --output-on-failure` | build 0; test **8** | `build-3-red-reverted.log`, `test-4-red-reverted.log` |
| 23 | 4b: restore + rebuild + run | `git apply <logs>/fix.patch`, build, same ctest | apply 0, build 0; test **0** | `apply.log`, `build-4-green-reapplied.log`, `test-5-green-reapplied.log` |
| 24 | Family run, final code | `cd build/tests && ctest -R '^(MixerSelectionIdentityTest\|MixerModesTest\|MixerMeteringTest\|MixerStripFeaturesTest\|MixerZonesTest\|MixerPinnedStripsTest\|MixerInsertLatencyTest\|MixerWindowsTest\|MixerBusFreezeMenuTest\|MixerMaskingReportWindowTest\|MixerLatencyTextTest\|MixerSendsOnFadersTest\|MixerChannelPanTest\|KnobKeyboardTest\|AccessibilityWalkTest)$' --output-on-failure` | **0** (15/15) | `test-3-family-green.log` |
| 25 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-r2.log` |
| 26 | Pre-submit check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1129-session-touching-a-mixer-strip-s-fader-p-34b5e30a245f` | **0** (see `Self-check`) | `submit-r2.log` |

## 5. Gates (`gate-1.log`, round 1, exit 0)

```
feature-check kads-gui-1129-session-touching-a-mixer-strip-s-fader-p-34b5e30a245f (base 34b5e30a2, 3 changed files; logs in <worktree>/build/feature-check)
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

Round 2 re-ran the same command after the capture seam and this report (`gate-r2.log`, 5 changed files,
EXIT=0): the same eight PASS rows and `RESULT: PASS`.

`src/gui/MixerChannelView.cpp` is inherited code, so the change is declared in
`tests/upstream-modifications.txt` (one appended line, file ends with a newline). No new source file
was added, so `tests/fork-sources.txt` is unchanged; `tests/src/gui/MixerSelectionIdentityTest.cpp` is
already registered in `tests/all-sources.txt` and `tests/fork-sources.txt`.

## 6. GUI capture of the interaction (a change under src/gui)

The send-back was that the round-1 capture showed a strip selected through `window.select` but never the
pan-knob click or the Up key. This round drives both with the real widgets and captures the frames.

**The driver** is the regression case itself (`tests/src/gui/MixerSelectionIdentityTest.cpp:326`), run
alone from the built binary with `ZENE_GUI_CAPTURE_DIR` set. That variable is the only seam: unset (CI and
every normal run), the helper writes nothing, so no test depends on files.

```
cd build/tests && ZENE_GUI_CAPTURE_DIR=<logs>/gui ./MixerSelectionIdentityTest \
    theFocusedPanKnobLeavesTheArrowKeysToTheSelectedStripsFader        # EXIT=0, 3 passed
```

It runs the real `GuiApplication`/`MainWindow` (tests/src/gui/GuiTestApplication.h), sets the mixer to
the sweep's shape (Expanded density with the pan knob shown on the strip), selects Master with both
faders at 0.5, then - in order - grabs frame 1, sends a real `QTest::mouseClick` at the centre of
Channel 1's pan knob and grabs frame 2, then sends real `QTest::keyClick(pan, Qt::Key_Up)` events (the
first one is asserted to move the fader; nine more only make the move legible at this size) and grabs
frame 3. The frame-3 window capture is the same interface the product shows.

| Frame | File (`logs/gui/…`) | sha256 |
|---|---|---|
| 1: Master selected, both faders level | `1-mixerview-master-selected.png` | `6ee7f24b64cfb2da9078a03e2066ef0f22d234b0766d7f4d9aa3170f675522b0` |
| 2: after the click on Channel 1's pan knob, Channel 1 selected, faders still level | `2-mixerview-after-pan-click.png` | `f652b8d84c294d506d5bb7896fffa03955a2df6a0df0e5816d2385999b89846f` |
| 3: after Up on the focused knob, Channel 1's fader up, Master's where it was | `3-mixerview-after-up.png` | `004d9e9daec7b7cbc929dde64163043ffc460768719bc9dd04190342a5981067` |
| 1: Channel 1's fader, before | `1-target-fader.png` | `5ac12a2908cb0edb0d5df452122e31d7d0a67afec2c0907ec7f911ba2dc7405a` |
| 3: Channel 1's fader, after | `3-target-fader.png` | `a8fac18ec4609879f3b059f25cedced9ba85c0a9a5d5e68fc06d0e21462cca72` |
| 1: Master's fader, before | `1-master-fader.png` | `5ac12a2908cb0edb0d5df452122e31d7d0a67afec2c0907ec7f911ba2dc7405a` |
| 3: Master's fader, after | `3-master-fader.png` | `5ac12a2908cb0edb0d5df452122e31d7d0a67afec2c0907ec7f911ba2dc7405a` |
| 3: whole window | `3-window-after-up.png` | `a499512bcca2d8213e57d0ff35292c30be7aa24aada05807ca1b8915b1124906` |

Hashes are `gui-sha256.txt` (`sha EXIT=0`), which also carries the two comparisons `cmp` appended:
"master fader identical before/after" and "target fader CHANGED (moved)". Both faders start on the same
model value (0.5), so the first frame's two crops are the same image (`5ac12a29…`).

I looked at the three frames. Frame 1: the Master strip carries the selected outline, both handles level.
Frame 2: the outline has moved to Channel 1, both handles still level. Frame 3: Channel 1's handle is
markedly higher, Master's is at exactly the height it had in frame 1, and the pan knob is still centred.
The fader crops make the last point checkable rather than visual: Master's before and after PNGs are
byte-identical while Channel 1's differ. The numeric counterpart is in the same log -
`fader after ten Up presses: target 0.500000 -> 1.581138, master 0.500000 (unchanged), pan 0.000000
(unchanged)` - i.e. +10 dB on the pressed strip (0.5 x 10^(10/20) = 1.5811) and nothing on Master.

**Why the driver is the test, not the control socket** (stated, with the check in
`capability-check.log`): this box has no way to inject a click or a key into a running `zene` from
outside. The `window.*` verbs in `tools/mcp-zene-control/zene_control/commands_snapshot.json` have no
input verb (`script.run` is the sandboxed Lua model API), and every other route is absent -
`Xvfb`, `xvfb-run`, `xdotool`, `at-spi2-registryd` all MISSING, `import pyatspi` →
`ModuleNotFoundError`, no `/tmp/.X11-unix`, `QT_QPA_PLATFORM=offscreen`. So the interaction is driven by
Qt's own event dispatch into the same widgets a user clicks, which is exactly where the fixed filter
sits; the frames above are that run's output, not a mock-up.

Round 1's socket capture is kept for what it does prove - the real binary's Mix view with a strip
selected over the socket (`../gui-1129-…r1/logs/gui/mixer-selected-strip.png`, sha256
`a36b681dccb67f58df646b9f8a94540b71c8d28b3c650f1fbf7624f68c60a634`); it does not show the key press.

## 7. Siblings and edges checked (one `ctest -R` family run, 15/15 pass)

| Control / path into the same handler | Behaviour after the fix | Evidence |
|---|---|---|
| Pan knob (the reported case) | Up/Down move the selected strip's fader; pan does not move | new case, exit 0 |
| Macro knobs (same class, `Knob`) | Same: the fader shortcut wins | same code path (`focusRank >= 4`); family run |
| Solo / Mute buttons | Already propagated the key; now handed on by the filter — same fader move | `MixerSelectionIdentityTest` (existing case clicks mute), `MixerModesTest::mixerControlsTakeFocusAndAnswerTheKeys` |
| Fader focused | Handed to the view, which calls the same `Fader::adjust(modifiers, Up)` for the same strip — identical result | `MixerModesTest::mixerControlsTakeFocusAndAnswerTheKeys` (End/Home/PageUp/Up), exit 0 |
| Send knob (`m_sendKnob`) | Exempt: keeps its own arrows (its model is the selected source's send) | `MixerModesTest::sendKnobKeepsItsSourceWhileFocused`, exit 0 |
| Tab / Shift+Tab / Ctrl+Tab traversal | Unchanged (the traversal runs first, before the new branch) | `MixerModesTest::tabMovesThroughOneStripsControls`, `ctrlTabMovesTheSameControlAcrossChannels`, `ctrlTabDoesNotWrapAtTheMixerEnds`, `sendKnobKeepsItsSourceWhileFocused` |
| A strip whose fader shows "No send" (theme 6) | `keyboardFader` returns null, so the view adjusts nothing and the key is consumed — exactly what `MixerView::keyPressEvent` already did with the view focused | `MixerSendsOnFadersTest`, exit 0 |
| Controls outside the strip's keyboard order (Console section spin boxes, rename field) | Not intercepted: their own keys are untouched | `MixerStripFeaturesTest`, `MixerZonesTest`, exit 0 |
| Accessibility walk / knob keys | `AccessibilityWalkTest`, `KnobKeyboardTest` pass; the pan knob is still a Tab stop with its Dial role and still steps with PageUp/PageDown, Home/End (only the two arrow steps moved to the mixer's shortcut) | `test-3-family-green.log` |

## 8. Data, undo, realtime

- No project data, schema, save or load code was touched; old projects load exactly as before, and no
  new field exists to round-trip.
- Undo: a click on the pan knob still journals as before (one checkpoint, restored on release); the fix
  only forwards a key that already belonged to the view, and `MixerView::keyPressEvent` makes the same
  model move it always made. No control command was added or changed
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json` is untouched).
- Realtime: `MixerChannelView::eventFilter` runs in Qt's widget event dispatch on the GUI thread. No
  allocation, free, lock, wait, I/O or signal was added to any audio-path function; the audio thread
  never runs this code.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Product
  hunks reversed (`git diff -- src/gui/MixerChannelView.cpp > fix.patch`, `git apply -R fix.patch`, both
  exit 0), rebuilt, `ctest -R '^MixerSelectionIdentityTest$'` → **exit 8** with
  `FAIL! … (Up did not move the selected strip's fader)` (`test-4-red-reverted.log`); patch re-applied
  (`git apply fix.patch`, exit 0), rebuilt, same ctest → **exit 0** (`test-5-green-reapplied.log`). The
  first RED run, before any product change, was also exit 8 (`test-1-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It asserts synchronously:
  the press selects the strip, the press leaves the knob focused (`hasFocus()` is set by Qt before the
  press is delivered), then key events injected with `QTest::keyClick` and the model values read at once.
  The only wait is `QTest::qWaitForWindowActive` inside the `activateMainWindow()` helper (the same one
  `MixerModesTest` uses) which waits for a window *state*, not for a duration; there is no `qWait`, no
  sleep and no timer in the case.
- **The GUI proof shows the changed interaction (the round-2 send-back).** Section 6: the driver is the
  regression case run alone (`ZENE_GUI_CAPTURE_DIR=… ./MixerSelectionIdentityTest
  theFocusedPanKnobLeavesTheArrowKeysToTheSelectedStripsFader`, EXIT=0): Master selected (frame 1) → a
  real click on Channel 1's pan knob, Channel 1 selected and both faders still level (frame 2) → real Up
  keys on that focused knob, Channel 1's fader up and Master's untouched (frame 3). Master's before/after
  fader PNGs are byte-identical (`5ac12a29…`), Channel 1's differ (`5ac12a29…` → `a8fac18e…`), and the
  case prints `target 0.500000 -> 1.581138, master 0.500000 (unchanged), pan 0.000000 (unchanged)`. The
  socket cannot inject the click or the key on this box (no input verb; no Xvfb/xdotool/at-spi; see
  `capability-check.log`), which is why the driver is the test - stated in section 6, not glossed over.
- **The fix is at the cause and complete.** The cause is the strip filter handing only Tab/Backtab on; it
  now hands the view's own fader keys on too, using the view's single definition of the shortcut
  (`MixerView::keyPressEvent`) instead of a second copy. Every sibling of the change is in section 7 and
  the whole mixer family (15 ctests) passes.
- **No collateral damage.** No save/load, schema or data code changed; no limit or check was added. The
  one behavioural narrowing is deliberate and is the finding's own contract: while a strip's knob has
  focus, Up/Down are the mixer's fader shortcut (the code comment at `src/gui/MixerChannelView.cpp:276`
  and `docs/050-features/Q050-068.md:9` both say the mixer's own Up/Down follow the focus), so a knob's
  arrow steps now belong to the mixer while PageUp/PageDown/Home/End still step the knob.
- **If ALREADY-FIXED or FALSE-POSITIVE:** not claimed — the verdict is FIXED, with the code above and the
  RED run as the evidence that the defect existed on this branch.
- **Gates, environment note (stated, not hidden).** The complexity gate could not measure in this
  container: `bash tests/complexity-gate.sh --check` exits **2** with `complexity-gate: lizard is not
  installed - run: pip install lizard` (`gate-complexity-direct.log`), so `feature_check.py`'s
  `complexity` row reads PASS because it finds no REGRESSION line to filter, not because the ratchet
  ran. The new code is small by inspection - `isSelectedFaderKey` (a four-case switch) about CCN 5, the
  regression case CCN 1 (no branches), `activateMainWindow()` CCN 3 - and the file the fix changes,
  `src/gui/MixerChannelView.cpp`, is inherited code outside `tests/fork-sources.txt`, so the fork-scope
  ratchet does not measure it (the divergence ledger entry covers it instead). The other seven gates ran
  and passed with exit 0.
- **Pre-submit check** (`submit_check.py`, the command in row 16): `RESULT: PASS - submit`, exit **0**,
  every mechanical row PASS (`submit-2.log`); the five ASK items above are the five answered here. The
  run before the commit (`submit-1.log`, exit 1) failed only "nothing committed", "working tree clean"
  and "report missing".

## Other findings (not fixed here, outside this finding's scope)

- The same extraction applies to the mixer's Left/Right shortcut ("select the channel to the left/right"):
  a focused knob also swallows `Key_Left`/`Key_Right` (`FloatModelEditorBase.cpp:428-429`). Not reported
  and not changed here, because intercepting them would leave a focused pan knob with no arrow step at
  all; the fader shortcut was the reported defect.
- `MixerSelectionIdentityTest::pressingAChildControlSelectsItsStripAndRoutesKeyboardFaderAdjustment`
  (`tests/src/gui/MixerSelectionIdentityTest.cpp:295`) drives `QTest::keyClick(mixer, …)` — the key goes to
  the view, not to the focused control — which is why this bug passed it. Left as it is (weakening or
  re-aiming an existing test is out of scope); the new case covers the real path.
