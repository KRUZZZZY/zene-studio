FIXED

# cluster new-p9-544 — Boundary keys can trigger window shortcuts (`src/gui/XyPad.cpp`)

Finding: "The pad accepts a `ShortcutOverride` only when a key would change its point. At an axis boundary, an arrow or
Home/End key is left for the window's shortcut handler."

Logs for this run: `~/.config/kads/zene/state/runs/new-p9-544.r1/logs` (`proof.json` there). Worktree
`.../kads-new-p9-544`, branch `bugs/qwen-new-p9-544`.

## Verdict: REAL

- `src/gui/XyPad.cpp:141` (before the fix) claimed the key only when it would move the dot:
  `if (event->type() == QEvent::ShortcutOverride && keyed(static_cast<QKeyEvent*>(event)) != m_point)`.
  `keyed()` clamps to 0..1 (`src/gui/XyPad.cpp:162-170`), so at an axis end it returns `m_point` and the pad left the
  key unclaimed. The pad's own `Ctrl+Shift+L` never moves the dot, so it was *always* unclaimed.
- Intended contract, stated in the code: `include/PanelShortcuts.h:53` and `src/gui/PanelShortcuts.cpp:29,266-270` —
  a canvas claims its bound key through `ShortcutOverride` "the way XyPad claims its arrows". `include/XyPad.h:44-46`
  documents the pad's keys and `Ctrl+Shift+L`.
- What Qt does with an unclaimed override, measured on this box before any product edit
  (`$TMPDIR/shortcut-probe`, Qt 6.12, offscreen, pad in a shown window, `QTest::keyClick` to the focused pad):
  `acceptOverride=0 ... shortcutFired=1` (window shortcut ran, pad never saw a KeyPress) and
  `acceptOverride=1 ... shortcutFired=0` (pad kept the key). Same for `Qt::WindowShortcut` and `Qt::ApplicationShortcut`.
- Reproduced end to end on this branch: `logs/018-test-red.log` / `logs/027-test-reversed.log` —
  `Actual (leftRuns): 1, Expected (0): 0` with the pad focused at X = 0, and `Actual (axisListRuns): 1`.

## The fix (at the cause, one predicate for both paths)

- `include/XyPad.h:77-80`: new private `bool ownsKey(const QKeyEvent*) const` — whether the key is one of the pad's own
  while it has the focus, independent of whether it can still move the dot.
- `src/gui/XyPad.cpp:112-115`: `listsTheAxes()` — the pad's `Ctrl+Shift+L`, the one owned key that never moves the dot
  (previously an inline test inside `keyPressEvent`).
- `src/gui/XyPad.cpp:157-160`: `ownsKey()` = `listsTheAxes() || keyAxis() != NoAxis`.
- `src/gui/XyPad.cpp:146-156`: `event()` claims, at line 149 the `ShortcutOverride` for `ownsKey()` instead of "the point would change".
- `src/gui/XyPad.cpp:207`: `keyPressEvent()` uses the same `listsTheAxes()`, so the two paths into the pad's keys cannot
  drift apart again. `keyed()` and the `to == m_point` early-out stay: at an end a key is consumed, not acted on.
- Siblings checked: `arrangerkeys::claims()` (`src/gui/ArrangerClipKeys.cpp:302-309`) is the same shape — a pure
  ownership predicate that includes the item-list chord `Ctrl+Shift+L` and returns false for chords it does not own;
  the panel shortcut router (`src/gui/PanelShortcuts.cpp:277-291`) claims on ownership, not on effect. The pad's
  `StepGrid`/`CompSwipeStrip` canvases are untouched and keep their own claim rules. No caller of `keyed()` changed.
  `keyAxis()` still masks `Shift` and keypad modifiers, so `Shift+Left` is owned (coarse step) and `Ctrl+Left`,
  `Alt+Home`, `Ctrl+L`, `Tab`, `Escape` are not.

## Regression tests (new file, registered)

`tests/src/gui/XyPadWindowShortcutTest.cpp` (236 lines, fork-NEW, registered in `tests/CMakeLists.txt:1531-1533` and
`:4610`, `tests/all-sources.txt`, `tests/fork-sources.txt`; the registration of the inherited `tests/CMakeLists.txt` is
declared in `tests/upstream-modifications.txt`). It was split out of `XyPadPairTest.cpp` because that file sat at 498 code
lines — 2 under the 500-line ratchet — and `tests/file-length-gate.sh --check` reported
`REGRESSION: new file over 500 lines: tests/src/gui/XyPadPairTest.cpp (613)` (`logs/012-file-length-gate.log`, exit 1).

