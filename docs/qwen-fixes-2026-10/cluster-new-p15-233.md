FIXED

# new-p15-233: A strip can parent a stack menu to itself while the menu runs a nested event loop

## Verdict: REAL
`VcaStripView::contextMenuEvent` (src/gui/VcaStripView.cpp:159) runs `QMenu::exec()`, a nested event loop. The strip is destroyed during that loop on two paths: its own retirement (`connect(group->vcaModel(), &QObject::destroyed, this, [this] { hide(); deleteLater(); })`, src/gui/VcaStripView.cpp:96-99, fired when `Mixer::deleteVcaGroup` deletes the group — the `vca.remove` path, src/core/Mixer.cpp:1335) and MixerView's synchronous strip rebuild (`delete item->widget()` in `refreshVcaStrips()`, src/gui/MixerView.cpp:622, polled by the 500 ms sync timer). The original finding was a stack `QMenu menu(this)` parented to the strip: QObject parent cleanup destroyed the stack menu during `exec()` and the stack frame destroyed it again. A heap menu parented to the strip avoids the double-destroy crash, but still lets the strip's child cleanup delete the menu while `QMenu::exec()` is running. The fix makes the menu's lifetime independent of the strip and closes it explicitly on the strip's destruction.

## Fix
src/gui/VcaStripView.cpp (`contextMenuEvent`): the menu is now a parentless heap `QMenu`, held by `QPointer<QMenu> owned`. `connect(this, &QObject::destroyed, owned.data(), &QMenu::close)` closes the popup when the strip goes away (both direct `delete` and the deferred `deleteLater` path), so `exec()` unwinds without the menu being deleted mid-exec. The menu is deleted after `exec()` returns only if still alive (`delete owned.data()` is a no-op when `QPointer` is null). The menu's actions still connect with `this` as receiver in `fillMenu()` (src/gui/VcaStripView.cpp:128, 139), so Qt auto-disconnects them when the strip is destroyed; no stale action can fire. No header change, no new command, no audio-thread code, no saved data touched.

## Regression tests
tests/src/gui/VcaStripViewTest.cpp, two deterministic tests sharing `driveStripMenuDeletion()`:
- `deletingTheStripWhileItsContextMenuIsOpenClosesTheMenu` — a `QTimer::singleShot(0)` callback runs inside `exec()`'s nested loop and deletes the strip synchronously (MixerView's `delete item->widget()` path). It asserts the strip is gone, the parentless menu is still alive but closed (`!popup.isNull() && !popup->isVisible()`), no popup is active inside the loop, and after `sendEvent` returns the menu is deleted (`popup.isNull()`) and no popup is active.
- `removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice` — the callback calls `vca.remove` and flushes the `deleteLater()` posted by the model's `destroyed` connection with `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` inside the same nested loop. It asserts the same post-deletion state: strip gone, menu alive and closed inside the loop, menu deleted after `exec()` returns, no popup active, group list empty.
Neither test calls `popup->close()` itself; the sidecar text file is no longer used. Both tests failed on the previous heap-child implementation (`out.menuAliveAndClosedInLoop` false) and pass with the parentless menu + `destroyed` close.

Test matrix: normal path (`theContextMenuEventOpensTheSameMenu` and the rest of VcaStripViewTest still pass); failure paths (direct deletion and deferred `vca.remove` retirement during `exec()`); exhaustion/reconfiguration: not applicable; audio thread: not involved (GUI thread only); platform: `QPointer`, `QObject::destroyed`, Qt 5/6 `QMenu::close` and `QScreen::grabWindow` are available on supported Qt versions.

## Commands and EXIT codes (r3 logs: L=/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-233.r3/logs)
- GREEN verification run (current branch):
  - `cmake --build build --target VcaStripViewTest VcaStripLifetimeTest -j4 > L/01-build-green.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R VcaStrip --output-on-failure --timeout 300 > L/02-test-green.log 2>&1` EXIT=0 (2/2 passed)
- 4b proof against the product diff only (`git diff 45b2692a57 34c24a9a58 -- src/gui/VcaStripView.cpp > L/fix.patch`):
  - `git diff 45b2692a57 34c24a9a58 -- src/gui/VcaStripView.cpp > L/fix.patch` EXIT=0
  - `git apply -R L/fix.patch` EXIT=0
  - `cmake --build build --target VcaStripViewTest -j4 > L/04-build-red-4b.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R VcaStripViewTest --output-on-failure --timeout 300 > L/05-test-red-4b.log 2>&1` EXIT=8 (`deletingTheStripWhileItsContextMenuIsOpenClosesTheMenu` and `removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice` both FAIL on `out.menuAliveAndClosedInLoop`)
  - `git apply L/fix.patch` EXIT=0
  - `cmake --build build --target VcaStripViewTest VcaStripLifetimeTest -j4 > L/06-build-green-4b.log 2>&1` EXIT=0
  - `cd build/tests && ctest -R VcaStrip --output-on-failure --timeout 300 > L/07-test-green-4b.log 2>&1` EXIT=0 (2/2 passed)
