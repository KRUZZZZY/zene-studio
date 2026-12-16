FIXED

# new-p23-148-port — closeEvent never accepts the close when autosave is disabled

## Verdict: REAL (fixed)

`MainWindow::closeEvent` (src/gui/MainWindow.cpp:1799) gated both the session
cleanup and the acceptance of the close on the *current* value of
`ui/enableautosave`:

```cpp
if( mayChangeProject(true) )
{
    setAllSubWindowsDetached(false);
    if( ConfigManager::inst()->value( "ui", "enableautosave" ).toInt() )
    {
        sessionCleanup();
        _ce->accept();
    }
}
```

Two defects in that gate:

1. **Acceptance was implicit, not handler-agreed.** With autosave disabled the
   handler never called `_ce->accept()`. On this Qt (6.12.0) a default
   `QCloseEvent` starts accepted (probe built and run this session, EXIT=0:
   `isAccepted=1`), so the window still closed by accident of the
   constructor default; Qt's contract (qcloseevent.html, read via the Qt docs
   tools: "call accept() to agree to close the widget") is that the *handler*
   agrees. The RED test below confirms this split empirically: pre-fix,
   `window->close()` returned true and hid the window, and only the cleanup
   assertion failed.
2. **The cleanup was skipped**, leaving the recovery file behind on a clean
   close. The setting is read at close time, so it can differ from the
   setting the session started with (autosave switched off in Settings
   mid-session; the startup timer connection is not changed by that toggle),
   and a recovery file written while autosave was on then survives a clean
   quit — the next launch offers recovery of a project the user deliberately
   closed.

## Fix

src/gui/MainWindow.cpp:1814-1815 — on an allowed close
(`mayChangeProject(true)`), run `sessionCleanup()` and `_ce->accept()`
unconditionally; the refusal path (`_ce->ignore()`, line 1819) is unchanged.
`sessionCleanup()` is idempotent with no recovery file present
(`ProjectRecovery::removeRecovery`, src/core/ProjectRecovery.cpp:283, is
`QFile::remove` on possibly-absent files, and the codebase already relies on
that idempotence: src/core/ControlSession.cpp:172 and
`mayChangeProject`'s own cleanup calls at src/gui/MainWindow.cpp:900 and :946
are ungated). No other behavior changes.

Sibling paths checked:

- Constructor `aboutToQuit -> sessionCleanup` connection
  (src/gui/MainWindow.cpp:220-251) stays gated on the *startup* value. That
  gate matches its pair: the autosave timer's `timeout -> autoSave()`
  connection in the same block, and `autoSaveTimerReset()` in main
  (src/core/main.cpp:1939-1942), are also startup-gated, so with autosave
  disabled at startup no recovery file can be created this session and the
  quit-route cleanup has nothing to remove. The close-time read was the
  mismatched one; it is now ungated.
- `ControlRegistry::scheduleQuit`'s aboutToQuit recovery removal
  (src/core/ControlSession.cpp:178-180) was already unconditional — now
  consistent with closeEvent.
- The other `closeEvent` overrides in src/gui (InstrumentTrackWindow.cpp:541,
  SampleTrackWindow.cpp:244, PluginNativeEditor.cpp:198) are unrelated
  focus-only handlers that do not gate an accept on a setting; untouched.

## Regression test

