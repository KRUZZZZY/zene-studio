FIXED

# new-p15-212: header context menu could be deleted twice

## Verdict: REAL
`ShellHeader::contextMenuEvent` (src/gui/shell/ShellChrome.cpp:390) built `QMenu menu(this);` on the stack, parented to the header, and called `menu.exec()` (a nested event loop). If the header is destroyed inside that loop, `QObject::deleteChildren` deletes the stack menu and the stack frame then destroys it again. I reproduced it: the regression test, run without the fix, aborts in `ShellHeader::~ShellHeader` -> `QObject::deleteChildren` -> `QMenu::exec` with `free(): invalid size` / SIGABRT (logs/test-red.log lines 97-98).

## Fix
src/gui/shell/ShellChrome.cpp (`contextMenuEvent`): the menu is a heap `QMenu` (still the header's child), held by `QPointer<QMenu> owned`. After `exec()` it is deleted with `delete owned.data()`, which is a no-op when the header already took the menu with it. `QMenu::exec` itself guards against the menu being deleted while it runs.

I did not just unparent the menu: `addCommandAction` (src/gui/CommandRun.cpp:51-55, `hostOf`) walks up past QMenus to the header to parent the "Add Command Button" form, so an unparented menu would have left that form parentless. Keeping the parent keeps that behaviour.

Sibling check: `DeviceCard::contextMenuEvent` (src/gui/shell/DeviceCard.cpp:375-379) already avoids the same hazard with `menu.setParent(nullptr)`. `ShellChrome.cpp` has no other stack `QMenu` with `exec()`; the tools menu (ShellChrome.cpp:248) is a heap menu owned by the tools button.

No audio-thread code, no control command, no saved data touched.

## Regression test
tests/src/gui/ShellHomesTest.cpp: `destroyingTheHeaderWhileItsMenuIsOpenDoesNotDeleteTheMenuTwice`. It makes a standalone `ShellHeader`, sends it a `QContextMenuEvent`, and a zero-delay timer (it runs inside the menu's nested loop, no wall-clock dependence) deletes the header and then closes the popup if it still exists. It uses only code that exists on the base (no new helper), so the red run builds and fails on behaviour.

Test matrix: normal path (the existing header tests in the same file still pass); failure path (header destroyed during exec: this test); exhaustion and reconfiguration: not applicable; audio thread: not involved; platform: only QPointer, which is in Qt 5 and Qt 6.

## Commands (copied from logs; L = /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-212.r1/logs)
- Red (fix reverted via `git diff -- src/gui/shell/ShellChrome.cpp > $L/fix.patch && git apply -R $L/fix.patch`, EXIT=0): `cmake --build build --target ShellHomesTest -j4 > $L/build-red.log` EXIT=0; `cd build/tests && ctest -R ShellHomesTest --timeout 120 --output-on-failure > $L/test-red.log` EXIT=8 (Subprocess aborted, double free).
- Fix reapplied `git apply $L/fix.patch` EXIT=0; `cmake --build build --target ShellHomesTest -j4 > $L/build-green2.log` EXIT=0; `ctest -R ShellHomes --output-on-failure > $L/test-green2.log` EXIT=0 (1/1 passed). The first green run before the revert (build-green.log / test-green.log) was also EXIT=0 / EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates.log` EXIT=0, RESULT: PASS (all 8 rows PASS).
- GUI harness: `cmake --build build --target zene -j4 > $L/build-zene.log` EXIT=0; `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene $L/shots > $L/harness-shell.log` EXIT=0 (PASS, every check held). Screenshot `shots/shell-arrange.png` sha256 110edbb8d2a50967f9389a8e6ae087c5d457191f9f3519212014ef7babe4f214 shows the shell header with the fixed zene.

Limitation (unverified by harness): the control socket has no way to open the header's context menu and I may not add a command for it, so the screenshot shows the shell and header only, not the open menu. The interaction itself is driven in-process by the QTest above. Concurrency was reasoned from the Qt design (single GUI thread, QPointer cleared on destruction); no TSan locally.

## Self-check
- Regression test fails without the fix and passes with it: yes, EXIT=8 (abort) then EXIT=0, above.
- Deterministic: the only seam is the event loop's own order: `QTimer::singleShot(0)` queued before `sendEvent` runs inside `QMenu::exec`'s nested loop (the popup is already shown by then); no sleeps or timings.
- Fix complete: callers/siblings are listed under "Fix" (DeviceCard already safe; no other stack menu with exec in ShellChrome.cpp).
- No collateral damage: no saved data, limits or commands involved; the menu is still the header's child, so its entries' forms keep their parent and the menu's contents and order are unchanged.
- ALREADY-FIXED/FALSE-POSITIVE: not applicable (REAL).
- No skips (QSKIP/QEXPECT_FAIL) added: none in the test.
- New function CCN: no new function; `contextMenuEvent` gained no branch. Gate `complexity` PASS.
- Registration: no new file; both changed files were already registered; gate PASS.
- Headers changed: none.

## Other findings
None.

Delegation: Haiku ran the red build and test (first run hung on the abort until I stopped it), the revert/reapply red-green cycle, and the zene build plus control-shell harness. I verified the diff and exit codes in the logs.
