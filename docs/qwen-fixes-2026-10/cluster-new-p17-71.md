FALSE-POSITIVE

# cluster new-p17-71 — "The microtuner edit button may leave a minimized window minimized"

**Verdict: FALSE-POSITIVE.** The state the finding describes cannot be reached in this product: a
minimized microtuner is put back to normal by the frame the product gives every tool window before the
edit button's handler can ever observe it, so `tuner->isVisible()` is never true for a *minimized*
microtuner. The code pattern the patrol read (`isVisible()` alone, no `showNormal()`) is real, but it is
not exposed to a minimized window here, and a fix would change nothing a person can see.

The finding is a code-reading finding ("confidence: medium", "may remain minimized"), not an observed
one; the runtime state it assumes does not exist.

## The code the finding points at

`src/gui/instrument/InstrumentTuningView.cpp:94-98` (the Tuning tab's "Edit scales and keymaps" button):

```cpp
connect(editPixButton, &PixmapButton::clicked, this, [] {
    QWidget* tuner = getGUI()->getMicrotunerConfig();
    if (tuner->isVisible()) { tuner->raise(); tuner->activateWindow(); }
    else { getGUI()->mainWindow()->toggleMicrotunerWin(); }
});
```

Qt's own contract, measured (log `probe-plain-window.log`, source beside it): after `showMinimized()` a
window reports `isVisible()=1, isMinimized()=1`, `raise()`+`activateWindow()` leave the state at
`WindowMinimized`, and `showNormal()` clears it. So *if* the handler were handed a minimized window, only
`raise()`/`activateWindow()` would run and the window would stay an icon. That premise is what fails here.

## Why the premise fails: the microtuner is a `QMdiSubWindow`'s widget

Every floating tool window in this fork is wrapped in a `SubWindow` (a `QMdiSubWindow`), and the wrapped
widget stays that frame's MDI child even after it is floated out to be its own top-level window:

- `src/gui/MicrotunerConfig.cpp:200` — `SubWindow* subWin = getGUI()->mainWindow()->addWindowedWidget(this);`
- `src/gui/MainWindow.cpp:789-792` — `addWindowedWidget()` creates the `SubWindow` and `win->setWidget(w)`.
- `src/gui/SubWindow.cpp:205-219` — `setVisible()` forwards show/hide to the widget and keeps the frame.
- `src/gui/SubWindow.cpp:375-384` — `floatOut()` hides the frame and gives the *widget* `Qt::Window` flags,
  so the widget becomes the top-level window while remaining the frame's MDI child.

With that shape, the frame answers the platform's own window-state notification for the tuner with
`showNormal()` on it. gdb, breakpoint on `QWidget::showNormal`, in the real application
(`logs/gdb-2.log`, the hit that follows the minimize):

```
#0  QWidget::showNormal()
#1  QMdiSubWindow::eventFilter(QObject*, QEvent*)                 from libQt6Widgets.so.6
#2  QCoreApplicationPrivate::sendThroughObjectEventFilters(...)
#3  QApplicationPrivate::notify_helper(...)
#4  QCoreApplication::notifyInternal2(...)
#5  ?? ()                                                          from libQt6Widgets.so.6
#6  QApplicationPrivate::notify_helper(...)
#7  QCoreApplication::notifyInternal2(...)
#8  QGuiApplicationPrivate::processWindowStateChangedEvent(...)    from libQt6Gui.so.6
#9  QWindowSystemInterface::sendWindowSystemEvents(...)
```

The handler in the finding is nowhere in that chain: the window is restored by the MDI frame, from the
platform's state notification, not by the button.

This is not "any MDI area does this": a bare Qt 6.12 program with the same float-out shape (QMdiArea +
QMdiSubWindow, frame hidden, widget given `Qt::Window` flags and shown) keeps the widget minimized for
300 ms, active subwindow included — `probe-mdi-floatout.log` (`firstRestoreAtMs=-1`) and
`probe-mdi-active.log` (`activeSubWindow=1 isActiveWindow=1`, `firstRestoreAtMs=-1`). The trigger is the
frame the product's `SubWindow` puts around the tuner, which every tool window in this build has.

## What I measured in the real application

I wrote a regression test that drove the real widget — the instrument window's own `InstrumentTuningView`
built on a real `InstrumentTrack` inside the real application, the button clicked with `QTest::mouseClick`:
click → the microtuner opens; `tuner->showMinimized()` → `isMinimized()=true, isVisible()=true` (the
finding's premise holds at that instant); 150 ms of event processing later → `WindowActive`,
`isMinimized()=false`, *before* the second click (log `test-diag-3.log`):

```
QINFO  ... DIAG right after showMinimized (no events): true true QFlags<Qt::WindowState>(WindowMinimized|WindowActive)
QINFO  ... DIAG host activated: true true QFlags<Qt::WindowState>(WindowMinimized|WindowActive)
QINFO  ... DIAG after 150ms with the host active: false true QFlags<Qt::WindowState>(WindowActive)
```

Run against the unmodified handler, that test **passed** — `ctest -R InstrumentTuningViewTest`
EXIT=0, "1/1 Test #631 InstrumentTuningViewTest ... Passed" (`test-red-1.log`, `test-direct-1.log`).
A test for the proposed fix cannot fail without the fix, because the window is already normal when the
click arrives. Rather than ship a test that proves nothing, I removed it and its registrations
(`git restore tests/CMakeLists.txt tests/fork-sources.txt tests/all-sources.txt
tests/upstream-modifications.txt`, `rm tests/src/gui/InstrumentTuningViewTest.cpp`), rebuilt `zene`
(re-ran the build system; `build-8-regenerate.log` EXIT=0) and confirmed the probe test is gone from the
build (`ctest -N -R InstrumentTuningViewTest` → `Total Tests: 0`, `test-9-none.log` EXIT=0). No product
file is changed by this unit.

## Commands and exit codes (all from this session, copied from the logs)

| # | command (log) | EXIT |
|---|---|---|
| 1 | `cmake --build build --target InstrumentTuningViewTest -j4` (`build-1.log`) | 2 — "No rule to make target" (target not in the configured tree yet) |
| 2 | `cmake -S . -B build` (`build-2-configure.log`) | 97 — bunny-guard: configuring is the parent's job |
| 3 | `cmake --build build --target zene -j4` (`build-3.log`) — regenerates the build system | 0 |
| 4 | `cmake --build build --target InstrumentTuningViewTest -j4` (`build-4-test.log`) | 0 |
| 5 | `QT_QPA_PLATFORM=offscreen ctest -R InstrumentTuningViewTest --output-on-failure` in `build/tests` (`test-red-1.log`) | 0 — **the probe test passed without any product change** |
| 6 | `QT_QPA_PLATFORM=offscreen ./InstrumentTuningViewTest` (`test-direct-1.log`, `test-diag-3.log`) | 0 |
| 7 | `gdb -q -batch` break `QWidget::showNormal`, `bt 20` (`gdb-2.log`) | 0 |
| 8 | `probe-plain-window` build+run (`probe-plain-window.log`, source `probe-plain-window.cpp`) | 0 |
| 9 | `probe-mdi-floatout` build+run (`probe-mdi-floatout.log`, source `probe-mdi-floatout.cpp`) | 0 |
| 10 | `probe-mdi-active` build+run (`probe-mdi-active.log`, source `probe-mdi-active.cpp`) | 0 |
| 11 | `git restore tests/CMakeLists.txt tests/fork-sources.txt tests/all-sources.txt tests/upstream-modifications.txt`; `rm tests/src/gui/InstrumentTuningViewTest.cpp` | 0 — `git status --porcelain` has 0 lines |
| 12 | `cmake --build build --target zene -j4` (`build-8-regenerate.log`) | 0 |
| 13 | `QT_QPA_PLATFORM=offscreen ctest -N -R InstrumentTuningViewTest` (`test-9-none.log`) | 0 — `Total Tests: 0` |
| 14 | `python3 …/qwen/feature_check.py <worktree>` (`feature-check.log`) | 0 — all eight rows PASS |
| 15 | `python3 …/qwen/submit_check.py <worktree> new-p17-71` (`submit-check-*.log`) | 0 — every mechanical row PASS; the ASK items are answered above |

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: this unit ships no product change, so there is no reverting to do. The regression test I
  did write for the proposed fix was run against the unmodified handler and **passed** (`test-red-1.log`
  EXIT=0), which is exactly why a fix here would be untestable and the verdict is FALSE-POSITIVE. The
  probe test was removed with its registrations (`git status --porcelain` empty, `test-9-none.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values
  it uses).** The probe test used no timing assertions and no injected values: it clicked the real button
  and read `isMinimized()`/`isVisible()`. The 10/150 ms waits in the diagnostics were measurement only —
  they are what showed the window comes back on its own; the verdict does not rest on any wait, it rests
  on the window being normal *before* the click (and on gdb's backtrace of who restored it).
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and
  stays consistent.** Nothing is changed. For the record, the code does not lack a restore pattern
  elsewhere: `src/gui/shell/ShellFloating.cpp:323-332` (`Shell::raiseFloating`) calls `showNormal()` on a
  minimized floating panel before `show()/raise()/activateWindow()`, so the sibling contract the finding
  asks for already exists in this tree where a floating window really can be minimized.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you
  added does not hit other callers that legitimately exceed it.** No product file is touched: the only
  added file is this report. Project save/load, the Microtuner form and the edit button are byte-identical
  to the branch's HEAD.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `src/gui/MicrotunerConfig.cpp:200` + `src/gui/MainWindow.cpp:789-792` +
  `src/gui/SubWindow.cpp:205-219,375-384` (the tuner is a `QMdiSubWindow`'s widget even when floated), and
  the measured restore of that widget to normal by the frame (`test-diag-3.log`, `gdb-2.log`), versus a
  bare Qt program of the same shape that keeps the widget minimized (`probe-mdi-floatout.log`,
  `probe-mdi-active.log`).

## Other findings

- The floated tool windows advertise a Minimize button — `src/gui/SubWindow.cpp:382` sets
  `Qt::WindowMinimizeButtonHint` — but cannot stay minimized: measured in the real application, the frame
  puts the window back to normal within one event turn (`test-diag-3.log`). A user who clicks Minimize
  sees the window flash and return. That is the real defect in this area; it is a design question about
  the float-out hack (`src/gui/SubWindow.cpp:210` already calls it "janky"), not this finding, and I did
  not change it here.
- The same is true for the other floating tool windows built through `MainWindow::addWindowedWidget()`
  (controller rack, project notes, classic piano roll), since they share the frame.
