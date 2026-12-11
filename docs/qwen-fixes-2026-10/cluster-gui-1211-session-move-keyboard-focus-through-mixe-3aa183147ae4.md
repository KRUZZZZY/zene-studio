FIXED

# cluster gui-1211-session-move-keyboard-focus-through-mixe-3aa183147ae4 — "Keyboard strip traversal changes mixer selection but not shell selection"

Verdict: **FIXED.** The finding is real and was reproduced before any product change: with the shell
selection on Master (ch-1), focus on Master's mute, one Ctrl+Tab moved the focus and the mixer's
current strip to Lead (ch-3) while `ShellSelection::channel()` stayed "ch-1"
(`MixerModesTest` exit **8** without the fix, exit **0** with it, section 3).

## 1. The cause, in the code

- Two selection models. `MixerView::m_currentMixerChannel` (mixer strip selection, send-knob
  models, effect-rack page) is set by `src/gui/MixerView.cpp:735` `setCurrentMixerChannel`. The
  shell selection `src/gui/shell/ShellSelection.cpp:149` `setChannel` is what the Inspector and
  Device panel follow (`src/gui/shell/InspectorPanel.cpp:303`,
  `src/gui/shell/DevicePanel.cpp:146` both rebuild on `ShellSelection::changed`).
- The shell selection from a strip was mouse-only: `src/gui/shell/ShellSelection.cpp:171` filters
  `QEvent::MouseButtonPress` and `:186` calls
  `setChannel(control::channelIdOf(Engine::mixer()->mixerChannel(strip->channelIndex())))`.
  Keyboard focus never reaches it.
- Ctrl+Tab dispatch `src/gui/MixerChannelView.cpp:350` (`handleTraversalKey`) calls
  `moveFocusToAdjacentChannel` (`:367`); the old `:379` only did
  `view->setCurrentMixerChannel(other)` (the mixer selection) and `setFocus` at `:392` — no shell
  call. The FocusIn keyboard-entry branch (`:274`, old `:279`) likewise only set the mixer
  selection. The existing test `tests/src/gui/MixerModesTest.cpp:671` asserted only
  `currentMixerChannel()`, never `ShellSelection::channel()`, so the desync passed.

## 2. The fix

`src/gui/MixerChannelView.cpp` (includes `ShellSelection.h`):

- FocusIn branch (`:274`, send knob excluded as before): after selecting the strip, mirror it
  into the shell selection via `control::channelIdOf(mixerChannel())`, guarded so it never
  fires when already in sync. This is the general keyboard-entry path covering Tab traversal,
  Ctrl+Tab's `setFocus` target, and direct programmatic focus; the send-knob exemption is
  unchanged (a send knob belongs to the selected source, `MixerModesTest::sendKnobKeepsItsSourceWhileFocused`).
- `moveFocusToAdjacentChannel` (`:367`): the `from != m_sendKnob` block now also calls
  `ShellSelection::instance()->setChannel(control::channelIdOf(other->mixerChannel()))` before
  `setFocus`, so the shell follows even if the target's FocusIn is not delivered.

`src/gui/MixerView.cpp` + `include/MixerView.h`: the keyboard-selection siblings `Key_Left` /
`Key_Right` (`MixerView::keyPressEvent`, `:989`/`:1000`) now call the new private
`syncShellSelectionWithCurrent()` after moving the strip. It is deliberately **not** inside
`setCurrentMixerChannel`: that setter is also the construction (`MixerView.cpp:318`), rebuild
(`refreshDisplay` restore `:524`), delete (`:840`), bus-create (`:270`) and
`InstrumentTrackView::assignMixerLine` path, and firing the shell there would churn the
Inspector/Device panels and the queued `syncWithMixer` (`MixerView.cpp:120`) on startup/rebuild.
`MixerView` already included `ShellSelection.h`; `MixerChannelView.cpp` gained the include.

Semantics inherited from `ShellSelection::setChannel` (`ShellSelection.cpp:149-159`): with
`ui/followchannel` on it selects the owning track instead (same as a mouse click), and it clears
track/clip. No project/undo/command state: interface state only (`include/ShellSelection.h:41-42`),
no new control command.

Realtime/undo/commands: GUI-thread widget event handling only; nothing on the audio thread
allocates, locks, waits or logs. Undo and the command snapshot are untouched (`tools/.../commands_snapshot.json`
unchanged). No save/load code changed, so old projects load exactly as before.

Siblings checked (all in the 16-target family run, section 3):

