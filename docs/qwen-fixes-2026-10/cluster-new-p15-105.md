FIXED

# Cluster new-p15-105: LV2 help-window pointer can outlive its window

## Verdict evidence

REAL. `include/Lv2ViewBase.h:118` (before the fix) held the help window as a raw
`QMdiSubWindow* m_helpWindow = nullptr`. The window is created and owned by the main
window's workspace, not by the view: `MainWindow::addWindowedWidget`
(`src/gui/MainWindow.cpp:821-844`) news a `SubWindow` parented to
`m_workspace->viewport()` (`:824`), adds it to the workspace (`:842`) and returns it;
`Lv2ViewBase` stores it at `src/gui/Lv2ViewBase.cpp:183`. Every later use dereferences
that raw pointer with only a non-null test:

- destructor: `closeHelpWindow(); delete m_helpWindow;` (`src/gui/Lv2ViewBase.cpp:206-208`)
- `toggleHelp(bool)` show/raise/hide under `if (m_helpWindow)` (`:222-229`)
- `closeHelpWindow()` close under `if (m_helpWindow)` (`:234-237`)

If the workspace destroys the subwindow first (shutdown with several plugin windows
open is the reported order; the existing regression for the opposite order is
`docs/qwen-fixes-2026-10/cluster-new-p9-242-port.md`), each of those is a
use-after-free, and the destructor's `delete` is a double-delete. That `delete` is
itself intended: `Qt::WA_DeleteOnClose` is set false at `src/gui/Lv2ViewBase.cpp:187`,
so the view must delete the window in the normal order (new-p9-242). The fix therefore
guards the pointer, it does not remove the delete.

## Fix

`include/Lv2ViewBase.h:120-125`: `m_helpWindow` is now `QPointer<QMdiSubWindow>`
(with `#include <QPointer>` at `:33`). Qt's documentation for `QPointer` states a guarded
pointer "is automatically cleared when the referenced object is destroyed" and is "useful
whenever you need to store a pointer to a QObject that is owned by someone else"
(qtdocs `qpointer.html`, Qt 6.12.0). In `src/gui/Lv2ViewBase.cpp` the three uses now test
`isNull()` (`:226` in `toggleHelp`, `:236` in `closeHelpWindow`) and the destructor deletes
`m_helpWindow.data()` (`:210`), which is a no-op when the workspace already destroyed the
window and the normal deletion otherwise. The assignment at `:183` and the
`->setSizePolicy` / `->installEventFilter` / `->hide()` calls right after it are unchanged:
the window just stored cannot have been destroyed yet.

Siblings checked: `m_helpWindow` is referenced only in `include/Lv2ViewBase.h` and
`src/gui/Lv2ViewBase.cpp` (fff `multi_grep` for `m_helpWindow`); there is no other caller.
`delete` (not `deleteLater`) is kept because destroying the view synchronously must not
leave the window behind, and `WA_DeleteOnClose=false` means nothing else deletes it.
Querying a `QPointer` is used only by GUI-thread view code here; nothing was added to any
audio/render path, no control command was added (the `ControlCommandsSnapshot` canary is
untouched), and no save format or undo state changes.

## Regression test

`tests/src/gui/Lv2ViewBaseLifetimeTest.cpp` gains `helpWindowDestroyedFirstIsSafe()` (after
`:152`): it builds a view over a real installed LV2 effect with help text, shows the view,
toggles the view's own Help button (wired exactly as the product dialog wires it,
`plugins/Lv2Effect/Lv2FxControlDialog.cpp:48-49`), verifies the floated help label is
visible, then deletes the help window through its owning `QMdiArea` first
(`removeSubWindow` + `delete`, the workspace teardown order), and then drives
`toggleHelp(true)`, `toggleHelp(false)`, `closeHelpWindow()` and the view destructor.
Before the fix the process dies with SIGSEGV at the first of those dereferences; after the
fix every call is a no-op and the slot passes. The slot is synchronous (direct calls, one
`processEvents` after showing): no sleeps, no wall clock, no races. It deliberately has no
`QSKIP`: if no LV2 effect with help text were installed it would FAIL loudly
(`QVERIFY2(!pluginUri.isEmpty(), ...)`) rather than silently pass. On this machine
`/usr/lib/lv2/mda.lv2` provides one (`Lv2 plugin SUMMARY: 36 of 36 loaded` in the test log).
Note the workspace floats subwindows off screen (`SubWindow::s_floatOutside`,
`src/gui/SubWindow.cpp:205-213`): showing the subwindow shows its content widget and hides
the frame, so the test asserts on `helpWindow->widget()->isVisible()`, and the "before"
capture uses `window: "active"` on the floated help label.

The pre-existing slot `helpWindowIsDestroyedWithItsView()` (normal order: view dies first,
window must be gone) is unchanged and still passes; its two pre-existing `QSKIP`s were not
touched, added to, or removed.

