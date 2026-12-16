FIXED

## Verdict
REAL bug, fixed. `MainWindow::updateMidiRetroCaptureActions()` enabled the
Capture MIDI action only when `events_buffered > 0`, and it ran only on Edit
menu `aboutToShow` (and on a failed arm toggle), so an initially empty window
left the action disabled; a disabled `QAction` never fires its Ctrl+Shift+C
shortcut, so events played while the menu was closed could not be captured
until the menu happened to reopen.

## Evidence (code seen this session)
- `src/gui/MainWindow.cpp:502-510` — `m_captureMidiAction` created in the Edit
  menu with shortcut `Ctrl+Shift+C` (line 509) and
  `connect(edit_menu, aboutToShow, updateMidiRetroCaptureActions())` (line 510).
- Before the fix, `src/gui/MainWindow.cpp:1743,1749` (historical numbering):
  `m_captureMidiAction->setEnabled(false)` in the status-failure branch and
  `setEnabled(buffered > 0)` otherwise — the only two places that disable it
  (checked with a search for `setEnabled` in MainWindow.cpp; the only other
  calls are the video actions and Undo/Redo).
- The command already reports an empty/unreadable window, so keeping the
  action enabled is safe: `emptyWindowFailure()` at
  `src/core/ControlCommandsMidi.cpp:355-367`, invoked from the
  `midi.retro_capture_to_clip` handler at line 450, and `noCapture()` at lines
  143-148 for a missing client. `MainWindow::captureMidiToClip()`
  (`src/gui/MainWindow.cpp:1693-1730`) already surfaces that refusal (status
  dialog when attended, stderr when unattended).
- Sibling consistency: the shell Record menu's "Last MIDI to a New Clip"
  entry (`src/gui/shell/ShellRecordMenu.cpp:55`) is always enabled and lets
  the same command report an empty window; Undo/Redo in the same Edit menu
  were previously fixed the same way in spirit (their enablement follows the
  journal, not just menu-open, `src/gui/MainWindow.cpp:521-532`).

## Fix
`src/gui/MainWindow.cpp:1740-1756` (`updateMidiRetroCaptureActions`):
keep `m_captureMidiAction` enabled in both branches regardless of
`events_buffered`; the failure branch also resets the item text to plain
"Capture MIDI" so a stale count is not shown. Menu-open refresh of the arm
tick and of the "(N event(s), S s)" text is unchanged. No realtime/MIDI-thread
code touched, no new control command, no header change.

## Regression test
`tests/src/gui/CaptureMidiMenuTest.cpp` (`theItemNamesTheWindow`):
arm capture, open Edit (emit `aboutToShow`) with an empty ring, assert the
item reads plain "Capture MIDI" and `isEnabled()`; inject a note-on/off pair
directly into the live ring (`retroCapture().capture(...)`, the seam the
existing test used) with no further `aboutToShow`; assert still enabled;
add an instrument track (`track.add`); press the real shortcut via
`QTest::keyClick(window, Qt::Key_C, Ctrl|Shift)`; assert via `QSignalSpy`
that the action triggered once and the status bar shows
"Captured 1 note(s) into clip-…"; inject two more events, reopen Edit, and
assert the original "(before+4 event(s), …)" naming still holds. The previous
assertion `QVERIFY(!capture->isEnabled())` for the empty case encoded the bug
and was replaced by the enabled assertion plus the stronger shortcut/capture
assertions above (not removed coverage).

## Commands and EXIT codes (all logs in the run log folder)
- RED build: `cmake --build build --target CaptureMidiMenuTest -j4 > logs/build-1.log 2>&1` — EXIT=0
- RED run: `ctest -R '^CaptureMidiMenuTest$' --output-on-failure > logs/test-1.log 2>&1` (from `build/tests`) — EXIT=8;
  `FAIL! … 'capture->isEnabled()' returned FALSE` at `CaptureMidiMenuTest.cpp(114)`.
- GREEN build: `cmake --build build --target CaptureMidiMenuTest zene -j4 > logs/build-2.log 2>&1` — EXIT=0
- First GREEN run exposed a missing instrument track in the bare GUI song
  (`logs/test-2.log`, EXIT=8, capture refused: no instrument track); the test
  was given a `track.add` fixture. Rebuild `logs/build-3.log` — EXIT=0;
  run `logs/test-3.log` — EXIT=0.
