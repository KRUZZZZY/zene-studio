FIXED

## Decision: REAL

`src/gui/PerformView.cpp:483-492` is `launchSelected`. Before this fix its body was (`:483-489`):

```cpp
void PerformView::launchSelected()
{
	if (m_scenes <= 0) { return; }
	const int scene = m_selected;
	report(run(QStringLiteral("session.launch_scene"), {{QStringLiteral("scene"), scene}}));
	moveSelection(1);          // <- unconditional
}
```

`report()` shows the refusal but never stops the next line: `moveSelection(1)` (`src/gui/PerformView.cpp:476-480`)
calls `select()` (`:469-473`), which writes `m_selected` whatever the reply was. So a refused launch leaves the
window pointing at a scene that never started, and the next Enter asks for the one after it.

The refusal is a real reply, not a hypothetical: `session.launch_scene` answers
`ControlErrorKind::InvalidArgs` for a scene outside the grid (`src/core/ControlCommandsSessionLaunch.cpp:218-223`)
and for a missing session model (`:213-215`), and `report()` announces exactly that message
(`src/gui/PerformView.cpp:431-436`).

The intended contract is the window's own documentation, `include/PerformView.h:60-62`: "Enter launches the
selected scene and selects the one after it". Selecting the next scene is the second half of *a launch*, so it
belongs to a launch that happened. The finding is REAL on this branch (the branch tip 34b5e30a24 still had the
unconditional `moveSelection(1)`; nothing had fixed it before).

## Fix (cause, smallest change)

`src/gui/PerformView.cpp:487-491` — the reply is kept and the advance is gated on it:

```cpp
	const ControlResult launched = run(QStringLiteral("session.launch_scene"), {{QStringLiteral("scene"), scene}});
	report(launched);
	if (launched.ok) { moveSelection(1); }
```

`include/PerformView.h:60-62` states the same contract now: Enter "…and, when that launch succeeds, selects the
one after it (a refused launch keeps the selection, so Enter asks for the same scene again)".

Nothing else changed: no command, schema, undo class or save format. A launch is `not_mutating` and records no
transaction (`src/core/ControlCommandsSessionLaunch.cpp:211`), so undo is untouched.

Callers and siblings checked:

- `launchSelected` has exactly two callers, the Enter and Return rows of the key table
  (`src/gui/PerformView.cpp:543-544`). There is no button for it.
- `moveSelection` / `select` also serve Up and Down (`:541-542`), which must keep moving the selection with no
  command at all; their behaviour is unchanged.
- `pressScene` (`src/gui/PerformView.cpp:439-452`, the digit keys and the scene buttons) selects the scene the
  performer pressed *before* launching it. That selection is the press itself, not an advance, and the next Enter
  retries the same scene, so it is left as it is.
- `pressStopAll`, `toggleTransport`, `stepTempo`, `stepSong` are untouched; none of them advances the selection
  on a failure.

## Round 2: the reviewer's send-back

Round 1 was sent back for one reason: the GUI artifact captured the perform window without pressing Enter, so it
did not show the changed interaction or its resulting state. Round 2 adds the capture to the GUI test itself
(`tests/src/gui/PerformViewTest.cpp:105-119`, called at `:334`), so the image is taken from the same real
`PerformView` that has just received the Return key, and replaces the artifact with
`cluster-new-p17-123-refused-enter.png` (see "GUI proof" below). Nothing else changed: the product diff is the one
from round 1 (`fix.patch`), and the regression, red/green, family and gate results below are re-run on the final
test.

## Regression test

`tests/src/gui/PerformViewTest.cpp:294-324` (`aRefusedLaunchKeepsTheSelection`), with the helper that moves the
selection the way the keys do (`:97-102`).

It drives the real `PerformView` through `QTest::keyClick(view, Qt::Key_Return)`, which the window's own key table
routes to `launchSelected` (`src/gui/PerformView.cpp:543-544`). The failure is injected at the registry's own
seam — the existing `CommandHandlerOverride` helper (`tests/src/gui/PerformViewTest.cpp:141-157`) replaces the
*registered* `session.launch_scene` handler with one that returns
`ControlResult::failure(ControlErrorKind::Refused, …)`, and the override's scope ends before the second press, so
the real handler is back. No clock, no sleep and no test-only product code are involved.

