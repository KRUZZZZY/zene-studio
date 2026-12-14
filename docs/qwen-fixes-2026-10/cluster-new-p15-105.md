FIXED

# Cluster new-p15-105: LV2 help-window pointer can outlive its window

## Verdict evidence

REAL. Before the fix, `include/Lv2ViewBase.h:118` held the help window as a raw
`QMdiSubWindow* m_helpWindow = nullptr`. The window is created and owned by the main
window's workspace, not by the view: `MainWindow::addWindowedWidget`
(`src/gui/MainWindow.cpp:821-844`) news a `SubWindow` parented to
`m_workspace->viewport()` (`:824`), adds it to the workspace (`:842`) and returns it;
`Lv2ViewBase` stores it at `src/gui/Lv2ViewBase.cpp:183`. Every later use dereferenced
that raw pointer with only a non-null test:

- destructor: `closeHelpWindow(); delete m_helpWindow;` (old `src/gui/Lv2ViewBase.cpp:206-208`)
- `toggleHelp(bool)` show/raise/hide under `if (m_helpWindow)` (old `:222-229`)
- `closeHelpWindow()` close under `if (m_helpWindow)` (old `:234-237`)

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

## Regression test (round 2: test-owned fixture)

`tests/src/gui/Lv2ViewBaseLifetimeTest.cpp` `helpWindowDestroyedFirstIsSafe()`: builds a
view over the test-owned LV2 fixture, shows the view, toggles the view's own Help button
(wired exactly as the product dialog wires it,
`plugins/Lv2Effect/Lv2FxControlDialog.cpp:48-49`), verifies the floated help label is
visible, then deletes the help window through its owning `QMdiArea` first
(`removeSubWindow` + `delete`, the workspace teardown order), and then drives
`toggleHelp(true)`, `toggleHelp(false)`, `closeHelpWindow()` and the view destructor.
Before the fix the process dies with SIGSEGV at the first of those dereferences; after the
fix every call is a no-op and the slot passes. The slot is synchronous (direct calls, one
`processEvents` after showing): no sleeps, no wall clock, no races.

Round 1 made this test depend on a *system-installed* LV2 effect with help text, which the
reviewer correctly rejected: with `LV2_PATH=/nonexistent` it asserted on an empty URI
(EXIT=8), and with `WANT_LV2=OFF` it `QFAIL`ed although the host is optional. Round 2 fixes
both without weakening anything:

- **Fixture**: `tests/data/lv2-test-instrument/` (the MX-157 bundle built into the build
  tree, `urn:zene:test:lv2-instrument`) now carries an `rdfs:comment`
  (`lv2-test-instrument.ttl`), which is exactly what `Lv2ViewBase` turns into a Help
  subwindow (`src/gui/Lv2ViewBase.cpp:170-188`). `tests/CMakeLists.txt` (the MX-157 block,
  `:5299-5325`) now also passes `LV2_TEST_INSTRUMENT_DIR` to `Lv2ViewBaseLifetimeTest` and
  adds the `lv2-test-instrument` build dependency, next to `InstrumentLatencyPdcTest`,
  `Lv2StateTest` and `Lv2MidiHandoffTest`.
