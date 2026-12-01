FIXED

# cluster gui-1129-session-bind-a-control-with-midi-learn-34b5e30a245f — MIDI Learn's armed state had no visible change

## Verdict

REAL, and fixed at the cause.

The Edit > MIDI Learn action **is** a checkable toggle and its check state was already
honest (`MidiLearnGui::setArmed()` / `syncArmedState()` / `MainWindow::updateMidiLearnAction()`
keep `QAction::isChecked()` in step with `MidiLearn::isEnabled()`, and
`tests/src/gui/MidiLearnGuiTest.cpp` pins that). What was missing was the *painting*: the
action was created with a static `setup_midi` icon
(`src/gui/MainWindow.cpp:446` before this change), and this theme draws a checkable item's
`QMenu::indicator` in the column the action's icon occupies
(`data/themes/zene/zene.qss:100-118` — `QMenu::indicator` 14x14 with `margin-left: 6px` sits
in the icon gutter, `QMenu::indicator:checked` fills it with `@accent` and
`url(:/zene/check.svg)`). With an icon the indicator is not drawn, so the item painted
**identically** in both states. Measured on the real menu, through the real
`MainWindow` action (probe run, `logs/test-2.log`):

    action 'MIDI Learn' checkable 1 checked 0 icon 0 data 'midi.learn_toggle'
    after arm: checked 1
    item idle 140x44 armed 140x44
    0 differing pixels in 0,0 0x0

The state was set, and nothing on screen said so. The iconless checkable items beside it
("MPE Input", "MIDI Controller Reconnect", "Auto-Warp Dropped Loops") do show their box —
`src/gui/MpeInputAction.cpp:52` adds "MPE Input" with no icon at all.

## The change

`src/gui/MainWindow.cpp:445-461` — the action is added without the icon, and its trigger is
connected explicitly:

```cpp
m_midiLearnAction = edit_menu->addAction(tr("MIDI Learn"));
m_midiLearnAction->setCheckable(true);
connect(m_midiLearnAction, &QAction::triggered, this, &MainWindow::toggleMidiLearn);
```

Nothing else moves: the label stays `MIDI Learn` (the sweep's and the agent surface's
handle), `setData("midi.learn_toggle")` stays, the tooltip stays, the registry command stays,
`MidiLearnGui::instance()->setAction(...)` stays, and `updateMidiLearnAction()`'s
`aboutToShow` refresh stays. No header changed, no control command added, no transaction
touched. The armed tick is kept live by the existing GUI-side sync, so a learn that ends on
the MIDI input thread clears it without reopening the menu (unchanged behaviour).

Rendered item, after the change (from the regression test's own paint, 4x zoom in the log
folder): idle = empty rounded box, armed = accent box with a check, `midi-learn-idle.png` /
`midi-learn-armed.png`.

## Regression test

`tests/src/gui/MidiLearnMenuTest.cpp` (registered in `tests/CMakeLists.txt:1761`), written
before the fix:

* `armingRepaintsTheMenuItem()` — finds the Edit menu's `midi.learn_toggle` action on the
  real `MainWindow`, asserts the label and command id are unchanged, renders the item the
  way the theme paints it (`QMenu` holding that one action, `grab()`), arms through
  `ControlRegistry::instance()->invoke("midi.learn_toggle")` (the command the menu slot
  itself invokes), and requires the armed rendering to differ from the idle one by more than
  20 pixels.
* `disarmingPaintsTheIdleItemAgain()` — arming then disarming must leave **exactly** the idle
  pixels (0 differing pixels), so no marker is left behind and repeated toggles do not drift.

No sleeps, no wall-clock timing, no threads: two synchronous paints of the same action in
one process, deterministic (identical states measured 0 differing pixels, twice).

### Test matrix

| path | covered by |
| --- | --- |
| normal: arm from the menu command, item repaints | `armingRepaintsTheMenuItem` |
| normal: disarm, item returns to the idle pixels | `disarmingPaintsTheIdleItemAgain` |
| failure: `midi.learn_toggle` refuses without a GUI (no `mainWindow`) | unchanged, `src/core/ControlCommandsSettings.cpp:465`; the refusal path in `MainWindow::toggleMidiLearn()` re-syncs the tick |
| failure: a learn that ends on the MIDI input thread clears the tick without the menu | unchanged, `tests/src/gui/MidiLearnGuiTest.cpp` |
| exhaustion / reconfiguration | not applicable: the mode is a boolean with no capacity, and the test toggles twice to prove no drift |
| audio/tool thread | the change is three GUI-thread `QAction` calls in `MainWindow::finalize()`; no core, engine or audio-thread file is touched (see `git show --stat`) |
| platform builds | Qt 5.15 and Qt 6 both: `QMenu::addAction(const QString&)` and the new-style `connect` to a slot, no Qt-6-only API |

