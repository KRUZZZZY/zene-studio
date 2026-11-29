FIXED

# cluster gui-1129-session-touching-a-mixer-strip-s-fader-p-34b5e30a245f — "The focused pan knob consumes the selected-strip fader shortcut"

Verdict: **FIXED.** The finding is real and was reproduced before any product change: a click on a
strip's pan knob selects that strip *and* leaves the knob with the keyboard, and the pan knob then
nudged its own model and swallowed Up, so the mixer's selected-strip fader shortcut never ran
(`MixerSelectionIdentityTest` exit **8** without the fix, exit **0** with it, section 4).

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
- Why the existing test did not catch it: `tests/src/gui/MixerSelectionIdentityTest.cpp:263` clicks the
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

`tests/src/gui/MixerSelectionIdentityTest.cpp:294`
`MixerSelectionIdentityTest::theFocusedPanKnobLeavesTheArrowKeysToTheSelectedStripsFader` (plus the
local `activateMainWindow()` helper at `:78`, the same one `MixerModesTest` uses):

1. adds a channel and selects Master;
2. `QTest::mouseClick(pan, ...)` — asserts the strip becomes selected (`:315`) **and** that the click left
   the pan knob focused (`:316`), which is the state the sweep was in;
3. `QTest::keyClick(pan, Qt::Key_Up)` — asserts the strip's fader moved up (`:321`), the pan model did not
   move, and the Master fader did not move;
4. `QTest::keyClick(pan, Qt::Key_Down)` — asserts the fader moved back down and Master still did not move.

Without the fix it fails at step 3 with
`FAIL! … 'target->m_volumeModel.value() > faderBefore' returned FALSE. (Up did not move the selected strip's fader)`.

## 4. Commands and exit codes (every line was run in this session; logs in the run's `logs/` folder)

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

## 5. Gates (`gate-1.log`, exit 0)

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

`src/gui/MixerChannelView.cpp` is inherited code, so the change is declared in
`tests/upstream-modifications.txt` (one appended line, file ends with a newline). No new source file
was added, so `tests/fork-sources.txt` is unchanged; `tests/src/gui/MixerSelectionIdentityTest.cpp` is
already registered in `tests/all-sources.txt` and `tests/fork-sources.txt`.

## 6. GUI harness and screenshot (a change under src/gui)

- Command: `cd tests && QT_QPA_PLATFORM=offscreen python3 <logs>/gui/mixer-selection-driver.py ../build/zene <logs>/gui` — exit **0**, `PASS: gui-1129 mixer selection driver (every check held)`
  (`gui-harness-1.log`). It runs the real `zene` binary headless over the control socket:
  `window.set_view mix` (the Mix view's centre panel is the mixer), `mixer.add_channel` (`ch-9`),
  `window.select {channel}` — the command whose own description is "what clicking a track header, a clip
  or a mixer strip does" — `mixer.strip_get`, `window.focus_panel mixer` (the keyboard in the mixer,
  where the sweep pressed Up), then `window.screenshot`.
- Screenshot: `logs/gui/mixer-selected-strip.png`, 1600 x 1000, sha256
  `a36b681dccb67f58df646b9f8a94540b71c8d28b3c650f1fbf7624f68c60a634` (`gui-sha256.txt`). It shows the
  Mix view with Master and Channel 1, Channel 1's strip highlighted as the selected strip and the
  Inspector naming it.
- Limit, stated: the control socket has no key-injection verb (the `window.*` group in
  `tools/mcp-zene-control/zene_control/commands_snapshot.json` has none), so the harness drives the
  click/selection half and renders the resulting state; the key press itself is driven against the real
  widget by the Qt regression in section 3, which clicks the real knob and sends the real key.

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
  (`tests/src/gui/MixerSelectionIdentityTest.cpp:263`) drives `QTest::keyClick(mixer, …)` — the key goes to
  the view, not to the focused control — which is why this bug passed it. Left as it is (weakening or
  re-aiming an existing test is out of scope); the new case covers the real path.
