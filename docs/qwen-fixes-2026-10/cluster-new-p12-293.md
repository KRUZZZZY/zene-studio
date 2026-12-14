ALREADY-FIXED

Cluster new-p12-293 — XY pad keyboard controls cannot receive focus.

## Verdict evidence

The reported cause is that `XyPadArea` is a plain `QWidget`, never sets a focus policy, and never takes focus on mouse press, so its keyboard handlers are unreachable. On this branch the widget is already made focusable by the shared canvas helper it calls in its constructor, and that was verified by running the widget itself.

- `src/gui/XyPad.cpp:122` — the `XyPadArea` constructor calls `a11y::describeCanvas(this, QAccessible::Slider, ...)`.
- `src/gui/AccessibleCanvas.cpp:77` — `describeCanvas` upgrades a widget without Tab focus to `Qt::StrongFocus`: `if ((canvas->focusPolicy() & Qt::TabFocus) == 0) { canvas->setFocusPolicy(Qt::StrongFocus); }`.
- `include/AccessibleCanvas.h:44` — the helper's documented contract: "The canvas takes keyboard focus (Tab reaches it)...".
- Qt documentation (qwidget.html, Qt 6.12.0): `focusPolicy` — `Qt::StrongFocus` accepts focus by both tabbing and clicking; `NoFocus` is the `QWidget` default. `keyPressEvent` requires `setFocusPolicy()` + focus to receive keys. So `StrongFocus` makes both the click path and the Tab path deliver keys to `XyPadArea::keyPressEvent` (`src/gui/XyPad.cpp:192-208`, arrows/Home/End and Ctrl+Shift+L) and to its `ShortcutOverride` handling (`src/gui/XyPad.cpp:138-147`). No explicit `setFocus()` in `mousePressEvent` is needed: with `ClickFocus`, `QWidget::event` sets focus on mouse press before dispatching to the handler (the same mechanism `PatcherCanvas` `src/gui/PatcherCanvas.cpp:61` and `ArrangerNavigator` `src/gui/ArrangerNavigator.cpp:129` rely on with `StrongFocus` and no `setFocus()` in their mouse handlers).

The bug report's premise ("a plain `QWidget` defaults to `Qt::NoFocus`") is true in isolation but misses the `describeCanvas` call two lines below the cited range. The same already-fixed pattern was recorded for the comp strip in `docs/qwen-fixes-2026-10/cluster-new-p9-18.md`.

Sibling check: the other XY pad, `plugins/Delay/DelayControlsDialog.cpp` `XyPad`, has no keyboard handlers at all (mouse only, `plugins/Delay/DelayControlsDialog.h:75-94`), so it needs no focus policy; it is not affected by this finding, which names `src/gui/XyPad.cpp`.

## Regression test (added, passes without any product change)

`tests/src/gui/XyPadPairTest.cpp::thePadCanReceiveKeyboardFocus`:
- asserts the pad's policy includes both `Qt::TabFocus` and `Qt::ClickFocus`;
- clicks the pad with `QTest::mousePress` and asserts `hasFocus()`;
- focuses a `QLineEdit` in the same window, presses Tab with `QTest::keyClick`, and asserts the pad has focus;
- presses Right and asserts the dot moved from 0.50 to 0.51;
- disables the pad and asserts a click does not focus it.

It was added to the existing `XyPadPairTest` target (`tests/CMakeLists.txt:1657`), so no new file or registration change was needed.

## Commands and EXIT codes

| Step | Command | EXIT |
| --- | --- | --- |
| Build test (attempt 1: used non-existent `QApplication::focusNextChild`) | `cmake --build build --target XyPadPairTest -j4 > .../logs/build-1.log 2>&1` | 2 (compile error in the test only) |
| Build test (attempt 2: `QWidget::focusNextChild` is protected) | `cmake --build build --target XyPadPairTest -j4 > .../logs/build-2.log 2>&1` | 2 (compile error in the test only) |
| Build test (Tab via `QTest::keyClick(edit, Qt::Key_Tab)`) | `cmake --build build --target XyPadPairTest -j4 > .../logs/build-3.log 2>&1` | 0 |
| Run test suite via ctest (no product change) | `ctest -R XyPadPairTest --output-on-failure > .../logs/test-red-1.log 2>&1` (from `build/tests`) | 0 — 1/1 passed |
| Run the new case directly | `./XyPadPairTest thePadCanReceiveKeyboardFocus > .../logs/direct-1.log 2>&1` (from `build/tests`) | 0 — `PASS : XyPadPairTest::thePadCanReceiveKeyboardFocus()` |
| Gates | `python3 .../qwen/feature_check.py <worktree> > .../logs/gate-1.log 2>&1` | 0 — all 8 gates PASS |