`MainWindowTest::closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
(tests/src/gui/MainWindowTest.cpp). It drives the real widget close path —
`QWidget::close()` on the live main window, with the title-bar X equivalent —
on an unmodified fresh project (`createNewProject()`, `!isModified()`
verified, session Normal, so `mayChangeProject(true)` returns true without a
dialog), with `ui/enableautosave` set to `0` and a recovery file planted at
`ConfigManager::recoveryFile()`. It asserts the close is accepted
(`close()` true, window hidden) **and** that the recovery file is gone and
the session is Normal afterwards.

Seam (documented in the test): `MainWindow` is `WA_DeleteOnClose`
(src/gui/MainWindow.cpp:193) and its destructor calls `Engine::destroy()`
(src/gui/MainWindow.cpp:316), so a real close would destroy the shared
fixture for every later test in this binary (observed directly: first RED
attempt without the seam segfaulted the following tests). The test clears
only that attribute for the duration of the close; a scope guard restores
the attribute, the old config value, and the shown window on every exit
path. The close path itself (mayChangeProject → closeEvent → hide-on-accept)
runs unmodified. No sleeps, timers or wall-clock values: the project state
and the planted file are set synchronously before the close.

GUI proof capture (round 3, replacing the round-2 single frame): a
whole-screen pair, not `window.screenshot`, because a widget grab renders
even a hidden window and so cannot show a close. When `ZENE_GUI_PROOF_DIR`
is set, `captureScreenShot` (MainWindowTest.cpp, modelled on
TakeLanesPanelTest::keepScreenShot and MixerMeteringTest::writeScreen)
grabs `QGuiApplication::primaryScreen()->grabWindow(0)` immediately before
the driven `QWidget::close()` (…-1-open) and again after the acceptance /
cleanup asserts, still inside the test body before the scope guard re-shows
the window (…-2-closed). Under offscreen the closed frame was garbage at
the top of the image (round-3 test-1-proof-offscreen.log, EXIT=0 but
visually unusable), so the submitted pair was shot under Xvnc xcb
(test-4-proof-xvnc.log, EXIT=0) and both PNGs were viewed this session:
open shows the full main window; closed shows the black desktop with the
main window gone (only the unrelated device/version notices remain). The
normal ctest path is unaffected: the helper returns immediately when
`ZENE_GUI_PROOF_DIR` is unset. The earlier single-frame capture (sha256
`07b5876c…`) is superseded by this pair; see the round-3 section below.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-148-port.r2/logs`.
Builds run from the worktree root; ctest run from `build/tests`.

RED (test written before the fix):

- `cmake --build build --target MainWindowTest -j4` → build-3-red.log, EXIT=0
  (an earlier attempt, build-1-red.log EXIT=2, was a test compile error —
  `ConfigManager::value()` returns `QString`, not `QVariant` — fixed in the
  test only; build-2-red.log EXIT=0.)
- `ctest -R '^MainWindowTest$' --output-on-failure` → test-2-red.log,
  **EXIT=8**: `FAIL! closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile()
  '!QFileInfo::exists(recoveryFile)' returned FALSE. (a clean close with
  autosave disabled left the recovery file behind)` at
  MainWindowTest.cpp:223; Totals: 17 passed, 1 failed. The close/hide
  assertions before it passed (see implicit-acceptance note above).

GREEN (with the fix):