- Application target: `cmake --build build --target zene -j4 > L/09-build-zene.log 2>&1` EXIT=0
- GUI proof drive: `cd build/tests && STRIP_MENU_PROOF_DIR=L/shots-r3 ./VcaStripViewTest deletingTheStripWhileItsContextMenuIsOpenClosesTheMenu removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice > L/03-shot-run.log 2>&1` EXIT=0. Screenshots are whole-screen `QScreen::grabWindow(0)` frames taken inside the menu's nested event loop:
  - pre-deletion `L/shots-r3/strip-menu-remove-1-open.png` (sha256 09ba92c51f5283d37495139636a013117fed21be66a51d3798667ade9168b17d): host with the VCA strip and the open Links / Put Inside context menu.
  - post-deletion `L/shots-r3/strip-menu-remove-2-closed.png` (sha256 1441882c4a2ec51233b4a9ea4da9f82366e0e0c0c5a5f03eb8a2c7a63a7d02a3): host now empty (strip gone) and no popup visible, while still inside the menu event loop.
  - Direct-deletion pair in the same directory: `strip-menu-direct-1-open.png` (sha256 4430263d3cd2a3a13b2d6600af845bc6c0787166a37fb8af8312d6f236d2134f) and `strip-menu-direct-2-closed.png` (sha256 fde72c4b8f7b4502143abb2db2f7ac4e679e61bf41d1537dc6b699d21a594e8a).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/08-gates.log 2>&1` EXIT=0, RESULT: PASS (all 8 rows PASS).

Limitation: the drive is in-process under the offscreen platform (QTest sending a `QContextMenuEvent`), because the control socket cannot open the strip's context menu and a bug fix adds no command. Concurrency was reasoned from Qt's single GUI thread and `QPointer`/signal semantics; local TSan is not available on this box.

## Self-check
- Regression tests FAIL with the product change reverted and PASS with it: yes. Reverted (`git apply -R L/fix.patch`): `ctest -R VcaStripViewTest` EXIT=8 (`L/05-test-red-4b.log`, both tests fail on `out.menuAliveAndClosedInLoop`). Restored: `ctest -R VcaStrip` EXIT=0, 2/2 passed (`L/07-test-green-4b.log`).
- Deterministic: no sleeps or wall-clock timing. A `QTimer::singleShot(0)` queued before `sendEvent` runs inside `exec()`'s nested loop; the deferred path explicitly flushes the posted `deleteLater()` with `QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete)` inside that same callback. The test asserts menu state inside the nested loop and after `exec()` returns.
- Fix is at the cause and complete: the menu is parentless, QPointer-held, closed via the strip's `QObject::destroyed` signal for both direct deletion and `vca.remove`'s `deleteLater()`, and deleted after `exec()` only if still alive; the strip's only `exec()` is fixed. Siblings audited (below) with a conscious scope decision; action connections remain safe because they use `this` as receiver and auto-disconnect on strip destruction.
- No collateral damage: no saved data, limits, commands or public headers involved; menu contents, ordering and action receivers are unchanged; `VcaStripLifetimeTest` and the rest of `VcaStripViewTest` pass.
- Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE: the pre-fix code at src/gui/VcaStripView.cpp:160 had the stack child menu; the previous heap-child version still deleted the menu during `exec()`, as the RED run in `L/05-test-red-4b.log` shows (the reverted parentless patch restores the heap-child form from commit 45b2692a57).
- No skips (`QSKIP`/`QEXPECT_FAIL`) added. No new functions exceed the complexity gate: `feature_check.py` complexity PASS. Registration gate PASS (no new files); no header changed. No new control commands; no audio-thread code; no undo changes.
- Rework checkpoint: the menu is parentless (`new QMenu()`), held by `QPointer<QMenu>`, closed from the strip's `QObject::destroyed` path so `exec()` unwinds, action connections stay receiver-bound to `this`, and the menu is deleted after `exec()` only if still alive; both tests assert the popup is closed (not visible, no active popup) inside the loop and deleted/null after `exec()` without any text sidecar; the post-deletion screenshot (`strip-menu-remove-2-closed.png`) is captured in-loop after strip deletion/event processing and shows the empty host with the popup gone.

## Other findings
- src/gui/MixerChannelView.cpp:508 heap `CaptionMenu(..., this)` with `delete contextMenu` after `exec()`: raw pointer would dangle if the channel view were deleted during exec (same family, lower exposure; no model-destroyed self-retirement). Worth the same parentless + close + QPointer treatment in its own job.
- src/gui/ArrangerRulerLanes.cpp:518 `QMenu menu(this)` + `exec()`: same stack-parented shape, but no known self-deletion path for the lanes widget today.