| Path | Behaviour after the fix |
|---|---|
| Ctrl+Tab / Ctrl+Shift+Tab (mute, fader) | Focus, mixer current strip **and** shell channel all move together; backward returns all three (`ctrlTabMoves...`) |
| Tab / Shift+Tab within a strip | Unchanged loop; shell already on that strip (FocusIn sync is a no-op when in sync) (`tabMovesThroughOneStripsControls`) |
| Ctrl+Tab from a send knob | Source stays selected in **both** models (`sendKnobKeepsItsSourceWhileFocused`, shell asserted on the source) |
| Ctrl+Tab at first/last channel | No move; focus, mixer strip and shell channel all unchanged (`ctrlTabDoesNotWrapAtTheMixerEnds`) |
| MixerView Left/Right (non-Alt) | Adjacent strip selected and shell synced; Alt+arrows (reorder) untouched |
| Mouse press on a strip | Unchanged: app-wide filter sets the shell, FocusIn guard avoids a second `changed` |
| Send-knob Up/Down forwarding (gui-1129) | `MixerSelectionIdentityTest` green; the filter's fader-shortcut branch is untouched |
| Construction / refreshDisplay restore / deleteChannel / bus.create / assignMixerLine | `setCurrentMixerChannel` itself unchanged — no shell churn on rebuild (by design, section 2) |

## 3. Commands and exit codes (logs in the `.r1` log folder)