It asserts, in order:

1. selection 1, "Next: Drop" (setup through the keys);
2. after the refused Return: the selection is still 1, "Next: Drop" still names Drop, the status line carries the
   injected message, and nothing is playing in column 0 (the refused press launched nothing);
3. after a second Return, with the real command back: column 0 plays scene 1 (the scene the refusal left
   selected) and the selection is then 2 — a launch that went through still advances.

## Commands and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-123.r1/logs/`.

| Step | Command (cwd) | EXIT | Log |
|---|---|---:|---|
| RED build | `cmake --build build --target PerformViewTest -j4` (worktree) | 0 | `build-red-1.log` |
| RED test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 8 | `test-red-1.log` |
| GREEN build | `cmake --build build --target zene PerformViewTest PanelShortcutsTest -j4` | 0 | `build-green-1.log` |
| GREEN test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 0 | `test-green-1.log` |
| family | `ctest -R '^(PerformViewTest\|PanelShortcutsTest\|SessionGridViewTest)$' --output-on-failure` (needed `cmake --build build --target SessionGridViewTest`, EXIT 0, `build-family-1.log`) | 0 | `test-family-2.log` |
| 4b patch | `git diff -- src/gui/PerformView.cpp include/PerformView.h > …/fix.patch` | 0 | `reverse-1.log` |
| 4b reverse | `git apply -R …/fix.patch` | 0 | `reverse-1.log` |
| 4b RED build | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-red-7.log` |
| 4b RED test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 8 | `test-red-7.log` |
| 4b restore | `git apply …/fix.patch` | 0 | `reverse-2.log` |
| 4b GREEN build | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-green-8.log` |
| 4b GREEN test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 0 | `test-green-8.log` |
| final GREEN | same test with the final test file | 0 | `test-green-7.log` |
| final family | same family selection, final tree | 0 (3/3) | `test-family-3.log` |
| R2 green (full case) | `ctest -R '^PerformViewTest$' --output-on-failure` (final test, `build/tests`) | 0 | `test-green-1.log` |
| R2 family | `ctest -R '^(PerformViewTest|PanelShortcutsTest|SessionGridViewTest)$' --output-on-failure` | 0 (3/3) | `test-family-1.log` |
| R2 4b patch | `git diff 34b5e30a24..HEAD -- src/gui/PerformView.cpp include/PerformView.h > fix.patch` | 0 | `reverse-1.log` |
| R2 4b reverse | `git apply -R …/fix.patch` | 0 | `reverse-1.log` |
| R2 4b RED build | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-red-1.log` |
| R2 4b RED test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 8 | `test-red-1.log` |
| R2 4b restore | `git apply …/fix.patch` | 0 | `reverse-2.log` |
| R2 4b GREEN build | `cmake --build build --target zene PerformViewTest -j4` | 0 | `build-green-2.log` |
| R2 4b GREEN test | `ctest -R '^PerformViewTest$' --output-on-failure` (`build/tests`) | 0 | `test-green-2.log` |
| R2 GUI capture | `PERFORM_SCREENSHOT=…/cluster-new-p17-123-refused-enter.png QT_QPA_PLATFORM=offscreen ./PerformViewTest aRefusedLaunchKeepsTheSelection` (`build/tests`) | 0 | `gui-capture-2.log` |
| R2 gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) | `gates-1.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) | `gates-1.log` |
| GUI harness | `QT_QPA_PLATFORM=offscreen ZENE_TESTS_DIR=<worktree>/tests python3 <logs>/capture_perform.py build/zene <logs>/cluster-new-p17-123-perform.png` | 0 | `gui-screenshot-3.log` |

The RED runs fail where the bug is: `Actual (view->selectedScene()): 2 / Expected (1): 1`,
`Loc: [../../tests/src/gui/PerformViewTest.cpp(313)]`, `Totals: 14 passed, 1 failed, 0 skipped, 0 blacklisted`
(`test-red-1.log`, `test-red-7.log`). The GREEN runs: `100% tests passed out of 1`, `Totals` shows no failure
(`test-green-8.log`).

