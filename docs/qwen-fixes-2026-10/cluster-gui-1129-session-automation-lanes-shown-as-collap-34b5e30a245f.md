FIXED

# Cluster gui-1129: after confirming an owner's removal, Ctrl+Z did not bring the owner and its lane back

**Verdict: FIXED** (REAL). Round 3 found the cause of what the sweep saw. Rounds 1 and 2 hardened the journal
capture (round 1: warn when no undo was recorded; round 2: a user removal is no longer held to the control
surface's 64 KiB bound). Both stay. Neither explains the sweep, though: the sweep saw the **stock** confirmation
("could not be recovered"), not the new "Undo could not be recorded" warning, so the inverse **was** recorded. The
keypress was what got lost.

## Root cause

* `src/gui/tracks/TrackOperationsWidget.cpp` `confirmRemoval()` (base: `QMessageBox mb;` ...
  `return mb.exec() == QMessageBox::Ok;`) ran an **unparented** modal box. When `exec()` returned, the box was
  destroyed and no application window was active again.
* Undo is the main window's `edit_undo` action (`src/gui/MainWindow.cpp:398-399`, `QKeySequence::Undo`, an
  application shortcut; `tests/src/gui/MixerMaskingReportWindowTest.cpp:429` asserts `Qt::ApplicationShortcut`).
  Qt only delivers an application shortcut when one of the application's windows has focus. With no focus window,
  the user's Ctrl+Z went nowhere, and the owner and lane stayed removed even though their inverse was on the
  journal.
* The regression run with the fix reversed shows this: `QGuiApplication::focusWindow()` is null right after the
  OK click (`test-6-reverted.log`: `'focus != nullptr' returned FALSE`).

## Fix (`src/gui/tracks/TrackOperationsWidget.cpp`)