| test | asserts |
|---|---|
| `theXyPadClaimsItsOwnKeysAtAnAxisEnd` | at X = Y = 0 and X = Y = 1 every owned key is claimed (`Left/Right/Home/End/Up/Down/PageUp/PageDown`, `Shift+Left`, `Ctrl+Shift+L`) and the unowned ones are not (`Ctrl+Left`, `Alt+Home`, `Ctrl+L`, `Tab`, `Escape`) |
| `aWindowShortcutCannotTakeThePadsKeyAtAnAxisEnd` | real key delivery to the focused pad in a shown `XyPadDialog` with `Qt::ApplicationShortcut`s bound to `Left`/`Home`: the shortcuts run 0 times, the dot stays at (0,0), the macro does not change; a `Ctrl+Left` shortcut still runs once |
| `thePadsAxisListKeyOpensTheListOverAWindowShortcut` | `Ctrl+Shift+L` on the focused pad does not run the shortcut bound to it and opens the axis list, which lists the pad's two axes |

Determinism: `QTest::keyClick` delivers synchronously through `QApplication::notify` (ShortcutOverride → shortcut map),
so there is no timer, sleep, thread or window-activation race; the shortcut runs are counted in the same call. The proof
PNG is written only when `ZENE_GUI_PROOF_DIR` is set (`tests/src/gui/MainWindowTest.cpp:497-507` idiom), a no-op
otherwise. No `QSKIP`/`QEXPECT_FAIL` anywhere; short functions (lizard: no new CCN item, `logs/023-gates.log`).

## Commands and exit codes (all unpiped, logs in the run's log folder)

| # | command (cwd worktree unless noted) | exit |
|---|---|---|
| 025 | `git diff HEAD -- src/gui/XyPad.cpp include/XyPad.h > logs/fix.patch`; `git apply -R logs/fix.patch` | DIFF 0, REVERSE 0 |
| 026 | `cmake --build build --target XyPadWindowShortcutTest -j4` | 0 |
| 027 | `cd build/tests && ctest -R XyPadWindowShortcutTest --output-on-failure` | **8** (3 tests FAIL) |
| 028 | `git apply logs/fix.patch` | 0 |
| 029 | `cmake --build build --target XyPadWindowShortcutTest XyPadPairTest CanvasKeyboardTest zene -j4` | 0 |
| 030 | `cd build/tests && ZENE_GUI_PROOF_DIR=…/gui-proof ctest -R 'XyPadWindowShortcutTest\|XyPadPairTest\|CanvasKeyboardTest\|ItemList' --output-on-failure` | **0** (5/5 pass) |
| 031 | `cd build/tests && ctest -R 'Shortcut\|XyPad\|ItemList\|CanvasKeyboard' --output-on-failure` | 8 (5 pass; 4 binaries not built in this lane = "Not Run"; `ControlPluginShortcuts` FAILED on a missing LADSPA plug-in, see Other findings) |
| 023 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0**, all 8 rows PASS |

`git apply -R` of the product change and the failing run is `027` (exit 8: `claimedBy(...Key_Left...)` returned FALSE;
`leftRuns` 1; `axisListRuns` 1); re-applied, the same test passes (`030`, exit 0). An earlier identically-shaped pair is
in `logs/017`/`018` (build 0, test 8) and `logs/020`/`021` (build 0, test 0). One earlier attempt at that transcript
failed: `logs/024-reverse.log` shows `REVERSE_EXIT=128` ("No valid patches in input") because the product change was by
then staged and plain `git diff` prints nothing; `025` redoes it with `git diff HEAD --` (66-line patch, `REVERSE_EXIT=0`).

Two environment notes from this run, both worked around, neither a product change: `test 004` exited 8 only because
`ItemListPanelTest`/`ItemListButtonsTest` had not been built yet (logs 005 rebuilt them); `013-build-red-companion.log`
exited 2 with `No rule to make target 'XyPadWindowShortcutTest'` because the lane build tree did not know the new target —
`cmake -S . -B build` is refused by the lane guard (`logs/015-configure.log`, exit 97, "configuring is the parent's job"),
and building an existing target (`logs/016-build-regenerate.log`, exit 0) let the Makefile's own
`cmake_check_build_system` regenerate and register test #546.

## GUI proof

Driven by the test itself (real key delivery to the focused pad widget), images written by `ZENE_GUI_PROOF_DIR`
(`logs/gui-proof`, `sha256` in `proof.json`):

- `new-p9-544-1-pad-at-x-zero.png` — the XY pad dialog on channel 13 with `X: Cutoff`, `Y: Drive` and the dot in the
  bottom-left corner (X = 0, Y = 0) after `Left` and `Home` were pressed on the focused pad: the keys were consumed, the
  dot did not move, the window shortcuts bound to them did not run (asserted in the same test).
- `new-p9-544-2-axis-list.png` — the axis list the pad opened from its own `Ctrl+Shift+L`, with a window shortcut bound to
  that key: rows `1 X (left-right) Cutoff 0 %`, `2 Y (up-down) Drive 0 %`. On the unfixed build that shortcut ran instead
  (`axisListRuns: 1`, `logs/027-test-reversed.log`) and no list appeared.