## GUI proof: the Enter press and the state it leaves

`tests/src/gui/PerformViewTest.cpp:105-119` (`captureWindow`) asks the product's own command,
`window.screenshot {"window": "active"}`, for the perform window from inside the test, right after
`QTest::keyClick(view, Qt::Key_Return)` came back refused (`:330-333`, the press at `:327`). The run names the file:

```
cd <worktree>/build/tests && PERFORM_SCREENSHOT=<logs>/cluster-new-p17-123-refused-enter.png \
    QT_QPA_PLATFORM=offscreen ./PerformViewTest aRefusedLaunchKeepsTheSelection
```

EXIT 0 (`gui-capture-2.log`: `Totals: 3 passed, 0 failed, 0 skipped, 0 blacklisted`). The PNG is 1024x720 - the
perform window's size, not the main window's 1600x1000, and the helper fails the test when the two differ - 48249
bytes, sha256 `cc57fab6a083973c41f7349d74991888ea38ae28acc4aa61f1411d0ce128ccaa`, byte-identical over four runs.

I looked at the image. It is the perform window **after the refused Enter**: `2 ▷ Drop ◀` is still the selected scene
(the bug would have left `3 ▷ Scene 3 ◀`), `Next: Drop` still names Drop, `Playing: nothing` says nothing launched, and
the status line at the bottom reads `injected session.launch_scene failure` - the refusal notice. That is exactly
the state the finding says the window must not skip away from, captured with the fix in place; with the product
change reversed the test fails before it reaches the capture (the RED runs below), so this command produces no
artifact from a buggy build.

The window has to be active for `window: "active"`, so the helper calls `view->show(); view->raise();
view->activateWindow()` before the shot: the offscreen platform has no window manager, and in a full-suite run an
earlier test leaves the main window active, where the size oracle fails loudly (`test-probe-2.log`: `active=0x0`,
`1600x1000`). The artifact therefore comes from the single-case run above, which is deterministic - four runs, one
sha256.

Why this is the GUI's own path and not the command's: the press is a real `QTest::keyClick` on the real
`PerformView` widget and travels `eventFilter`/`keyPressEvent` -> `performKey` -> `launchSelected`
(`src/gui/PerformView.cpp:531-554` for the key table, `:483-492` for the fix); the refusal is the registered `session.launch_scene` handler's
reply; the image is written by the product's `window.screenshot` handler. The control socket cannot press a key -
the 935 command ids in `tools/mcp-zene-control/zene_control/commands_snapshot.json` include none for keys, and
`docs/specs/SPEC-lua-api-v0.md:26` rules out GUI scripting - so an out-of-process `zene` cannot be made to receive
Enter; the in-process GUI test is the harness that drives it.

The round-1 socket driver (`capture_perform.py`, EXIT 0, `gui-screenshot-3.log`) is kept for what it does show -
the same window as the shipped binary renders it - but it opens the window and captures it without pressing Enter,
which is why round 1 was sent back. It is not the artifact for this fix.

## Test matrix

- **Normal path:** `theKeysPerform` (`tests/src/gui/PerformViewTest.cpp:261-290`) still launches with Enter and
  still advances to the next scene, and the second half of the new test launches scene 1 through the real command
  and then advances. `PanelShortcutsTest` (the `perform` shortcut scope) and `SessionGridViewTest` pass.
- **Failure path:** the injected refusal — selection kept, notice shown, nothing launched (steps 1-2 above).
- **Exhaustion:** not applicable. The launch path has no bounded resource (no queue, no capacity, no ring); the
  only failure is the command's own typed refusal, which the test injects through the same handler seam the
  product returns it from.
- **Reconfiguration path:** `rebuildScenes` (`src/gui/PerformView.cpp:296-315`) clamps `m_selected` after a grid
  resize; this fix does not touch it, and the grid resizes in `initTestCase` and in `SessionGridViewTest`.