- `cmake --build build --target zene MainWindowTest -j4` → build-4-green.log, EXIT=0
- `ctest -R '^MainWindowTest$' --output-on-failure` → test-3-green.log, EXIT=0
- `cmake --build build --target NewProjectPromptTest -j4` → build-7-newprojectprompt.log, EXIT=0
  (an earlier family run, test-6-green-family.log EXIT=8, failed only because
  that binary had never been built in this worktree — "Could not find
  executable"; MainWindowTest itself Passed in that run.)
- `ctest -R '^(MainWindowTest|NewProjectPromptTest)$' --output-on-failure` →
  test-7-green-family.log, EXIT=0

4b revert proof (procedure step 4b, exact commands):

- `git diff -- src/gui/MainWindow.cpp > .../logs/fix.patch` → DIFF_EXIT=0
- `git apply -R .../logs/fix.patch` → REVERT_EXIT=0
- `cmake --build build --target zene MainWindowTest -j4` → build-8-reverted.log, EXIT=0
- `ctest -R '^MainWindowTest$' --output-on-failure` → test-8-reverted-red.log,
  **EXIT=8**: same single FAIL line as RED above; Totals: 17 passed, 1 failed.
- `git apply .../logs/fix.patch` → APPLY_EXIT=0
- `cmake --build build --target zene MainWindowTest -j4` → build-9-restored-green.log, EXIT=0
- `ctest -R '^(MainWindowTest|NewProjectPromptTest)$' --output-on-failure` →
  test-9-restored-green.log, EXIT=0

Final state (after an include-order tidy in the test, no logic change):

- `cmake --build build --target zene MainWindowTest -j4` → build-10-final.log, EXIT=0
- `ctest -R '^(MainWindowTest|NewProjectPromptTest)$' --output-on-failure` →
  test-11-final-green.log, EXIT=0
- `ZENE_GUI_PROOF_DIR=.../logs/proof-shots QT_QPA_PLATFORM=offscreen ./build/tests/MainWindowTest closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
  → test-12-proof-final.log, EXIT=0 (`PASS ...closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile()`,
  Totals: 3 passed, 0 failed); screenshot
  `proof-shots/close-autosave-disabled-before-close.png` sha256
  `07b5876c734855e9a7a2837c90c77c6e025c4921c2dad2239fa0b81d63d5bba8`
  (viewed this session: the live main window before the driven close).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  → gates-2-final.log, **EXIT=0**, RESULT: PASS (fork-sources,
  all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity and file-length all PASS; no new
  baseline items). gates-1.log (pre-tidy diff) also EXIT=0.

## Re-verification (second session, fresh logs 20-23)

The committed fix (af34a2fae5) was re-verified from scratch before this
append: the screenshot was viewed (live main window, sha256 below) and the
sibling gates re-read at src/gui/MainWindow.cpp:220-251 (startup-gated
timer + aboutToQuit connection) and :1814-1815 (ungated cleanup/accept).

- `cmake --build build --target zene MainWindowTest NewProjectPromptTest -j4`
  → build-20-green.log, EXIT=0
- `ctest -R '^(MainWindowTest|NewProjectPromptTest)$' --output-on-failure`
  (from build/tests) → test-20-green.log, EXIT=0 (2/2 passed)
- `ZENE_GUI_PROOF_DIR=.../logs/proof-shots2 QT_QPA_PLATFORM=offscreen
  ./build/tests/MainWindowTest closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
  → test-21-proof.log, EXIT=0; screenshot
  `proof-shots2/close-autosave-disabled-before-close.png` sha256
  `07b5876c734855e9a7a2837c90c77c6e025c4921c2dad2239fa0b81d63d5bba8`
  (identical to the first capture; viewed this session)
- 4b: `git diff HEAD~1 -- src/gui/MainWindow.cpp > .../logs/fix.patch`
  (DIFF_EXIT=0; byte-identical to the patch already in the log folder,
  verified with diff, DIFF_EXIT=0) → `git apply -R .../logs/fix.patch`
  (REVERT_EXIT=0) → `cmake --build build --target zene MainWindowTest -j4`
  (build-21-reverted.log, EXIT=0) → `ctest -R '^MainWindowTest$'
  --output-on-failure` from build/tests (test-22-reverted-red.log,
  **EXIT=8**: `FAIL! ... '!QFileInfo::exists(recoveryFile)' returned FALSE`
  at MainWindowTest.cpp:223, Totals: 17 passed, 1 failed) →
  `git apply .../logs/fix.patch` (APPLY_EXIT=0, working tree clean again) →
  `cmake --build build --target zene MainWindowTest NewProjectPromptTest -j4`
  (build-22-restored.log, EXIT=0) → `ctest -R
  '^(MainWindowTest|NewProjectPromptTest)$' --output-on-failure` from
  build/tests (test-23-restored-green.log, EXIT=0, 2/2 passed)
- `python3 .../feature_check.py <worktree>` → gates-20.log, **EXIT=0**,
  RESULT: PASS (all eight checks PASS)

## Round 3 (test-proves-nothing: screenshot pair)

`src/gui/MainWindow.cpp` untouched. Test-only change in
`closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
(tests/src/gui/MainWindowTest.cpp:220 open shot, :222 driven close,
:231 closed shot, helper `captureScreenShot` below `captureWindowShot`):
the single before-close widget capture is replaced by a whole-screen pair
(`QGuiApplication::primaryScreen()->grabWindow(0)`, gated on
`ZENE_GUI_PROOF_DIR`, no-op otherwise), so the closed frame can show the
window gone. The helper is kept to 10 code lines and one added include
(`<QScreen>`, for `grabWindow`'s complete type) because the file-length
gate counts code lines: an uncompressed first version measured 509 code
lines and gates-1.log FAILED file-length (EXIT=1); the compressed helper
measures 499 and gates-2.log PASSes (EXIT=0). No assertion was changed.

Logs in `.../new-p23-148-port.r3/logs`:

- `cmake --build build --target MainWindowTest -j4` → build-2.log EXIT=0
  (build-1.log EXIT=2 was `const QScreen` discarding qualifiers, fixed in
  the test only) and, after the compression, build-3.log EXIT=0
- Offscreen proof attempt: `ZENE_GUI_PROOF_DIR=.../proof-shots-offscreen
  QT_QPA_PLATFORM=offscreen ./build/tests/MainWindowTest
  closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
  → test-1-proof-offscreen.log EXIT=0 — both PNGs viewed; the closed PNG
  has garbage/static bands at the top, so it was not submitted.
- Xvnc proof (final binary): `Xvnc :77 -extension GLX -geometry 1920x1200
  -depth 24 -rfbport 5977 -localhost -SecurityTypes None -AlwaysShared
  -nolisten tcp` (background, killed after the run), then with the X
  socket present: `DISPLAY=:77 QT_QPA_PLATFORM=xcb
  QT_QPA_XCB_GEOMETRY=1920x1200+0+0
  ZENE_GUI_PROOF_DIR=.../proof-shots ./build/tests/MainWindowTest
  closeWithAutosaveDisabledAcceptsAndCleansUpTheRecoveryFile`
  → test-4-proof-xvnc.log **EXIT=0** (Totals: 3 passed). Both PNGs viewed
  this session: `close-autosave-disabled-1-open.png` sha256
  `046c7632cc79536f8e8db05bd40fbdea7974350b3b53b23573ec7c1efd07f112`
  (full main window) and `close-autosave-disabled-2-closed.png` sha256
  `450d6eb35ee7f89bf0c660ac24add5c6878f5bf1f6be85c487116e0aab988b8e`
  (black desktop, main window gone; only the pre-existing device-load and
  version-difference notices remain visible).
- Normal path: `ctest -R '^MainWindowTest$' --output-on-failure` from
  `build/tests` → test-5-ctest.log EXIT=0 (helper is inert without
  `ZENE_GUI_PROOF_DIR`).
- `python3 .../feature_check.py <worktree>` → gates-2.log **EXIT=0**,
  RESULT: PASS (all eight checks; file-length: no new item).

Red/green for the product fix is unchanged from rounds 1-2 (product code
untouched here): reverted EXIT=8 / restored EXIT=0, recorded in the
`## Commands and EXIT codes` and re-verification sections above
(test-22-reverted-red.log EXIT=8, test-23-restored-green.log EXIT=0 in
the r2 log folder).

## Self-check

- **Regression test FAILS reverted / PASSES restored?** Yes, proven twice:
  initial RED (test-2-red.log, EXIT=8, one FAIL at the recovery-file
  assertion) and the 4b revert run (test-8-reverted-red.log, EXIT=8, same
  single FAIL, Totals 17 passed/1 failed); restored GREEN
  (test-9-restored-green.log EXIT=0, test-11-final-green.log EXIT=0).
  Re-proven fresh in the second session: test-22-reverted-red.log EXIT=8
  (same single FAIL at MainWindowTest.cpp:223), test-23-restored-green.log
  EXIT=0.
- **Deterministic, no timing/sleeps/races?** Yes. Synchronous setup
  (fresh unmodified project verified via `!isModified()`, planted recovery
  file verified to exist), then one synchronous `QWidget::close()`. The only
  seam is temporarily clearing `WA_DeleteOnClose` (documented in the test)
  so the shared fixture survives; `processEvents()` calls are event pumps,
  not waits. No wall-clock value is read by the test or the fix.
- **Fix at the cause and complete?** The gate itself was the cause: both
  `sessionCleanup()` and `_ce->accept()` moved out of the
  `ui/enableautosave` conditional (src/gui/MainWindow.cpp:1814-1815).
  Siblings walked: constructor aboutToQuit connection (startup-gated,
  consistent with the startup-gated timer — left as is, reasoning above),
  ControlSession's unconditional aboutToQuit removal (already ungated, now
  consistent), mayChangeProject's two internal cleanup calls (ungated,
  unchanged), and the three unrelated src/gui closeEvent overrides
  (focus-only, unaffected). The refusal path still ignores the event.
