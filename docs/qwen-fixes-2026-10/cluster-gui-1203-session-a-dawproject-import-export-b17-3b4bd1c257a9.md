FIXED

# gui-1203 B17: DAWproject audio omissions are silent in the GUI

## Verdict: REAL
- `src/core/DawProjectSession.cpp:443-447`: a `sample` track's clip is not written; `local.audioClipsSkipped++` (automation clips: `automationClipsSkipped++`).
- `src/core/ControlCommandsDawProject.cpp:394`: `dawproject.export` returns that count in `loss.audio_clips_skipped`.
- `src/gui/TrackRenderMenu.cpp` (before the fix, line 224): the Export action called `runBusy(...)` and dropped the successful result. The import action had a notice (`dawProjectImportNotice`) but export had none.

## Fix (src/gui/TrackRenderMenu.cpp, include/TrackRenderMenu.h)
- New `dawProjectExportNotice(result)` turns `loss.audio_clips_skipped` / `loss.automation_clips_skipped` into a "not in the file" notice (empty when both are 0).
- New `exportDawProject(path)` runs the command and shows the notice; `showNotice` is shared with the import path (dialog, or `qWarning` in an unattended run), so import behaves as before.
- Only the two clip counts are reported: they are the content losses of the finding (audio) and its sibling (automation). Other `loss` counters (rounded times, pan, routing...) are unchanged and stay silent, as before. No control command, no core change, nothing on the audio thread.

## Regression test
`tests/src/gui/TrackRenderMenuTest.cpp` `TrackRenderMenuTest::exportNoticeNamesTheAudioClipsTheFileOmits`: creates a sample track with a clip, runs the real `dawproject.export`, asserts the reply's `loss.audio_clips_skipped >= 1`, then asserts the notice names the audio clip.
Red/green design note: the notice function is new, so a revert of the whole change would not compile the test. I first committed a no-op stub of `dawProjectExportNotice` (commit 6c50b8a709, header + empty-returning definition) so the test builds and fails on its behaviour assertion; the fix commit (a408944024) replaces the stub. Step 4b reverts the product diff against that commit.

## Commands (copied from my logs; logs in the run log folder)
- RED (stub): `cmake --build build --target TrackRenderMenuTest -j4 > build-1.log` EXIT=0; `cd build/tests && ctest -R TrackRenderMenuTest --output-on-failure > test-1.log` EXIT=8: `FAIL! : TrackRenderMenuTest::exportNoticeNamesTheAudioClipsTheFileOmits() 'notice.contains(QStringLiteral("audio clip"))' returned FALSE.` (TrackRenderMenuTest.cpp:129)
- GREEN: build-2.log EXIT=0; `ctest -R TrackRenderMenuTest` (test-2.log) EXIT=0.
- 4b: `git diff -- src/gui/TrackRenderMenu.cpp include/TrackRenderMenu.h > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; build-3.log EXIT=0; `ctest -R TrackRenderMenuTest` (test-4.log) EXIT=8 (same FAIL line); `git apply logs/fix.patch` EXIT=0; build-4.log EXIT=0; ctest (test-5.log) EXIT=0.
- Final tree: `cmake --build build --target zene TrackRenderMenuTest -j4` (build-5.log) EXIT=0; ctest TrackRenderMenuTest (test-6.log) EXIT=0.
- GUI driver (real windowed `zene`, offscreen): `QT_QPA_PLATFORM=offscreen python3 tests/control-dawproject-export-loss.py build/zene $L` (driver-1.log) EXIT=0, "every check held"; `ctest -R ControlDawProjectExportLoss` (test-7.log) EXIT=0, 1 test run. Screenshot `dawproject-export-loss.png` sha256 05d8642733e8c4440eba355a8cf394afd59cb325969a5b91a33af39e4ef7a511.
- Gates: `python3 .../feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (8/8 PASS).

## Limits (unverified)
- The File menu's file dialog cannot be driven over the control socket, so the GUI driver proves the project (bounced clip), the export reply the menu reads, and a window screenshot; it does not click the menu item. The notice text is proved by the unit test; the wiring (`exportDawProject` called from the action) is by code reading only.
- The wider `DawProject*` / `ProjectContainer*` / `ReversibilityContract` ctest family was NOT run: those binaries are not built in this tree (test-3.log: 7 "Not Run"). I changed no core code, so they are unaffected by this diff, but I have no result for them.
- Local TSan unavailable; the change is GUI-thread only.

## Self-check
- Red/green: fix reverted -> `ctest -R TrackRenderMenuTest` EXIT=8 (test-4.log); fix applied -> EXIT=0 (test-5.log, test-6.log).
- Deterministic: the test uses no timers or sleeps; it drives the real `dawproject.export` on a fresh in-process song into a QTemporaryDir and passes the reply to a pure function. The GUI driver waits on socket replies only.
- Complete: the only caller that dropped the reply was the Export action (`TrackRenderMenu.cpp`); import already showed its notice and now shares `showNotice` (same text, same unattended `qWarning`). The sibling loss (automation clips) is reported too. Other callers of `dawproject.export` (agents, MCP) already receive `loss` in the reply.
- No collateral damage: no change to file format, loading, saved data, core or commands; a clean export (both counts 0) shows nothing, as before.
- Verdict is REAL, not ALREADY-FIXED/FALSE-POSITIVE.