## Commands and EXIT codes (all from this session's logs)

RED — test written, product unchanged:

    cmake --build build --target MidiLearnMenuTest -j4 > logs/build-5.log 2>&1        EXIT=0  (BUILD_EXIT)
    cd build/tests && ./MidiLearnMenuTest > logs/test-3-red.log 2>&1                 EXIT=1  (TEST_EXIT)

    FAIL!  : MidiLearnMenuTest::armingRepaintsTheMenuItem() 'differingPixels(idle, armed) > 20'
             returned FALSE. (the armed item paints like the idle one (0 differing pixels))
             Loc: [../../tests/src/gui/MidiLearnMenuTest.cpp(112)]

GREEN — product fix applied:

    cmake --build build --target MidiLearnMenuTest zene -j4 > logs/build-6.log 2>&1   EXIT=0  (BUILD_EXIT)
    cd build/tests && ./MidiLearnMenuTest > logs/test-4-green.log 2>&1               EXIT=0  (TEST_EXIT)
    Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted

Family:

    cmake --build build --target MidiLearnTest MidiLearnThreadTest MidiLearnGuiTest MidiLearnMenuTest -j4 \
        > logs/build-7.log 2>&1                                                      EXIT=0  (BUILD_EXIT)
    cd build/tests && ctest -R MidiLearn --output-on-failure > logs/test-6-family.log 2>&1  EXIT=0  (CTEST_EXIT)
    1/4 MidiLearnTest ....... Passed   2/4 MidiLearnThreadTest ... Passed
    3/4 MidiLearnGuiTest .... Passed   4/4 MidiLearnMenuTest ..... Passed
    100% tests passed out of 4

4b — proof the test catches the bug (`logs/proof-4b.log`):

    git diff -- src/gui/MainWindow.cpp > logs/fix.patch                              EXIT=0  (DIFF_EXIT)
    git apply -R logs/fix.patch                                                     EXIT=0  (REVERSE_APPLY_EXIT)
    cmake --build build --target MidiLearnMenuTest -j4 > logs/build-8-red.log 2>&1   EXIT=0  (BUILD_EXIT)
    cd build/tests && ./MidiLearnMenuTest > logs/test-7-red-proof.log 2>&1          EXIT=1  (RED_TEST_EXIT)
      Totals: 3 passed, 1 failed, 0 skipped — armingRepaintsTheMenuItem at line 112
    git apply logs/fix.patch                                                        EXIT=0  (APPLY_EXIT)
    cmake --build build --target MidiLearnMenuTest -j4 > logs/build-9-green.log 2>&1 EXIT=0  (BUILD_EXIT)
    cd build/tests && ./MidiLearnMenuTest > logs/test-8-green-proof.log 2>&1        EXIT=0  (GREEN_TEST_EXIT)
      Totals: 4 passed, 0 failed, 0 skipped

Registration:

    bash tests/all-sources-reproduce.sh > logs/gate-allsources-1.log                 EXIT=1  (missing the new path)
    bash tests/all-sources-reproduce.sh > logs/gate-allsources-2.log                 EXIT=0  (REPRODUCES)

Gates:

    python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-feature-check.log
    EXIT=0
      PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
           no-tautology / doc-figures / complexity / file-length
      RESULT: PASS

## Registration

* `tests/src/gui/MidiLearnMenuTest.cpp` — new test source, registered in `tests/all-sources.txt`
  (where its sibling `tests/src/gui/MidiLearnGuiTest.cpp` is registered), inserted at the
  position the manifest's own recipe emits; `all-sources-reproduce.sh` prints REPRODUCES.
* `tests/CMakeLists.txt` — registers the test.
* `src/gui/MainWindow.cpp`, `tests/CMakeLists.txt` — declared in
  `tests/upstream-modifications.txt` with this cluster's reason.

## Interface evidence

The screenshot artifacts are `logs/midi-learn-idle.png` and `logs/midi-learn-armed.png`: the
item as this theme paints it, rendered through the real `MainWindow` action (the same
`QAction` the Edit menu holds) by the regression test itself:

    ZENE_MIDI_LEARN_SHOT_DIR=<log dir> ./MidiLearnMenuTest        (build/tests, EXIT=0)

Idle = an empty 14x14 rounded box in the icon gutter, armed = the same box filled with the
accent colour and a check glyph. That is the on/off distinction the sweep could not see.