## GUI harness (src/gui change)

The changed entry point is the LV2 view's Help button / help subwindow lifecycle, driven
in the test above and captured with the product's `window.screenshot` command
(`src/gui/ControlCommandsShell.cpp:393-429`) from the same test binary, run as
`QWEN_CAPTURE_DIR=<logdir>/shots QT_QPA_PLATFORM=offscreen ./Lv2ViewBaseLifetimeTest`
from `build/tests` (`EXIT=0`, log `test-17-capture.log`):

- `shots/lv2-help-before-destroy.png` (sha256
  `957e15b3a38317edefc5d2b4ef45b34c1e02c33bd2d372eb2df6eddd2afd7d67`, 14470 bytes):
  the floated LV2 help window showing its text ("This plug is like MultiBand but uses 3
  bands of clipping instead of compression..."), captured as the active window. Opened and
  inspected this session; it is the driven state the finding describes.
- `shots/lv2-help-after-destroy.png` (sha256
  `fa0dd60a04bfefdf322a4ae373a411a4d36b4078c8cab2f8d0aa5613db7ea268`, 122367 bytes):
  the main window after the workspace destroyed the help window first and the view's
  destructor ran without touching it.

## Verification (all commands run in this worktree; LOG =
## /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-105.r1/logs)

| Step | Exact command | EXIT |
|---|---|---|
| RED build (test only, product unfixed) | `cmake --build build --target Lv2ViewBaseLifetimeTest -j4 > LOG/build-3-red.log 2>&1; echo EXIT=$?` | 0 |
| RED run, first attempts (wrong visibility precondition, test-side only) | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-1-red.log / test-2-red.log / test-3-red.log` | 8 each (`helpWindow->isVisible()` FALSE at the then-line 182/185/195; see Other findings) |
| RED run, corrected test | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-4-red.log 2>&1; echo EXIT=$?` (from `build/tests`) | **8** — `***Exception: SegFault`, `Received signal 11 (SIGSEGV)` in `helpWindowDestroyedFirstIsSafe()` right after the before-destroy screenshot; `PASS ... helpWindowIsDestroyedWithItsView()` |
| Fix applied (header + cpp, see fix.patch) | edits to `include/Lv2ViewBase.h`, `src/gui/Lv2ViewBase.cpp` | — |
| GREEN build (zene + test + both LV2 plugin targets that include the header) | `cmake --build build --target zene Lv2ViewBaseLifetimeTest lv2effect lv2instrument -j4 > LOG/build-5-green.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-5-green.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** — 1/1 passed |
| 4b proof: save product diff | `git diff -- include/Lv2ViewBase.h src/gui/Lv2ViewBase.cpp > LOG/fix.patch; echo PATCH_EXIT=$?` | 0 (60 lines) |
| 4b proof: reverse fix | `git apply -R LOG/fix.patch; echo REVERSE_EXIT=$?` | 0 |
| 4b proof: rebuild reversed | `cmake --build build --target Lv2ViewBaseLifetimeTest -j4 > LOG/build-13-reversed.log 2>&1; echo EXIT=$?` | 0 |
| 4b proof: reversed run must FAIL | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-15-reversed.log 2>&1; echo EXIT=$?` (from `build/tests`) | **8** — SIGSEGV in `helpWindowDestroyedFirstIsSafe()` again |
| 4b proof: reapply fix | `git apply LOG/fix.patch; echo REAPPLY_EXIT=$?` | 0 |
| 4b proof: rebuild reapplied | `cmake --build build --target zene Lv2ViewBaseLifetimeTest -j4 > LOG/build-14-reapplied.log 2>&1; echo EXIT=$?` | 0 |
| 4b proof: reapplied run must PASS | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-16-reapplied.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** |
| LV2 family build (missing binaries) | `cmake --build build --target LinkedModelGroupsTest Lv2MidiHandoffTest -j4 > LOG/build-9-family2.log 2>&1; echo EXIT=$?` | 0 |
| LV2 family run | `ctest -R 'Lv2\|LinkedModel' --output-on-failure > LOG/test-12-family.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** — 6/6 passed |
| GUI capture run | `QWEN_CAPTURE_DIR=LOG/shots QT_QPA_PLATFORM=offscreen ./Lv2ViewBaseLifetimeTest > LOG/test-17-capture.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0; both PNGs written, before-shot inspected |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1; echo EXIT=$?` | **0** — RESULT: PASS, all 8 checks PASS (table in `gates-1.log`) |
| Whitespace | `git diff --check; echo EXIT=$?` | 0 |

One family run in between (`test-9-family2.log`, EXIT=8) failed `Lv2MidiHandoffTest` at
`queue.pop(event)` (`tests/src/core/Lv2MidiHandoffTest.cpp:186`); that test does not include
`Lv2ViewBase.h`, passes alone on both the reversed build (`test-10-baseline.log`, EXIT=0) and
the fixed build (`test-11-fixed.log`, EXIT=0), and the full family then passed 6/6
(`test-12-family.log`). It is a load-sensitive flake in an unrelated test, not caused by this
change; see Other findings. `zene` was rebuilt before every believed test result.

## Registration

- `tests/upstream-modifications.txt`: new line for `include/Lv2ViewBase.h` (the existing
  `src/gui/Lv2ViewBase.cpp` BUG new-p9-242 line is kept; this cluster extends it). The new
  function/module work is in the existing `Lv2ViewBaseLifetimeTest.cpp`, already registered
  in `tests/CMakeLists.txt:1549` (list) and `:4884` (offscreen property) and in
  `tests/all-sources.txt:3647`; no `tests/fork-sources.txt` entry is needed (no new product
  file). Gates confirm: `fork-sources PASS`, `all-sources-reproduce PASS`.

## Files committed

- `include/Lv2ViewBase.h`
- `src/gui/Lv2ViewBase.cpp`
- `tests/src/gui/Lv2ViewBaseLifetimeTest.cpp`
- `tests/upstream-modifications.txt`
- `docs/qwen-fixes-2026-10/cluster-new-p15-105.md`

## Self-check

- **Decision with evidence**: REAL — raw pointer at `include/Lv2ViewBase.h:118` (pre-fix),
  workspace-owned window at `src/gui/MainWindow.cpp:824,842`, unguarded dereferences at the
  old `src/gui/Lv2ViewBase.cpp:206-208,222-229,234-237`. Not ALREADY-FIXED (the prior
  new-p9-242 fix added the `delete` but kept the raw pointer) and not FALSE-POSITIVE (the
  workspace, not the view, is the owner).
- **Deterministic regression test**: `helpWindowDestroyedFirstIsSafe()` — synchronous
  delete through the owning `QMdiArea`, no sleeps/timing/races; SIGSEGV (EXIT=8) without
  the fix (`test-4-red.log`, `test-15-reversed.log`), PASS (EXIT=0) with it
  (`test-5-green.log`, `test-16-reapplied.log`, `test-17-capture.log`).
- **Fix at the cause, complete**: pointer type changed at the declaration; all three uses
  (`toggleHelp`, `closeHelpWindow`, destructor `delete`) guard via `QPointer`; every
  `m_helpWindow` reference in the tree was enumerated by fff and there are no others.
- **No collateral damage**: normal order is byte-for-byte the same behaviour (the existing
  `helpWindowIsDestroyedWithItsView` slot still passes and asserts the window is gone after
  view destruction); a plugin without help text leaves the `QPointer` null exactly as the
  raw pointer was null; no save/undo/control-command surface changed.
- **Realtime/undo/commands**: the change is GUI-thread view teardown only; no allocation,
  lock, wait or log added anywhere, and nothing on the audio thread was touched. No control
  command added.
- **Gates**: `feature_check.py` RESULT: PASS, EXIT=0 (`gates-1.log`). `submit_check.py` was
  run after this report was written; its output is recorded in the session log and every
  FAIL/"?" is answered here: the GUI change has a driven before-screenshot of the changed
  entry point (the floated help label via the view's own Help button) and an after-screenshot
  of the main window; the manifest names the regression test with red_exit 8 / green_exit 0.
- **Unverified**: MSVC/Qt5 compile of `<QPointer>` + `QPointer<QMdiSubWindow>` — the API is
  identical in Qt 5 and Qt 6 (guarded-pointer semantics; `data()` exists in both), and the
  codebase already uses `QPointer<QWidget>` widely, but only the Qt 6.12 Linux build here was
  compiled (`build-5-green.log`, `build-14-reapplied.log`, EXIT=0).

## Other findings

- `Lv2MidiHandoffTest::midiInputHandoffIsBoundedAndLockFree()` failed once under parallel
  family load at `tests/src/core/Lv2MidiHandoffTest.cpp:186` (`queue.pop(event)` returned
  FALSE) and passed alone on both builds and in the rerun family (6/6). Unrelated to this
  cluster; noted for the owner, not fixed here.
- The first three RED attempts failed on a test-side visibility precondition
  (`helpWindow->isVisible()`), because the test view initially neither showed itself nor
  wired the Help button as the product dialog does. Those runs (`test-1-red.log`,
  `test-2-red.log`, `test-3-red.log`) are superseded by `test-4-red.log`; the test now
  reproduces the product wiring. No product code changed for those attempts.
- Sibling pattern (not in this cluster, not changed): other workspace-owned subwindow
  pointers are also stored raw by their owners (e.g. `m_vi->m_subWindow` in
  `plugins/Vestige/Vestige.cpp` and `plugins/VstEffect/VstEffectControls.cpp`); each has
  its own teardown order and should be audited separately rather than swept into this fix.
