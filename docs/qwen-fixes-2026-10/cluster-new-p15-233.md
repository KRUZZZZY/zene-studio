FIXED

# new-p15-233: A strip can parent a stack menu to itself while the menu runs a nested event loop

## Verdict: REAL
`VcaStripView::contextMenuEvent` (src/gui/VcaStripView.cpp:160-163, before the fix) built `QMenu menu(this);` on the stack, parented to the strip, and called `menu.exec()` — a nested event loop. The strip is destroyed while that loop runs on two paths: its own retirement (`connect(group->vcaModel(), &QObject::destroyed, this, … deleteLater())` at src/gui/VcaStripView.cpp:95-98, fired when `Mixer::deleteVcaGroup` deletes the group — the `vca.remove` path), and MixerView's synchronous strip rebuild (`delete item->widget()` in `refreshVcaStrips()`, src/gui/MixerView.cpp, polled by the 500 ms sync timer). Either way `QObject::deleteChildren` destroys the stack menu and the frame destroys it a second time. Reproduced: the regression test below SEGFAULTs without the fix (logs/test-red-final.log, ctest EXIT=8, `662 - VcaStripViewTest (SEGFAULT)`).

This is the same proven defect already fixed for the shell header in cluster new-p15-212 (src/gui/shell/ShellChrome.cpp:397: heap `QMenu` held by `QPointer<QMenu>`, `delete owned.data()` after `exec()`), with its own regression test (tests/src/gui/ShellHomesTest.cpp:479). The scout's suggested parentless-menu + close-on-destroy shape was not used: keeping the menu the strip's child preserves the existing action connections (fillMenu connects with `this` as receiver, src/gui/VcaStripView.cpp:127/:138 — those auto-disconnect on strip destruction, and no action can fire once the menu is gone with the strip). `QMenu::exec` guards against its own deletion while running, which is exactly the new-p15-212 precedent.

Sibling check (no change, by scope):
- src/gui/MixerChannelView.cpp:508 heap `CaptionMenu(..., this)` with `delete contextMenu` at :562 has the same raw-pointer-after-exec shape if the channel view is deleted during exec; its stack submenus (`QMenu{tr("Color"), this}` :535, `QMenu{tr("VCA group"), this}` :543) are children of the view but are not exec'd themselves (they are submenu children of `contextMenu` by the time exec runs). Audited, not changed: MixerChannelView has no deleteLater-on-model-destroyed retirement like VcaStripView, and the finding's fix is the strip's menu. Listed as an other finding.
- src/gui/ArrangerRulerLanes.cpp:518 `QMenu menu(this)` + exec (:547): same shape, but no known self-deletion path for the lanes widget. Audited, not changed (conscious scope decision).

## Fix
src/gui/VcaStripView.cpp (`contextMenuEvent`): the menu is now a heap `QMenu` (still the strip's child), held by `QPointer<QMenu> owned`. After `exec()` it is deleted with `delete owned.data()`, which is a no-op when the strip (and so the menu) went away while the menu ran. 8 lines net in one function; no header change, no new command, no audio-thread code, no saved data touched.

## Regression test
tests/src/gui/VcaStripViewTest.cpp: `removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice` (beside `theContextMenuEventOpensTheSameMenu` :479). It heap-allocates the strip under a `QPointer`, queues a `QTimer::singleShot(0)` callback before `sendEvent` (the deterministic pattern of VcaStripLifetimeTest.cpp:237 and ShellHomesTest.cpp:486) that, inside the menu's nested loop, invokes `vca.remove` and deletes the strip synchronously (MixerView's `refreshVcaStrips` path), then closes the popup if it survived. Without the fix the process SEGFAULTs; with it `exec()` returns, `sendEvent` returns normally, the `QPointer` strip is null, no popup is up, and the group list is empty. No sleeps, no wall-clock timing.

Test matrix: normal path (`theContextMenuEventOpensTheSameMenu` and the rest of VcaStripViewTest still pass); failure path (strip deleted during exec: this test); exhaustion/reconfiguration: not applicable; audio thread: not involved (GUI thread only); platform: `QPointer` exists in Qt 5 and Qt 6.

