ALREADY-FIXED

# cluster gui-1201-tab-pattern-arm-the-track-for-recording--005dcb217181

"The Pattern workspace does not show that Dummy has no sound output" (GUI sweep 050/m0-train-57,
heuristic D-FRS4, `src/gui/MainWindow.cpp:645` in the patrol's numbering). This is the same defect
as cluster `gui-1201-menu-file-run-script-d-frs4-005dcb217181`: the sweep flagged D-FRS4 on the whole
workspace from two different controls, and the cause is one piece of window state, not the Arm button.

## Verdict: ALREADY-FIXED on this branch

Evidence (all seen this session):

1. **The fix is an ancestor of HEAD.** `git log -S"showAudioOutputNotice" -- src/gui/MainWindow.cpp`
   lists `8245018fb7 fix(gui): cluster gui-1201-menu-file-run-script-d-frs4-005dcb217181 - the
   workspace says when its audio output is silent`; `git merge-base --is-ancestor 8245018fb7 HEAD`
   printed `ANCESTOR=yes`. The branch's git status was clean at the start, so nothing is uncommitted.
2. **Code on this branch** (the finding's root cause was "a valid Dummy selection bypasses the
   startup warning and the workspace has no persistent audio-device status"):
   * `src/gui/MainWindow.cpp:683-685` - `finalize()` calls `showAudioOutputNotice()` after the
     failed/invalid-device block, so a valid Dummy selection now reaches a notice.
   * `src/gui/MainWindow.cpp:719-732` - `audioOutputNotice()`: text for a failed start or for
     `AudioDummy::name()`, empty for an audible device.
   * `src/gui/MainWindow.cpp:735-750` - `showAudioOutputNotice()` adds the `audioOutputNotice`
     QLabel with `statusBar()->addPermanentWidget`. The status bar belongs to the MainWindow, so it is
     there in every view, including the Pattern workspace. A search of `src/gui/` for `statusBar`
     finds no shell code that hides it.
3. **The regression test exists and passes here.** `tests/src/gui/AudioOutputNoticeTest.cpp` drives the
   real GUI with the Dummy device (`guitest::startGui`), requires the notice label to be present,
   to name the device and "Settings > Audio", to be visible with width > 0, and to survive a transient
   status message. The sibling commit recorded it failing without its fix (EXIT=8); I did not re-run
   that red state, because this job needs no new fix.
4. **The other half of the root cause is documented behaviour, not a defect.** The finding cites
   `track.set_arm` arming a route with nothing staged. `src/core/ControlCommandsArrangementState.cpp:367-375`
   is the command's description and it already says "a route armed while nothing is staged records
   silence" and points at `record.input_get_state` (`capture_capable`, `capture_open`,
   `input_frames_staged`). That is the intended contract of the control verb. I changed nothing there.

I changed no product code, so there is no regression test of my own and no red/green pair; the
regression test that guards this finding is the existing `AudioOutputNoticeTest`.

## Commands (copied from the logs)

| Step | Command | EXIT |
|---|---|---|
| build | `cmake --build build --target AudioOutputNoticeTest -j4 > logs/build-1.log 2>&1` | 0 |
| test | `cd build/tests && ctest -R AudioOutputNotice --output-on-failure > logs/test-1.log 2>&1` | 0 |

`logs/test-1.log`: `1/1 Test #739: AudioOutputNoticeTest ... Passed 3.48 sec`, `100% tests passed out of 1`.
Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1201-tab-pattern-arm-the-track-for-recording--005dcb217181.r1/logs`.

Not verified: I did not take a screenshot of the Pattern view with the notice, because I changed no GUI
code. The test asserts the notice is visible in the real main window, not the Pattern view specifically.

## Other findings

None.

## Delegation

Delegation: Haiku built `AudioOutputNoticeTest` and ran it with ctest (the two commands above), and
reported the exit codes. I checked its report against the tails of `build-1.log` and `test-1.log`.

## Self-check

* **Regression test fails reverted / passes with the fix:** not applicable to this job, because the verdict is
  ALREADY-FIXED and I changed no product code. The passing run is `ctest -R AudioOutputNotice` EXIT=0
  (`logs/test-1.log`). The red run (EXIT=8 without the fix) is the sibling commit 8245018fb7's own record; I did
  not reproduce it.
* **Determinism:** `AudioOutputNoticeTest` has no sleeps. `guitest::startGui()` (`GuiTestApplication.h`) configures
  the Dummy device, so the running output is the same every run. One assertion polls with
  `QTRY_VERIFY_WITH_TIMEOUT(notice->width() > 0, 5000)` (`tests/src/gui/AudioOutputNoticeTest.cpp:118`), which
  returns as soon as the layout is done; it is a bounded wait on layout, not a timing race.
* **Cause fixed and complete:** the cause is that a valid Dummy device skips the startup check
  (`src/gui/MainWindow.cpp:647-682`). `finalize()` now always reaches `showAudioOutputNotice()`
  (`MainWindow.cpp:685`), and the predicate is the failed-start or Dummy case (`MainWindow.cpp:719-732`). The
  running device is fixed per session (`audio.device_set` applies at next start), so no other caller can make the
  notice stale. Sibling path: the interactive failed-device dialog and the unattended stderr line stay as they
  were (`MainWindow.cpp:651-681`).
* **No collateral damage:** I changed no code. The earlier fix adds a status-bar label only; it touches no project
  or saved-data format and adds no limit.
* **ALREADY-FIXED evidence:** `src/gui/MainWindow.cpp:685`, `:719-732`, `:735-750`; ancestry of 8245018fb7 shown by
  `git merge-base --is-ancestor` (printed `ANCESTOR=yes`); the `track.set_arm` silence behaviour is documented
  contract at `src/core/ControlCommandsArrangementState.cpp:367-375`.