- **Audio-thread constraints:** no render, process, play-handle or mixer code is touched; the diff is a GUI-thread
  branch on a reply. Nothing new allocates, locks, waits or logs on the audio thread.
- **Platforms:** no new API at all — one local `ControlResult` and an `if`. Qt 5.15/MSVC-compatible by
  construction; the Linux/Qt 6 build is what was verified here.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Round 2, on the final test
  (`new-p17-123.r2/logs/`): reverted with `git diff 34b5e30a24..HEAD -- src/gui/PerformView.cpp
  include/PerformView.h > fix.patch` then `git apply -R fix.patch` (both EXIT 0, `reverse-1.log`), rebuilt
  (EXIT 0, `build-red-1.log`), ctest EXIT 8 with `Actual (view->selectedScene()): 2 / Expected (1): 1` at
  `PerformViewTest.cpp(330)` (`test-red-1.log`); restored with `git apply fix.patch` (EXIT 0, `reverse-2.log`),
  rebuilt (EXIT 0, `build-green-2.log`), ctest EXIT 0 (`test-green-2.log`). Round 1
  (`new-p17-123.r1/logs/`) reached the same result on the test before the capture helper existed: `test-red-7.log`
  EXIT 8 at `PerformViewTest.cpp(313)`, `test-green-8.log` EXIT 0.
- **Deterministic.** The refusal is injected through the registry's registered handler
  (`CommandHandlerOverride`, `PerformViewTest.cpp:141-157`) — a value, not a clock. No sleep, no wall-clock
  assertion, no race: the two `QTRY_COMPARE_WITH_TIMEOUT` calls are the bounded polls of engine state that the
  neighbouring launch tests already use (the engine answers the launch on its next period), and the test stops
  playback and waits for it before it ends.
- **At the cause and complete.** The advance is gated where it was unconditional; `launchSelected`'s only
  callers (the Enter/Return rows, `PerformView.cpp:543-544`) are the changed entry point, and the other users of
  `moveSelection`/`select` (Up/Down) and the sibling `pressScene` are unchanged on purpose (see "Fix"). The header
  contract was corrected with the code.
- **No collateral damage.** No command id, schema, reversibility class, save format or model field changed
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json` and `ControlReversibilityTable*` are untouched;
  no `ControlCommands*` file is in the diff, so no sibling command set applies). No limit or check was added, so
  nothing can start rejecting a caller that legitimately exceeds one. A successful launch behaves exactly as
  before: advance to the next scene, clamped at the last one.
- **Undo.** A launch records no transaction (`ControlCommandsSessionLaunch.cpp:211`), and this fix adds none; the
  window's own undoable action (the tempo buttons, one `transport.set_tempo` step) is untouched.
- **Realtime.** GUI-thread only; nothing added to a process/render path.
- **Registration.** No new file. `include/PerformView.h`, `src/gui/PerformView.cpp` and
  `tests/src/gui/PerformViewTest.cpp` were already registered; their reasons in
  `tests/upstream-modifications.txt` now name this cluster, and the file still ends with a newline.
  `feature_check.py` passed all eight rows (`gates-1.log`), including fork-sources, all-sources-reproduce,
  no-upstream-regression, complexity and file-length.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable, the verdict is FIXED.

## Completion check

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-123
-> every item PASS, RESULT: PASS - submit, SUBMIT_EXIT=0 (submit-check-1.log). The five ASK items are
answered above.

## Other findings (not changed here)

- The control socket cannot deliver a key press: `tools/mcp-zene-control/zene_control/commands_snapshot.json`
  has 935 command ids and none injects a key, mouse or event (`window.*` offers `toggle`, `focus_panel`,
  `screenshot`, …), and `docs/specs/SPEC-lua-api-v0.md:26` excludes GUI scripting. Every key-only entry point
  therefore has to be proven in-process; a `window.key` command would make screenshots of such fixes possible,
  but adding one moves the `ControlCommandsSnapshot` canary and is out of scope for a bug fix.
- Perform mode's Enter has no button or menu entry behind it, so the key is its only entry point
  (`src/gui/PerformView.cpp:540-544`).