## Commands (copied from logs; L = /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-233.r1/logs)
- RED (initial, deleteLater-only variant — passed, test corrected to the synchronous-delete path): `ctest -R VcaStripViewTest` EXIT=0, then corrected to mirror MixerView's synchronous `delete`.
- RED: `cmake --build build --target VcaStripViewTest -j4 > L/build-red5.log` EXIT=0; `ctest -R VcaStripViewTest --timeout 120 > L/test-red5.log` EXIT=8 (SEGFAULT; `662 - VcaStripViewTest (SEGFAULT)`).
- GREEN: `cmake --build build --target VcaStripViewTest -j4 > L/build-green.log` EXIT=0; `ctest -R VcaStripViewTest --timeout 120 > L/test-green.log` EXIT=0.
- Interaction capture (GUI entry point driven): `STRIP_MENU_PROOF_DIR=L/shots QT_QPA_PLATFORM=offscreen ./VcaStripViewTest removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice > L/shot-run.log` EXIT=0. `shots/strip-menu-open.png` (sha256 f5aa2995e01dde35cc7cd5efb3a1d85b4d14ce506d5114e8bb3d33e2e28bd61f) shows the real VCA strip ("Doomed", mute/solo, fader) with its open context menu (Links ▸, Put Inside ▸), taken inside the menu's loop just before the strip is deleted; `shots/strip-menu-states.txt` records: "strip destroyed inside menu exec; menu alive after delete: no" / "exec returned, no double free".
- 4b proof: `git diff -- src/gui/VcaStripView.cpp > L/fix.patch && git apply -R L/fix.patch` EXIT=0; rebuild EXIT=0; `ctest -R VcaStripViewTest > L/test-red-final.log` EXIT=8 (SEGFAULT). Then `git apply L/fix.patch` EXIT=0; rebuild (VcaStripViewTest + VcaStripLifetimeTest) EXIT=0; `ctest -R VcaStrip > L/test-green-final.log` EXIT=0 (2/2 passed).
- `cmake --build build --target zene -j4 > L/build-zene.log` EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates.log` EXIT=0, RESULT: PASS (all 8 rows PASS).

Limitation: the drive is in-process (QTest sending a `QContextMenuEvent` under the offscreen platform), not the control socket, which has no way to open the strip's menu and may not get a command for a bug fix. The capture is of the menu while open, taken before the strip is deleted; after destruction nothing is left to draw, so that state is recorded as text. Concurrency was reasoned from the Qt design (single GUI thread, QPointer cleared on destruction); no TSan locally.

## Self-check
- Regression test fails without the fix and passes with it: yes, EXIT=8 (SEGFAULT) then EXIT=0 (4b cycle in logs/test-red-final.log and logs/test-green-final.log).
- Deterministic: the only seam is the event loop's own order — `QTimer::singleShot(0)` queued before `sendEvent` runs inside `QMenu::exec`'s nested loop (the popup is already shown by then); no sleeps or timings.
- Fix complete: the strip's only `exec()` is fixed; siblings audited above (MixerChannelView, ArrangerRulerLanes) with a conscious scope decision. The direct-delete path (MixerView) and the deleteLater path (model destroyed) are both covered because the menu's lifetime no longer depends on the stack frame under it.
- No collateral damage: no saved data, limits or commands involved; the menu is still the strip's child, so its contents, order and action receivers are unchanged.
- No skips (QSKIP/QEXPECT_FAIL) added: none in the test.
- New function CCN: no new function; `contextMenuEvent` gained no branch. Gate `complexity` PASS.
- Registration: no new file; both changed files were already registered; gate PASS.
- Headers changed: none.

## Other findings
- src/gui/MixerChannelView.cpp:508/:562: heap `CaptionMenu` parented to `this`, `delete contextMenu` after `exec()` — the raw pointer would dangle if the channel view were destroyed during exec (same family, lower exposure: no model-destroyed self-retirement). Worth the same QPointer treatment in its own job.
- src/gui/ArrangerRulerLanes.cpp:518: `QMenu menu(this)` + `exec`, same stack shape; no known self-deletion path today.

## Round 2 re-verification (fresh RED/GREEN cycle, r2 logs)

The round-1 harvest was rejected for the report not being re-proven in the new run's log folder. The fix (`815bf8854b`) was re-proven end-to-end in logs r2 (`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-233.r2/logs`):

- `git diff be86a89e2f..HEAD -- src/gui/VcaStripView.cpp > L/fix.patch; git apply -R L/fix.patch` EXIT=0.
- RED: `cmake --build build --target VcaStripViewTest -j4 > L/build-red.log` EXIT=0; `ctest -R VcaStripViewTest --output-on-failure --timeout 300 > L/test-red.log` EXIT=8 (`662 - VcaStripViewTest (SEGFAULT)`).
- GREEN: `git apply L/fix.patch` EXIT=0; `cmake --build build --target VcaStripViewTest VcaStripLifetimeTest -j4 > L/build-green.log` EXIT=0; `ctest -R VcaStrip --output-on-failure --timeout 300 > L/test-green.log` EXIT=0 (2/2 passed).
- Screenshot recaptured: `STRIP_MENU_PROOF_DIR=L/shots QT_QPA_PLATFORM=offscreen ./VcaStripViewTest removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice > L/shot-run.log` EXIT=0; `shots/strip-menu-open.png` sha256 f5aa2995e01dde35cc7cd5efb3a1d85b4d14ce506d5114e8bb3d33e2e28bd61f (identical to round 1); states note: menu dead after delete, exec returned.
- `cmake --build build --target zene -j4 > L/build-zene.log` EXIT=0.
- Gates: `feature_check.py` EXIT=0, RESULT: PASS (all 8 rows PASS, `L/gates.log`).
- `submit_check.py` re-run after this addendum commit (see `L/verify-submit.log` in r1; r2 run recorded below in the commit session).