* A file-local helper, `answeredOk(QMessageBox&, QWidget* owner)`, runs `exec()` and then, **whatever the answer**,
  calls `owner->window()->activateWindow()`. That gives keyboard focus back to the window that holds the arranger
  (the main window, or a detached editor's window; the application shortcut works from either).
* Both boxes, `confirmRemoval()` and `confirmUnrecoverableRemoval()`, are now parented to `window()` and both use
  `answeredOk`. The two paths into the removal behave the same.
* The stock text said "After removing a track, it can not be recovered", which is false now that Ctrl+Z restores
  it. It now reads: "Are you sure you want to remove track "%1"? Undo (Ctrl+Z) brings it back." The case where no
  undo can be recorded still gets its own explicit warning (round 1).
* Round 2's `UserRemovalSnapshotLimit` bound and round 1's unrecoverable-removal warning are unchanged.
* No audio-thread code, no new control command, no header change, no change to saved data. Undo is still one step.

### About the reviewer's criterion "restore even when capture fails"

That criterion rests on a false premise. After round 2, the capture for a user removal fails in one case only:
the journal is not recording (`src/core/ControlReversibility.cpp:170-177`). By design, no undo step can exist in
that state, so nothing can be "restored". The removal therefore asks first ("Undo could not be recorded ...
Remove them anyway?", Cancel is the default), and `aRemovalThatCannotBeUndoneIsConfirmedAndCancelKeepsTheTracks`
covers that. The defect a user actually hits, a recorded undo that Ctrl+Z could not reach, is what round 3 fixes.

## Regression test

`tests/src/gui/AutomationLaneChildGuiTest.cpp`, `ctrlZAfterConfirmingTheRemovalRestoresTheOwnerAndLane`. It
replays the reported workflow:
1. Turns the stock confirmation on (`trackdeletionwarning=1`) and makes the main window active.
2. Picks the real Actions-menu item "Remove this track" on the owner with an automation lane. The modal box is
   answered OK from a 0 ms timer inside its own event loop, so there is no wall-clock wait.
3. Asserts that the box was shown and that the owner and lane are gone.
4. Asserts that a window has keyboard focus, then sends **Ctrl+Z as a key** (`QTest::keyClick(focusWindow, Key_Z,
   ControlModifier)`), not `control.undo`.
5. Asserts that the owner and the lane exist again and that `owner->automationLaneChildren() == {lane}`.

No sleeps and no clocks. The only test-side support change: the existing optional `ZENE_TEST_SHOT` grab in
`removeThroughMenu` now fires for any answer (it is used only when the variable is set), and the new test can save
the main window after the undo (`ZENE_TEST_SHOT_RESTORED`).

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-automation-lanes-shown-as-collap-34b5e30a245f.r3/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED (test before fix) | `cmake --build build --target zene AutomationLaneChildGuiTest -j4` (build-1.log) / `cd build/tests && ctest -R AutomationLaneChildGuiTest --output-on-failure` (test-1-red.log) | 0 / **8**: `ctrlZAfterConfirmingTheRemovalRestoresTheOwnerAndLane() 'focus != nullptr' returned FALSE`, 15 passed 1 failed |
| fix patch | `git diff -- src/gui/tracks/TrackOperationsWidget.cpp > logs/fix.patch` | 0 |
| GREEN build | `cmake --build build --target zene AutomationLaneChildGuiTest -j4` (build-5-final.log) + `cmake --build build --target TrackViewDeferredLifetimeTest TrackGripContrastTest -j4` (build-5b.log) | 0 / 0 |
| GREEN family | `cd build/tests && ctest -R 'AutomationLaneChildGuiTest\|TrackViewDeferredLifetimeTest\|TrackGripContrastTest' --output-on-failure` (test-5-final.log) | 0 (3/3 passed) |
| 4b reverse | `git apply -R logs/fix.patch` | 0 |
| 4b build, fix reversed | `cmake --build build --target zene AutomationLaneChildGuiTest -j4` (build-6-reverted.log) | 0 |
| 4b test, fix reversed | `cd build/tests && ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` (test-6-reverted.log) | **8**: `'focus != nullptr' returned FALSE. (no window has keyboard focus after the confirmation, so Ctrl+Z goes nowhere)`, 15 passed 1 failed |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b build, fix restored | same build (build-7-restored.log) | 0 |
| 4b test, fix restored | same ctest (test-7-restored.log) | **0** (1/1 passed) |
| GUI harness (screenshots) | `cd build/tests && ZENE_TEST_SHOT=logs/confirm-box.png ZENE_TEST_SHOT_RESTORED=logs/restored-after-ctrlz.png ./AutomationLaneChildGuiTest ctrlZAfterConfirmingTheRemovalRestoresTheOwnerAndLane` (shot-1.log) | 0 (3 passed, 0 failed) |
| gates | `python3 -I feature_check.py <worktree>` (gates-2.log) | 0, RESULT: PASS (gates-1.log, before the test was compacted, failed only on file-length at 501 lines) |

GUI evidence: the driver is the test binary above; the control socket has no key or menu driver, so it was not
used.
* `logs/confirm-box.png` (sha256 `11434c0ff7884e50fcefea533818b8282f4b1e94aab62b5993f02c5a5aed358d`): the stock
  confirmation with the new text, grabbed while modal.
* `logs/restored-after-ctrlz.png` (sha256 `e9df02bfb56ead5a4f4d76c2f489ebd0bc189cfdcd441ece9db22fa136f9a0a2`): the
  main window after the Ctrl+Z keypress, with the TripleOscillator owner and its "Osc 1 volume" lane row directly
  beneath it.

## Self-check

* Fails without the fix, passes with it: reversed EXIT=8 (test-6-reverted.log; also RED test-1-red.log), restored
  EXIT=0 (test-7-restored.log, test-5-final.log).
* Deterministic: no sleeps or clocks. The box is answered from a 0 ms timer inside its own modal loop, and the
  keypress is sent synchronously to `QGuiApplication::focusWindow()`. `qWaitForWindowActive` waits on a condition,
  not on time, and returns at once on the offscreen platform.
* Complete at the cause, siblings consistent: `TrackOperationsWidget` has two removal boxes, `confirmRemoval` and
  `confirmUnrecoverableRemoval`, and both are parented and restore focus through the same helper. The other
  `removeTrack` entry, the keyboard header path `showActionsMenu()`, reaches the same `removeTrack()`.
  `MixerChannelView::confirmRemoval` (`src/gui/MixerChannelView.cpp:652`) has the same pattern, but it is not
  part of this finding; it is listed below.
* No collateral damage: the only change outside focus handling is the confirmation text. Config keys, the
  "Don't ask again" box and its default (Cancel), the journal, and saved data are unchanged. The family tests
  pass (test-5-final.log).
* Realtime, undo, commands: GUI thread only, one undo step as before, no control command added.
* Registration: `tests/upstream-modifications.txt` has a new line for `src/gui/tracks/TrackOperationsWidget.cpp`
  (the file ends with a newline). No new product file.
* No `QSKIP`, `QEXPECT_FAIL` or other skip was added.
* ALREADY-FIXED / FALSE-POSITIVE evidence: not applicable, the verdict is FIXED (REAL, see Root cause).
* Unverified: behaviour on real X11, Wayland, Windows and macOS window managers. Only the offscreen platform was
  run here. `activateWindow()` is the documented Qt call for this, though some X11 window managers may refuse
  focus stealing, and in this case the box's own parent is being re-activated.

## Other findings

* `src/gui/MixerChannelView.cpp:652` `MixerChannelView::confirmRemoval` builds its own `QMessageBox`, so it may
  leave no active window after it closes, the same way. Not changed here; it is outside this finding.

Delegation: Haiku (3 starts) ran every build, ctest, the reverse/re-apply proof, the screenshot run and the gates,
and reported exit codes, which I checked against the log tails and the two PNGs. I did the diagnosis, the fix,
the test and this report myself, because the fix and the test were each smaller than a full request. Sonnet and
DeepSeek were not used: no multi-file or open-ended work remained.