Delegation: Haiku ran the red build/test, the green + revert-proof sequence, and the zene build + GUI driver run (three starts); I wrote the code, test, driver, report and commit.

## Other findings
- None beyond the limits above.

# Round 2 (reviewer: test-proves-nothing)

The round-1 tests checked the formatter and the control command, not the menu: removing the `showNotice` call kept them green, and the screenshot was an ordinary window. Round 2 drives the real File > Export DAWproject action.

## What changed
- Seam (include/TrackRenderMenu.h, src/gui/TrackRenderMenu.cpp): `DawProjectMenuHooks` / `setDawProjectMenuHooks` let a test answer the file dialog (`chooseFile`) and force the notice to be a real `QMessageBox` even in an unattended/offscreen run (`forceDialogs`). Default-constructed = shipped behaviour (QFileDialog; qWarning when unattended, dialog otherwise). Import uses the same chooser.
- Tests (tests/src/gui/TrackRenderMenuTest.cpp), both trigger the real `dawproject.export` QAction in a File menu holding an audio clip:
  - `exportMenuShowsTheLossDialog`: queues `QTimer::singleShot(0)` before `action->trigger()`; the timer runs inside the QMessageBox's own modal loop, records the box (title "Export DAWproject", text containing "audio clip"), saves its picture when `ZENE_DAWPROJECT_NOTICE_PNG` is set, and closes it. No dialog => `dialog.seen` false => FAIL. No wall clock: the timer is a zero-delay event-loop hop, not a wait.
  - `exportMenuLogsTheLossWhenUnattended`: same action in the unattended path; `QTest::ignoreMessage` requires the `dawproject.export: ... audio clip` qWarning, so a missing notice fails the test.
  - The round-1 tests remain unchanged.
- Capture: `export-loss-notice.png` (sha256 4ef82a6fbb21e241a44c9f7c3ed5a8795b79d345bc8e0d009d2d0466ceaec90b) is the QMessageBox the driven export opened: "The file was exported, but part of the project is not in it: - 2 audio clip(s) were not written ...". It is the dialog only, not the main window: no display exists here (no DISPLAY, no Xvfb/xdotool) and the control socket has no menu-trigger command, so the dialog is grabbed from the test that drives the action. The round-1 python driver (`ControlDawProjectExportLoss`) is kept and still passes, but it does not show the notice; do not read its screenshot as proof of the notice.

## Red/green design (why the history has a "unfix" commit)
The seam is new API, so reversing the whole change would stop the test compiling. I committed the seam together with the export action's notice call taken out again (commit 00af6691e4, the round-1 bug state on a buildable tree), then re-added the notice call (commit 87f0bcf8b6). `fix.patch` (step 4b) is that notice call only; the test builds and fails on its behaviour assertions with it reverted.

## Commands and EXIT codes (round 2 logs in .../gui-1203-...b17-3b4bd1c257a9.r2/logs)
- RED (seam, notice call out): `cmake --build build --target TrackRenderMenuTest -j4 > build-1.log` EXIT=0; `cd build/tests && ZENE_DAWPROJECT_NOTICE_PNG=... ctest -R TrackRenderMenuTest --output-on-failure > test-1.log` EXIT=8: `exportMenuShowsTheLossDialog 'dialog.seen' returned FALSE` (TrackRenderMenuTest.cpp:203) and `exportMenuLogsTheLossWhenUnattended: Not all expected messages were received`; 4 other cases pass.
- GREEN: build-2.log EXIT=0; ctest -R TrackRenderMenuTest (test-2.log) EXIT=0.
- 4b: `git diff -- src/gui/TrackRenderMenu.cpp include/TrackRenderMenu.h > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; build-3.log EXIT=0; ctest (test-3.log) EXIT=8, the same two FAIL lines; `git apply logs/fix.patch` EXIT=0; build-4.log (`--target zene TrackRenderMenuTest`) EXIT=0; `ctest -R '^(TrackRenderMenuTest|ControlDawProjectExportLoss)$'` (test-4.log) EXIT=0, 2/2 passed.
- Gates: `feature_check.py <worktree> > gates-1.log` EXIT=0, RESULT: PASS (8/8).

## Self-check (round 2)
- Red/green: with the notice call reverted `ctest -R TrackRenderMenuTest` EXIT=8 (test-3.log), restored EXIT=0 (test-4.log); the test builds in both states.
- Deterministic: no sleeps or real timing; the file dialog is answered by the hook, the dialog is observed from a zero-delay timer queued before the action runs and drained afterwards; the temp dir is a QTemporaryDir.
- Complete: the Export action was the only caller dropping a successful reply; import keeps its notice through the same `showNotice`; `chooseDawProjectFile` serves both actions. Unattended runs still only log (shipped behaviour); the hooks default to off.
- No collateral damage: hooks are default-off, no file-format, loading, core, command or audio-thread change.
- Verdict REAL (not ALREADY-FIXED/FALSE-POSITIVE).

Delegation (round 2): Haiku ran the red build/test, the green + revert-proof + zene/driver sequence; I designed the seam, wrote the code and tests, reviewed the capture, and wrote this report.

## Other findings
- A shell wait loop of mine called the blocked `grep`; harmless, no result depended on it.