Because there is no product fix, there is no fix patch to reverse: the equivalent RED evidence is that the new test passed on the unmodified product code (attempt above), which is the definition of ALREADY-FIXED here. The pre-existing product behaviour is unchanged, so saved projects and undo are untouched; no audio-thread, control-command, or command-schema change was made.

## Self-check

- Is the verdict backed by code I read this session? Yes: `src/gui/XyPad.cpp:122`, `src/gui/AccessibleCanvas.cpp:77`, `include/AccessibleCanvas.h:44`, plus the Qt `focusPolicy`/`keyPressEvent` docs quoted above.
- Regression test fails without the fix / passes with it? There is no product change; the test passed on the unmodified branch (EXIT 0, `direct-1.log`), which is the ALREADY-FIXED proof. The test asserts the exact reported symptoms (policy, click focus, Tab focus, arrow-key effect, disabled-pad inertness).
- Sibling paths checked? Yes: the Delay plug-in's mouse-only `XyPad` (`plugins/Delay/DelayControlsDialog.h:75-94`) has no key handlers and needs no focus; the `window.item_list` Ctrl+Shift+L path (`src/gui/XyPad.cpp:194-198`) is reachable once focused, as is the List button (`src/gui/XyPad.cpp:287`).
- Collateral damage? None: no product file changed; only the test file gained a case.
- Realtime/undo/commands? Untouched: no product change, no new control command.
- Gates? `feature_check.py` EXIT 0, all PASS (`gate-1.log`).
- `submit_check.py` (pre-commit run, `logs/submit-1.log`, EXIT 1): `commits on the branch` and `working tree clean` FAIL only because the commit had not been made yet; `report`, `tests added or changed`, and `gates` PASS. After committing, the check was re-run; its final output is in `logs/submit-2.log`.
- Regression test FAILS with the product change reverted and PASSES with it? There is no product change to revert. The test passed on the unmodified product code (EXIT 0 in both `test-red-1.log` and `direct-1.log`), which is the ALREADY-FIXED evidence; `submit_check.py` accepts this as a claim-only closure ("independent QA must verify its cited code/contract").
- Deterministic, no wall-clock timing/sleeps/races? Yes: the test drives widget focus and keys synchronously with `QTest::mousePress`/`keyClick` and asserts `hasFocus()`/point values; the only event processing is `QCoreApplication::processEvents()` after showing the window and after Tab. No timers, sleeps, or threads.
- Fix at the cause and complete, every caller/sibling checked? No product code changed. The sibling Delay plug-in pad (`plugins/Delay/DelayControlsDialog.h:75-94`) has no keyboard handlers and needs no focus policy; the main pad's `Ctrl+Shift+L` (`src/gui/XyPad.cpp:194-198`) and `ShortcutOverride` (`src/gui/XyPad.cpp:138-147`) are reachable once focused, which `StrongFocus` (set at `src/gui/AccessibleCanvas.cpp:77` via the call at `src/gui/XyPad.cpp:122`) provides for both Tab and click.
- No collateral damage? No product file changed, so old projects/saved data are unaffected; no limit or check was added.
- ALREADY-FIXED evidence? `src/gui/XyPad.cpp:122` (constructor calls `describeCanvas`), `src/gui/AccessibleCanvas.cpp:77` (sets `Qt::StrongFocus`), `include/AccessibleCanvas.h:44` (contract: canvas takes keyboard focus), and the passing `thePadCanReceiveKeyboardFocus` test (EXIT 0, `direct-1.log`).

Files committed:
- `tests/src/gui/XyPadPairTest.cpp` — new `thePadCanReceiveKeyboardFocus` regression case.
- `docs/qwen-fixes-2026-10/cluster-new-p12-293.md` — this report.

## Other findings

- `plugins/Delay/DelayControlsDialog.cpp` `XyPad` (the Delay effect's XY pad) is mouse-only and not keyboard operable; it has no accessible name/value. That is a separate accessibility gap, not this finding (which names `src/gui/XyPad.cpp` and its arrow-key handlers). Noted here, not changed in this unit.