- **No collateral damage?** No limit or check was added and no saved data
  format changes: old projects load identically (the change touches only
  close handling). `sessionCleanup()` on a close with no recovery file is
  two `QFile::remove` calls on absent paths plus `setSession(Normal)` —
  the same calls the autosave-enabled path already made on every close, and
  the same removal ControlSession already performs unconditionally on quit.
  NewProjectPromptTest (the mayChangeProject dialog sibling) passes in the
  same family run (test-11-final-green.log EXIT=0).
- **ALREADY-FIXED / FALSE-POSITIVE evidence?** Not applicable — verdict is
  FIXED/REAL. For accuracy: on Qt 6.12 a default `QCloseEvent` starts
  accepted (probe EXIT=0, `isAccepted=1`), so the literal "window stays
  open" symptom does not occur on this toolkit; the handler nevertheless
  never agreed to the close (acceptance by constructor default, against the
  qcloseevent.html contract) and skipped the cleanup, which the RED test
  demonstrates as a real, reproducible failure.
- **Audio thread / undo / commands?** `closeEvent` runs on the GUI thread;
  the change adds no allocation, lock, I/O or signal beyond the
  `sessionCleanup()` file removal that the autosave-enabled close already
  performed. No undo step, no control command added or changed (commands
  snapshot untouched; feature_check PASS).