## No collateral damage, realtime, undo, commands

- Only `XyPadArea::event()`, `keyPressEvent()` and their two small predicates changed; painting, pointer mapping,
  macro sending and `keyed()`'s clamping are untouched. Saved data and project files are not involved (no model, no
  serialisation, no command schema).
- No control command added or changed (`tools/mcp-zene-control/zene_control/commands_snapshot.json` untouched), so the
  ControlCommandsSnapshot canary cannot move. Undo: the pad still sends one `rack.macro_set_pair` per key that moves the
  dot; a boundary key now consumes without sending, so it adds no undo step.
- Realtime: `src/gui/XyPad.cpp` is GUI-only (no `process`/`play`/render path); the change adds no allocation, lock, wait
  or log anywhere, and nothing new runs on the audio thread.
- Portability: `QEvent::ShortcutOverride`, `QKeyEvent`, `QShortcut`, `keySequence()` (`include/DeprecationHelper.h:149`,
  the repo's Qt5/Qt6-safe key+modifier helper) — no Qt-6-only API, no platform-specific path handling.

## Completion check

`python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-544` — unpiped exit **0**
(`logs/032-submit-check.log`): commits on the branch, working tree clean, report, tests added, new test file
registered, gates (feature_check.py) all PASS; every ASK item is answered below.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted product diff:
  `logs/025-reverse.log` `REVERSE_EXIT=0`, then `logs/026-build-reversed.log` `BUILD_EXIT=0` and
  `logs/027-test-reversed.log` `TEST_EXIT=8` with three specific failures
  (`theXyPadClaimsItsOwnKeysAtAnAxisEnd` — `claimedBy(&pad, Qt::Key_Left, Qt::NoModifier)` returned FALSE;
  `aWindowShortcutCannotTakeThePadsKeyAtAnAxisEnd` — `leftRuns` 1; `thePadsAxisListKeyOpensTheListOverAWindowShortcut` —
  `axisListRuns` 1). Re-applied: `logs/028-reapply.log` `APPLY_EXIT=0`, `logs/029-build-green-final.log`
  `BUILD_EXIT=0`, `logs/030-test-green-final.log` `TEST_EXIT=0` (5/5). `fix.patch` in the log folder is the exact
  product diff used.
- **The test is deterministic.** No wall-clock timing, sleeps or threads: `QTest::keyClick` → `QApplication::notify`
  delivers the ShortcutOverride to the focus widget and matches the shortcut map synchronously in the same call; the
  counters are read right after. The seam is the real Qt event path plus a real `QShortcut` (`Qt::ApplicationShortcut`,
  the context `src/gui/MainWindow.cpp:426-427` gives Undo/Redo); the pad's position is injected with `rack.macro_set 0.0`
  before the dialog opens, so no polling is needed. The screenshot helper is a no-op unless `ZENE_GUI_PROOF_DIR` is set.
- **The fix is at the cause and complete.** One predicate (`ownsKey`) now serves both paths into the pad's keys
  (`event()`'s ShortcutOverride and `keyPressEvent()`), and it is the shape the two siblings already use
  (`src/gui/ArrangerClipKeys.cpp:302-309`, `src/gui/PanelShortcuts.cpp:277-291`); every key the pad owns is covered
  (`Shift` and keypad variants through `keyAxis`), every key it does not own still reaches the window, and the
  `Ctrl+Shift+L` chord is claimed together with the branch that runs it, so the two can no longer disagree.
- **No collateral damage.** No model, project file or save format is touched; no new limit or check is added; the pad's
  move, clamp, undo-step and macro-send behaviour is unchanged (the dot is asserted stationary at the boundary, and the
  existing `XyPadPairTest` key/pointer/undo cases plus `CanvasKeyboardTest::theXyPadMovesFromTheKeys` still pass,
  `logs/030`), and `Ctrl+Left`/`Alt+Home`/`Ctrl+L`/`Tab`/`Escape` remain the window's.
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so that ASK has no work to do; the code that showed the defect
  is quoted above with its pre-fix line, and the failing runs prove it was still there on this branch.

## Other findings

- `ControlPluginShortcuts` (test #983) fails in this lane because the LADSPA host plug-in `ladspaeffect` is not built
  here (`the LADSPA host plugin 'ladspaeffect' is not in this build`); no `*ladspa*` binary exists in `build/`
  (`logs/031-test-shortcut-family.log`). Unrelated to this change; not touched.
- `ShortcutsPageTest`, `ShortcutsCommandsTest`, `PanelShortcutsTest`, `PluginShortcutsTest` are "Not Run" in this lane
  (their binaries are not built); they are not evidence either way.
- `tests/src/gui/XyPadPairTest.cpp` sat at 498 of the 500-line ratchet before this lane, so any further regression there
  needs a companion file; that is why the new tests live in their own file.