- **Seam**: `initTestCase()` puts the fixture directory on `LV2_PATH` before
  `guitest::startGui`, because `Lv2Manager` loads its world once in its constructor
  (`src/core/lv2/Lv2Manager.cpp:170-186`) — the same seam `InstrumentLatencyPdcTest`
  uses (`tests/src/core/InstrumentLatencyPdcTest.cpp:385-387`). `pluginWithHelpText`
  resolves the fixture URI first (asserting it is in this process's world), falling back
  to the first installed loadable plug-in with help text. With `LV2_PATH=/nonexistent`
  the log shows `Lv2 plugin SUMMARY: 1 of 1 loaded` — only the fixture.
- **No-LV2 configuration**: with `LMMS_HAVE_LV2` off the new slot returns (a pass) and
  `initTestCase` compiles without the `qputenv`, mirroring the pre-existing slot's own
  convention at `:127-128` (which still `QSKIP`s there — untouched, not weakened, and no
  new skip was added). The test target is already registered unconditionally
  (`tests/CMakeLists.txt:1549`, offscreen property `:4884`), so a `WANT_LV2=OFF` build
  runs it and passes.

The pre-existing slot `helpWindowIsDestroyedWithItsView()` (normal order: view dies first,
window must be gone) now resolves through the same fixture helper and still passes; its
two pre-existing `QSKIP`s were not touched, added to, or removed. Note the workspace floats
subwindows off screen (`SubWindow::s_floatOutside`, `src/gui/SubWindow.cpp:205-213`):
showing the subwindow shows its content widget and hides the frame, so the test asserts on
`helpWindow->widget()->isVisible()`, and the "before" capture uses `window: "active"` on
the floated help label.

## GUI harness (src/gui change)

The changed entry point is the LV2 view's Help button / help subwindow lifecycle, driven
in the test above and captured with the product's `window.screenshot` command
(`src/gui/ControlCommandsShell.cpp:393-429`) from the same test binary, run as
`QWEN_CAPTURE_DIR=<logdir>/shots QT_QPA_PLATFORM=offscreen ./Lv2ViewBaseLifetimeTest`
from `build/tests` (`EXIT=0`, log `test-7-capture.log` in the r2 log folder):

- `shots/lv2-help-before-destroy.png` (sha256
  `a3a99c5af515dd54a1f2296ddeceeae08c2e4ab3940fc4cf573ed11c370dfedd`, 3836 bytes):
  the floated help window showing the fixture's own text, "Zene LV2 test instrument help
  text.", captured as the active window. Opened and inspected this session.
- `shots/lv2-help-after-destroy.png` (sha256
  `fa0dd60a04bfefdf322a4ae373a411a4d36b4078c8cab2f8d0aa5613db7ea268`, 122367 bytes):
  the main window after the workspace destroyed the help window first and the view's
  destructor ran without touching it.

Round 1's screenshots (system mda plug-in text) are superseded by these fixture captures.

## Verification (all commands run in this worktree; round-2 LOG =
## /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-105.r2/logs; round-1 logs are in the
## sibling r1 folder and are cited where relevant)

| Step | Exact command | EXIT |
|---|---|---|
| Round-2 build (fixture + CMake wiring + test, product fix present) | `cmake --build build --target Lv2ViewBaseLifetimeTest -j4 > LOG/build-1.log 2>&1; echo EXIT=$?` | 0 |
| GREEN run, default env | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-1-green.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** — 1/1 passed |
| GREEN run, reviewer's repro | `LV2_PATH=/nonexistent ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-2-nonexistent.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** — 1/1 passed (was EXIT=8 in round 1) |
| 4b: product diff vs. round-1 parent | `git diff b0a1ed68be HEAD -- include/Lv2ViewBase.h src/gui/Lv2ViewBase.cpp > LOG/fix.patch; echo PATCH_EXIT=$?` | 0 (60 lines; `git diff HEAD` is empty because round 1 already committed the fix) |
| 4b: reverse fix | `git apply -R LOG/fix.patch; echo REVERSE_EXIT=$?` | 0 |
| 4b: rebuild reversed | `cmake --build build --target Lv2ViewBaseLifetimeTest -j4 > LOG/build-2-reversed.log 2>&1; echo EXIT=$?` | 0 |
| 4b: reversed run must FAIL (also under `LV2_PATH=/nonexistent`) | `LV2_PATH=/nonexistent ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-3-reversed.log 2>&1; echo EXIT=$?` (from `build/tests`) | **8** — `SUMMARY: 1 of 1 loaded` (fixture only), normal slot PASS, then SIGSEGV in `helpWindowDestroyedFirstIsSafe()` |
| 4b: reapply fix | `git apply LOG/fix.patch; echo REAPPLY_EXIT=$?` | 0 |
| 4b: rebuild reapplied (zene + test + header includers) | `cmake --build build --target zene Lv2ViewBaseLifetimeTest lv2effect lv2instrument -j4 > LOG/build-3-reapplied.log 2>&1; echo EXIT=$?` | 0 |
| 4b: reapplied run must PASS (also under `LV2_PATH=/nonexistent`) | `LV2_PATH=/nonexistent ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-4-reapplied.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** |
| GREEN run, default env, final binary | `ctest -R '^Lv2ViewBaseLifetimeTest$' --output-on-failure > LOG/test-5-green.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** |
| LV2 family build | `cmake --build build --target Lv2StateTest LinkedModelGroupViewLifetimeTest ControlDeviceCatalogueTest LinkedModelGroupsTest Lv2MidiHandoffTest -j4 > LOG/build-4-family.log 2>&1; echo EXIT=$?` | 0 |
| LV2 family run | `ctest -R 'Lv2\|LinkedModel' --output-on-failure > LOG/test-6-family.log 2>&1; echo EXIT=$?` (from `build/tests`) | **0** — 6/6 passed |
| GUI capture run | `QWEN_CAPTURE_DIR=LOG/shots QT_QPA_PLATFORM=offscreen ./Lv2ViewBaseLifetimeTest > LOG/test-7-capture.log 2>&1; echo EXIT=$?` (from `build/tests`) | 0; both PNGs written, before-shot inspected |
| `WANT_LV2=OFF` configure attempt | `cmake -S . -B LOG/build-nolv2 -DWANT_LV2=OFF > LOG/build-5-nolv2-configure.log 2>&1; echo EXIT=$?` | 97 — lane guard: "configuring is the parent's job" (see Self-check, unverified) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOG/gates-1.log 2>&1; echo EXIT=$?` | **0** — RESULT: PASS, all 8 checks PASS |
| Whitespace | `git diff --check; echo EXIT=$?` | 0 |

Round-1 history (r1 logs, superseded): RED SIGSEGV at `test-4-red.log`, GREEN
`test-5-green.log`, 4b reversed `test-15-reversed.log` / reapplied `test-16-reapplied.log`,
family 6/6 at `test-12-family.log`, gates PASS. One family run there
(`test-9-family2.log`, EXIT=8) failed `Lv2MidiHandoffTest` at `queue.pop(event)` under
parallel load; it passes alone on both builds and in family reruns (see Other findings).

## Registration

- `tests/upstream-modifications.txt`: round-1 line for `include/Lv2ViewBase.h` (kept), plus
  two round-2 lines: `tests/data/lv2-test-instrument/lv2-test-instrument.ttl` (help text)
  and `tests/CMakeLists.txt` (fixture block extended to this test).
- `tests/fork-sources.txt`: unchanged — no new product file; the fixture TTL is already
  listed (`tests/all-sources.txt`) and the test target was already registered
  (`tests/CMakeLists.txt:1549`, offscreen property `:4884`). Gates confirm:
  `fork-sources PASS`, `all-sources-reproduce PASS`.

## Files committed

Round 1 (`de8200a824`): `include/Lv2ViewBase.h`, `src/gui/Lv2ViewBase.cpp`,
`tests/src/gui/Lv2ViewBaseLifetimeTest.cpp`, `tests/upstream-modifications.txt`, this report.
Round 2 (this commit): `tests/data/lv2-test-instrument/lv2-test-instrument.ttl`,
`tests/CMakeLists.txt`, `tests/src/gui/Lv2ViewBaseLifetimeTest.cpp`,
`tests/upstream-modifications.txt`, this report. No product file changed in round 2.

## Self-check

- **Decision with evidence**: REAL — raw pointer at old `include/Lv2ViewBase.h:118`,
  workspace-owned window at `src/gui/MainWindow.cpp:824,842`, unguarded dereferences at the
  old `src/gui/Lv2ViewBase.cpp:206-208,222-229,234-237`. Not ALREADY-FIXED (new-p9-242
  added the `delete` but kept the raw pointer) and not FALSE-POSITIVE (the workspace, not
  the view, is the owner).
- **Deterministic regression test**: `helpWindowDestroyedFirstIsSafe()` — synchronous
  delete through the owning `QMdiArea`, no sleeps/timing/races; SIGSEGV (EXIT=8) without
  the fix (`test-3-reversed.log`), PASS (EXIT=0) with it (`test-4-reapplied.log`,
  `test-5-green.log`), in both the default environment and under the reviewer's
  `LV2_PATH=/nonexistent` repro (`test-2-nonexistent.log`, `test-3-reversed.log`).
- **Fix at the cause, complete**: pointer type changed at the declaration; all three uses
  guard via `QPointer`; every `m_helpWindow` reference in the tree was enumerated by fff
  and there are no others.
- **No collateral damage**: normal order is byte-for-byte the same behaviour (the existing
  slot still passes and asserts the window is gone after view destruction); a plug-in
  without help text leaves the `QPointer` null exactly as the raw pointer was null; the
  fixture TTL change only adds a comment string (no port/URI/type change, so
  `Lv2StateTest`/`Lv2MidiHandoffTest`/`InstrumentLatencyPdcTest` are unaffected — family
  6/6 passed); no save/undo/control-command surface changed.
- **Valid environments (round-2 review points)**: (a) no system LV2 plug-in — the fixture
  is test-owned and put on `LV2_PATH` by the test; the `LV2_PATH=/nonexistent` runs above
  prove it. (b) `WANT_LV2=OFF` — the slot returns without `QFAIL`/`QSKIP` and
  `initTestCase` compiles without the `qputenv`, mirroring the pre-existing slot's
  convention. **Unverified by build**: a fresh `WANT_LV2=OFF` configure is refused in this
  lane (`build-5-nolv2-configure.log`, EXIT=97, "configuring is the parent's job"), so the
  no-LV2 compile was verified by reading the preprocessor structure, not by compiling it.
  The branch tree already used here is `LMMS_HAVE_LV2=TRUE`.
- **Realtime/undo/commands**: GUI-thread view teardown only; no allocation, lock, wait or
  log added anywhere, nothing on the audio thread touched, no control command added.
- **Gates**: `feature_check.py` RESULT: PASS, EXIT=0 (`gates-1.log`). `submit_check.py` was
  run after this report was written; every FAIL/"?" is answered here: the GUI change has a
  driven before-screenshot of the changed entry point (the floated help label via the
  view's own Help button, now showing the fixture's help text) and an after-screenshot of
  the main window; the manifest names the regression test with red_exit 8 / green_exit 0
  (r2 log folder).

## Other findings

- `Lv2MidiHandoffTest::midiInputHandoffIsBoundedAndLockFree()` failed once (round 1) under
  parallel family load at `tests/src/core/Lv2MidiHandoffTest.cpp:186` (`queue.pop(event)`
  returned FALSE); it passes alone on both builds and in every family rerun since
  (round-2 family 6/6, `test-6-family.log`). Unrelated to this cluster; noted for the
  owner, not fixed here.
- Sibling pattern (not in this cluster, not changed): other workspace-owned subwindow
  pointers are also stored raw by their owners (e.g. `m_vi->m_subWindow` in
  `plugins/Vestige/Vestige.cpp` and `plugins/VstEffect/VstEffectControls.cpp`); each has
  its own teardown order and should be audited separately rather than swept into this fix.
- The pre-existing `Testing/Temporary` files in the worktree were present before review and
  were left untouched, as instructed.