| # | Step | Command | Exit | Log |
|---|---|---|---|---:|
| 1 | RED build (tests only, no product change) | `cmake --build build --target MixerModesTest --parallel 4` | 0 | `build-1-red.log` |
| 2 | RED run | `cd build/tests && ctest -R '^MixerModesTest$' --output-on-failure` | **8** | `test-1-red.log` |
| 3 | GREEN build | `cmake --build build --target MixerModesTest --parallel 4` | 0 | `build-2-green.log`, `build-3-green.log` |
| 4 | GREEN run | same ctest | **0** | `test-3-green.log` (an intermediate run, `test-2-green.log`, was exit 8: the send-knob case's own earlier solo-focus had correctly moved the shell to the destination before the Ctrl+Tab under test; the test now re-seeds the source selection at the point under test) |
| 5 | Family build (16 targets incl. `zene`) | `cmake --build build --target MixerSendsOnFadersTest MixerMeteringTest MixerStripFeaturesTest MixerZonesTest MixerPinnedStripsTest MixerInsertLatencyTest MixerWindowsTest MixerBusFreezeMenuTest MixerMaskingReportWindowTest MixerLatencyTextTest MixerSelectionIdentityTest MixerChannelPanTest KnobKeyboardTest AccessibilityWalkTest DevicePanelTest zene --parallel 4` | 0 | `build-4-family.log` |
| 6 | Family run | `cd build/tests && ctest -R '^(MixerModesTest\|MixerSendsOnFadersTest\|MixerMeteringTest\|MixerStripFeaturesTest\|MixerZonesTest\|MixerPinnedStripsTest\|MixerInsertLatencyTest\|MixerWindowsTest\|MixerBusFreezeMenuTest\|MixerMaskingReportWindowTest\|MixerLatencyTextTest\|MixerSelectionIdentityTest\|MixerChannelPanTest\|KnobKeyboardTest\|AccessibilityWalkTest\|DevicePanelTest)$' --output-on-failure` | **0** (16/16) | `test-4-family.log` |
| 7 | 4b: reverse product hunks | `git diff -- include/MixerView.h src/gui/MixerChannelView.cpp src/gui/MixerView.cpp > fix.patch && git apply -R fix.patch` | 0, 0 | `fix.patch` |
| 8 | 4b: rebuild + run reverted | build `MixerModesTest` (0) then same ctest | test **8** | `build-5-red-reverted.log`, `test-5-red-reverted.log` |
| 9 | 4b: restore + rebuild + run | `git apply fix.patch` (0), build `MixerModesTest zene` (0), same ctest | test **0** | `build-6-green-reapplied.log`, `test-6-green-reapplied.log` |
| 10 | GUI capture run (the driver: the case alone) | `cd build/tests && ZENE_GUI_CAPTURE_DIR=<logs>/gui ./MixerModesTest ctrlTabMovesTheSameControlAcrossChannels` | **0** | `test-7-capture.log` |
| 11 | Screenshot digests | `sha256sum <logs>/gui/*.png` | 0 | `gui-sha256.txt` |
| 12 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | `gate-1.log` |
| 13 | Pre-submit check (after the commit; see section 5) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> gui-1211-session-move-keyboard-focus-through-mixe-3aa183147ae4` | **0** | `submit-final.log` |

RED evidence (`test-1-red.log`): `FAIL! ctrlTabMovesTheSameControlAcrossChannels — Actual "ch-1" Expected "ch-3" Loc: MixerModesTest.cpp(706)` and the ends case likewise — the shell stayed on Master while focus and the mixer strip moved to Lead.

## 4. GUI capture (a change under `src/gui`)

The driver is the regression case run alone (`ZENE_GUI_CAPTURE_DIR`, the same seam
`MixerSelectionIdentityTest` uses; section 3 row 10). It focuses Master's mute with the shell
on Master, captures, sends a real `QTest::keyClick(firstMute, Key_Tab, ControlModifier)`
(the changed entry point itself), captures again:

| Frame | File (`logs/gui/…`) | sha256 |
|---|---|---|
| 1: shell + focused strip on Master | `1-before-ctrl-tab.png` | `0e13f004d1e47049ef84a10f87a02929047ea5848a205f370d7e4dfde732562c` |
| 2: after Ctrl+Tab | `2-after-ctrl-tab.png` | `006a8bf3a2e2b2ad3bd653549508f7ef958d9d0051ae316ba9fe2a39013fa61e` |

I opened both frames. Frame 1: Inspector (left) reads **Master**, Master strip outlined in the
selected colour. Frame 2: Inspector reads **Lead** (with its Sends section), the Lead strip is
outlined and the focus ring is on its mute. That is exactly the reported desync fixed: before
the fix frame 2's Inspector still identified Master. The screenshots inspect as the shipped
interface, not a mock-up; the same run asserts `ShellSelection::channel() == ch(1)` numerically.

Why the driver is the test, not the control socket: this box cannot inject a key into a running
`zene` from outside (the `gui-1129` report section 6 records the probe: no input verb in the
snapshot, no Xvfb/xdotool/at-spi, offscreen platform). Qt's own event dispatch into the same
widgets a user's keyboard reaches is where the fixed filter sits; the frames are that run's
output.

## 5. Gates and registration

`gate-1.log` (exit 0), all eight rows PASS (`fork-sources`, `all-sources-reproduce`,
`no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`,
`file-length`). `src/gui/MixerChannelView.cpp`, `src/gui/MixerView.cpp`, `include/MixerView.h`
and `tests/src/gui/MixerModesTest.cpp` are inherited files: five lines appended to
`tests/upstream-modifications.txt`, file ends with a newline. No new source file, so
`tests/fork-sources.txt` is unchanged. No header declaration changed except the added private
helper, rebuilt with every including target in the family build.

## Self-check

- **CRASH GUARD (before anything else):** diff reviewed — the FocusIn guard `channel() != shellChannel`
  before `setChannel` means re-entering the already-selected strip emits no second
  `ShellSelection::changed`; the Ctrl+Tab block is under the existing `from != m_sendKnob` guard,
  so a focused send knob still keeps its source selected and visible. Five full passes
  (family 16/16, RED 8, reapplied GREEN 0, capture 0) with no crash or hang.
- **The regression test FAILS without the fix and PASSES with it:** first RED `test-1-red.log`
  exit 8 (Actual "ch-1", Expected "ch-3" at `MixerModesTest.cpp:706`); 4b reverted
  `test-5-red-reverted.log` exit 8; reapplied `test-6-green-reapplied.log` exit 0. Commands and
  exit codes in section 3; `fix.patch` saved in the log folder.
- **Deterministic, no wall-clock:** assertions are synchronous `QCOMPARE` on
  `ShellSelection::channel()` after `QTest::keyClick` (the same idiom the existing cases use);
  the only wait is the existing `activateMainWindow()` helper's window-active wait. No sleeps,
  no timers, no new skip (`ui/followchannel` is pinned to "0" and restored via `QScopeGuard` /
  explicit restore so `setChannel` does not convert to a track at `ShellSelection.cpp:152`).
- **The GUI proof shows the changed interaction:** section 4 — real `Key_Tab`+Ctrl on Master's
  mute through the changed filter, frames before/after, Inspector Master → Lead, hashes in
  `gui-sha256.txt`, opened and inspected. The socket cannot inject the key on this box (section 4).
- **At the cause and complete:** both keyboard paths into the shell (FocusIn entry and Ctrl+Tab)
  plus the sibling Left/Right view keys; the general `setCurrentMixerChannel` setter is audited
  and deliberately untouched (construction `:318`, rebuild `:524`, delete `:840`, bus-create
  `:270`, track-window assign — firing there would churn panels on rebuild; section 2 table).
  The send-knob exception is preserved in both places.
- **No collateral damage:** no save/load, schema, undo or command changes; `commands_snapshot.json`
  untouched (no command added); old projects load as before (interface state only).
- **If ALREADY-FIXED or FALSE-POSITIVE:** not claimed — verdict is FIXED, with the RED run and
  the code in section 1 as evidence the defect existed on this branch.
- **Gates:** `gate-1.log` exit 0, `RESULT: PASS`, all eight rows PASS; complexity/file-length
  report no new item in these files. Pre-submit `submit_check.py` row 13 of section 3: exit 0,
  `RESULT: PASS - submit` (`submit-final.log`).

## Other findings (not fixed here, outside this finding's scope)

- `MixerView::keyPressEvent` Delete/Insert/Enter/Return act on the mixer-selected strip, which
  the FocusIn sync now also mirrors to the shell; no desync remains on the paths I traced.
- The `ctrlRightClickDoesNotSelectAnotherStrip` case deliberately does not select on a
  Ctrl+right-click press; whether the app-wide mouse filter should select there is a separate
  question, untouched here.