The interactive harness (`ux-sweep/gui.py`, the sweep's own driver) was tried first and does
not settle the question on this box:

* the first start produced no window: `Xvnc` aborted in the nvidia/EGL GL init ("Could not
  find any render nodes", "Failed to initialize DRI3 extension" — the server's own log was
  scratch and has been removed), and the app then aborted with no display available
  (`logs/gui-2.log`, EXIT=134);
* a later start did come up (`logs/gui-harness-1.log`, `GUI_HARNESS_EXIT=0`, window at
  0,0 1600x1000 on `:60`), and `gui.py click` + `gui.py shot` opened the Edit menu
  (`logs/gui-shot-edit-open2.png`, popup at 58,27 302x657). That instance's menu still painted
  the action's old `setup_midi` icon, so the binary it ran did not carry this change; the link
  visible in this session's log folder is `build-6`'s (`build/zene` mtime 01:23:53) and the
  relink requested for a re-run never got a shared build-pool slot inside this session
  (`logs/build-10-zene.log` is still empty). Why that link missed the recompiled object is
  UNVERIFIED; its capture is therefore not used as evidence.

## Other findings

* The same defect class is still present on the sibling actions in the same menu:
  "Arm MIDI Capture" and "Capture MIDI" carry the static `setup_midi` icon, and the first is
  checkable, so its armed state is likewise invisible. Out of this cluster's scope (its own
  finding, not this one); no change made.
* Any other checkable menu action created **with** an icon (`src/gui/MainWindow.cpp:1389-1391`,
  the View menu's window toggles) has the same invisible tick under this theme. That is a
  theme-level question (`QMenu::icon` and `QMenu::indicator` share one column in
  `data/themes/zene/zene.qss`), not this bug, and is left alone.

## Self-check

**? The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Yes — `logs/proof-4b.log`: `git diff -- src/gui/MainWindow.cpp > logs/fix.patch` EXIT=0,
`git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0, `./MidiLearnMenuTest`
`RED_TEST_EXIT=1` (`armingRepaintsTheMenuItem`, "the armed item paints like the idle one
(0 differing pixels)", `logs/test-7-red-proof.log`); `git apply logs/fix.patch` EXIT=0,
rebuild EXIT=0, `./MidiLearnMenuTest` `GREEN_TEST_EXIT=0` (4 passed,
`logs/test-8-green-proof.log`).

**? The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
No sleep, no timer, no thread, no retry: the test renders the same `QAction` twice through
`QMenu::grab()` (the theme's own paint), between the two it flips the state synchronously
through `ControlRegistry::instance()->invoke("midi.learn_toggle")`, which runs the command
handler on the calling (GUI) thread. Identical states were measured twice at exactly 0
differing pixels (`logs/test-2.log`, `logs/test-4-green.log`), so the comparison is exact
rather than tolerance-based; the arm assertion requires more than 20 of the item's pixels to
change, and the disarm assertion requires exactly 0.

**? The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
The cause is the icon suppressing the theme's check indicator, so the fix removes the icon
from this one action (`src/gui/MainWindow.cpp:445-461`). Callers of the action are unchanged
and still correct: `MidiLearnGui::instance()->setAction(m_midiLearnAction)` (the live tick),
`connect(edit_menu, aboutToShow -> updateMidiLearnAction)` (the reopen refresh),
`toggleMidiLearn()` (invokes `midi.learn_toggle`, re-syncs on refusal), the action's
`setData("midi.learn_toggle")` (the agent surface and `surface_report`), and its tooltip.
The trigger is now an explicit `connect(..., &QAction::triggered, ...)`, the same signal the
`addAction(text, receiver, SLOT(...))` overload wired. Siblings: "Arm MIDI Capture",
"Capture MIDI", "MPE Input", the Controller Templates submenu and the rest of the Edit menu
are untouched — `armingRepaintsTheMenuItem` also pins the label and the command id, so a
rename cannot slip in. `ctest -R MidiLearn` (4 tests) passes.

**? No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
No persistence, file-format, model or command surface changed: the diff is three lines of
menu construction in `src/gui/MainWindow.cpp` (icon argument dropped, explicit connect). The
armed flag was and remains GUI/engine mode state (`midi.learn_toggle` records no
transaction); nothing about how a project, a mapping or a controller template is saved or
loaded reads this action, and no limit or validation was added. The new test creates its own
throwaway home (`guitest::startGui`) and touches no user data.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
Not applicable — the verdict is FIXED; the "not a bug" alternative was measured and rejected
(0 differing pixels between armed and idle, `logs/test-2.log`).