- **Portability?** The product change removes a config read and calls two
  existing functions — no Qt-6-only API. The test uses
  `WA_DeleteOnClose`, `QFileInfo::exists` and `QWidget::close()`, all
  Qt 5.15-safe. No POSIX-only path assumptions (recovery path comes from
  ConfigManager).
- **GUI drives the real entry point?** Yes: `QWidget::close()` on the live
  main window (the title-bar X route), not a control command and not a
  direct handler call. Round 3 supersedes the before-close-only frame with
  a whole-screen pair shot under Xvnc xcb and viewed this session: open =
  full main window present, closed = black desktop with the main window
  gone (test-4-proof-xvnc.log EXIT=0; shas in the round-3 section). The
  after-close state is also asserted in the same run (acceptance, hidden,
  recovery file removed, session Normal).

## Other findings

- First RED attempt without the WA_DeleteOnClose seam showed that closing
  the test fixture's main window destroys the Engine via
  `MainWindow::~MainWindow` (src/gui/MainWindow.cpp:316) and that
  `Engine::destroy()` (src/core/Engine.cpp:113) dereferences
  `s_projectJournal` unguarded — a second `Engine::destroy()` (as
  MainWindowTest::cleanupTestCase performs) would crash. Not changed here:
  out of scope for this finding, noted for the train.