- GUI proof run: `ZENE_GUI_PROOF_DIR=<log folder> ctest -R '^CaptureMidiMenuTest$' … > logs/test-4.log` — EXIT=0.
  Screenshot `logs/capture-midi-shortcut-captured.png` (sha256 recorded in
  proof.json) opened and checked: status bar reads
  "Captured 1 note(s) into clip-4 on trk-3".
- 4b proof: `git diff -- src/gui/MainWindow.cpp > logs/fix.patch && git apply -R logs/fix.patch` — EXIT=0;
  rebuild `logs/build-4.log` — EXIT=0; run `logs/test-5.log` — EXIT=8
  (same `isEnabled()` FAIL, with the final test).
  `git apply logs/fix.patch` — EXIT=0; rebuild `logs/build-5.log` — EXIT=0.
- Family run: build `MainWindowTest MidiRetroCaptureTest RetroMidiCaptureCommandsTest`
  (`logs/build-6.log`) — EXIT=0; `ctest -R '^(CaptureMidiMenuTest|MainWindowTest|MidiRetroCaptureTest|RetroMidiCaptureCommandsTest)$' > logs/test-6.log` — EXIT=0 (4/4 passed).
- Final proof/PASS run after re-applying the patch:
  `ZENE_GUI_PROOF_DIR=<log folder> ctest -R '^CaptureMidiMenuTest$' … > logs/test-7.log` — EXIT=0;
  screenshot regenerated and re-checked (same status-bar text).
- Gates: `python3 …/feature_check.py <worktree> > logs/gates-1.log 2>&1` — EXIT=0, RESULT: PASS
  (rerun as `logs/gates-2.log` after this report was written).

## Self-check
- ? Regression test FAILS without the product change and PASSES with it:
  Yes — `logs/test-5.log` EXIT=8 with the fix reverted (`git apply -R`), and
  `logs/test-7.log` EXIT=0 after `git apply`. The initial RED is `logs/test-1.log` EXIT=8.
- ? Deterministic, no wall-clock/sleeps/races: Yes — events are injected
  synchronously into the ring via `capture()` with explicit ticks, the menu
  refresh is invoked by emitting `aboutToShow` directly, and the shortcut is
  delivered with `QTest::keyClick` on the shown main window (the same
  `pressShortcut` pattern `MainWindowTest` uses for Undo/Redo). No timers,
  sleeps or `QTRY` waits were added.
- ? Fix at the cause, every caller/sibling checked: The only disablers of
  this action were the two lines in `updateMidiRetroCaptureActions`
  (now `src/gui/MainWindow.cpp:1744,1756`); the shortcut (line 509), the slot
  `captureMidiToClip` (lines 1693-1730), the command's empty-window refusal
  (`ControlCommandsMidi.cpp:355-367,450`) and the shell record-menu sibling
  (`ShellRecordMenu.cpp:55`, always enabled) were all read and stay consistent.
  Undo/Redo enablement (observer at lines 521-532) is a different mechanism
  and was not changed.
- ? No collateral damage: No project/save format, schema or command surface
  changed; no limit/check added. The only behaviour change is that Edit >
  Capture MIDI is clickable with an empty window, where it now reports the
  empty capture instead of being greyed out. Old projects load unchanged
  (no serialised state touched); the related RetroMidiCapture command tests
  pass in `logs/test-6.log`.
- ? ALREADY-FIXED/FALSE-POSITIVE evidence: Not applicable — verdict is FIXED
  with the RED/GREEN evidence above.
- Realtime/undo: no audio- or MIDI-thread code changed (GUI-thread QAction
  enablement only); no allocation/lock/log added on any realtime path; no
  undo step added or altered; no control command added (command snapshot
  unchanged).
- Registration: no new files and no header changes; both changed files were
  already registered, and `feature_check.py` passes (fork-sources,
  all-sources, complexity, file-length all PASS in `logs/gates-1.log`).

## Other findings
None.
