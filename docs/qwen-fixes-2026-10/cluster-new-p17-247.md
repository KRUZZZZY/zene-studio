FALSE-POSITIVE

# cluster new-p17-247: "Preview may continue after switching to another application"

new-p17-247: FALSE-POSITIVE

## Finding
Luna's patrol, BUG 15, confidence low: `src/gui/shell/BrowserPanel.cpp:138` stops previews only on
`QApplication::focusChanged`. The finding says switching applications "may leave Qt's focused widget unchanged",
so the signal might not fire and the preview might keep playing after Alt+Tab.

## Verdict and evidence
The premise is wrong. When the application loses activation, Qt clears the focus widget and emits
`focusChanged(old, nullptr)`. The Browser's existing handler catches exactly that.

- `src/gui/shell/BrowserPanel.cpp:138-140`: the handler calls `stopPreviews()` when `insideBrowser(old) && !insideBrowser(now)`.
  `insideBrowser(nullptr)` returns false (`src/gui/shell/BrowserPanel.cpp:169-176`: the loop never runs for nullptr).
  So a change from a Browser widget to `nullptr` stops the preview.
- The Qt 6.12 contract: the `QApplication::focusChanged` documentation (qtwidgets/qapplication.html) says it is emitted
  when focus changes "because the user pressed the tab-key, clicked into a widget **or changed the active window**.
  Both old and now can be nullptr."
- The Qt 6.12 implementation (https://code.qt.io/cgit/qt/qtbase.git/plain/src/widgets/kernel/qapplication.cpp?h=6.12):
  the platform's activation change reaches `QApplicationPrivate::notifyActiveWindowChange`, which calls
  `QApplicationPrivate::setActiveWindow(tlw)`. With no active window it runs
  `if (!QApplicationPrivate::active_window && QApplicationPrivate::focus_widget) QApplicationPrivate::setFocusWidget(nullptr, Qt::ActiveWindowFocusReason);`,
  and `setFocusWidget` emits `focusChanged(old, nullptr)`.
- Empirical check, run this session and then reverted (no test committed). A temporary slot in
  `tests/src/gui/LibraryMenusTest.cpp` did the following:
  1. Built the same Browser as `thePreviewStopsWhenTheTabTheQueryOrTheFocusChanges`, showed and activated the window
     (`qWaitForWindowActive` returned true on offscreen), and focused the search results tree.
  2. Started a preview.
  3. Deactivated the application with `QApplication::setActiveWindow(nullptr)`, the same function the platform path calls.

  Log `logs/02-experiment-run.log` (verbatim):
  ```
  EXP focusChanged count: 1
  EXP focusChanged old= QTreeWidget(0x55c9cd486ab0) now= QWidget(0x0)
  EXP focusWidget after deactivation: QWidget(0x0)
  EXP activeWindow after deactivation: QWidget(0x0)
  EXP previewing after deactivation: "" empty: true
  PASS   : LibraryMenusTest::experimentDeactivationStopsPreview()
  Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted, 3112ms
  ```

No product code was changed, so there is no regression test and no fix.patch. Adding a second stop path on
`ApplicationStateChanged` or `WindowDeactivate` would duplicate the stop that already happens.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-247.r1/logs)
- `cmake --build build --target LibraryMenusTest -j4 > logs/01-experiment-build.log 2>&1; echo EXIT=$?` → first try EXIT=2
  (a compile error in the temporary slot: an ambiguous `QList::append`), EXIT=0 after correcting the slot.
- `cd build/tests && ./LibraryMenusTest experimentDeactivationStopsPreview > logs/02-experiment-run.log 2>&1; echo EXIT=$?` → EXIT=0
- `git checkout -- tests/src/gui/LibraryMenusTest.cpp` (revert of the experiment); `git status --short` was empty afterwards.
- Gates: see the "Gates" section below.

## Gates
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-247 > logs/03-feature-check.log 2>&1; echo EXIT=$?` → EXIT=0
```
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

## Self-check
- **Regression test fails without the fix, passes with it (exit codes):** not applicable. The verdict is FALSE-POSITIVE
  and no product code changed, so there is nothing to revert. The behaviour the finding doubted was exercised directly:
  the temporary experiment `experimentDeactivationStopsPreview` passed on unchanged product code (EXIT=0,
  `logs/02-experiment-run.log`) and was then reverted.
- **Deterministic:** the experiment used no sleeps or timing. It drove the deactivation synchronously with
  `QApplication::setActiveWindow(nullptr)` plus `processEvents()`. `qWaitForWindowActive` returned true at once on
  offscreen. Nothing is committed as a test, so the suite gains nothing nondeterministic.
- **Fix at the cause and complete:** there is no fix. The one stop path for a focus change is
  `src/gui/shell/BrowserPanel.cpp:138-140`, and Qt's deactivation path (`QApplicationPrivate::setActiveWindow` →
  `setFocusWidget(nullptr, Qt::ActiveWindowFocusReason)`) feeds it. The sibling stop paths are the source switch
  `showSource`, the query edit `textEdited` → `stopPreviews` (`BrowserPanel.cpp:198`) and `stopPreviews` itself
  (`BrowserPanel.cpp:161`). All are untouched.
- **No collateral damage:** `git diff 3f0657056d -- src tests` is empty. Only this report is committed. No project load,
  save or limit is affected.
- **FALSE-POSITIVE evidence:** `src/gui/shell/BrowserPanel.cpp:138-140` with `insideBrowser` at `BrowserPanel.cpp:169`
  (nullptr is outside). The Qt 6.12 `QApplication::focusChanged` contract says it fires when the user "changed the active
  window", and "Both old and now can be nullptr". The Qt 6.12 qapplication.cpp `setActiveWindow` clears the focus
  widget when no window is active. The run log shows `focusChanged old= QTreeWidget now= QWidget(0x0)` and
  `previewing after deactivation: "" empty: true`.

## Other findings
- Popup mode, not the reported scenario and platform-dependent. While a Qt popup is open (a menu or combo dropdown),
  `notifyActiveWindowChange` returns early on non-macOS platforms and `setActiveWindow` skips its focus section. So if a
  Browser popup is open while the user switches applications, `focusChanged` may not fire then. Whether a popup
  survives an application switch depends on the window manager. I could not reproduce this on offscreen and did not change it.

Delegation: Sonnet ran the deactivation experiment (temporary test slot, build, run, revert). Haiku ran the gate check.
I read the code and the Qt docs/source, decided the verdict, and wrote the report, manifest and commit.
