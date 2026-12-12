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

## Commands (round 2; copied from logs; L = /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-212.r2/logs)
Round 1's screenshot (control-shell.py) did not show the menu and is withdrawn. The regression test now also writes, when `ZENE_HEADER_MENU_SHOT=<dir>` is set, a PNG of the header with its open context menu and a states file; with the variable unset it writes nothing and asserts exactly what it did before.
- Green: `cmake --build build --target ShellHomesTest -j4 > $L/build-green.log` EXIT=0; `cd build/tests && ctest -R ShellHomes --output-on-failure > $L/test-green.log` EXIT=0 (1/1 passed).
- Interaction capture: `cd build/tests && ZENE_HEADER_MENU_SHOT=$L/shots QT_QPA_PLATFORM=offscreen ./ShellHomesTest destroyingTheHeaderWhileItsMenuIsOpenDoesNotDeleteTheMenuTwice > $L/shot-run.log` EXIT=0. `shots/header-menu-open.png` (sha256 7aa63f5adaa0f4c4d7dc0182e16bab3ed699213eaca49691a54c2bff586a161a) shows the real header and its open context menu (Play, Stop, Record, Project tools checked; Add Command Button...), taken while the menu's loop runs, just before the header is deleted. `shots/header-menu-states.txt` records the sequence: "menu open, header alive", "header destroyed inside menu exec; menu alive after delete: no", "exec returned, no double free". The menu goes with the header (it is the header's child) and exec returns cleanly.
- Red: product change reverted (`git diff 3f0657056d -- src/gui/shell/ShellChrome.cpp > $L/fix.patch`; `git apply -R $L/fix.patch` EXIT=0); `cmake --build build --target ShellHomesTest -j4 > $L/build-red.log` EXIT=0; `cd build/tests && ctest -R ShellHomesTest --timeout 120 --output-on-failure > $L/test-red.log` EXIT=8 (Subprocess aborted: `free(): invalid size`, SIGABRT, in that test).
- Green again: `git apply $L/fix.patch` EXIT=0; `cmake --build build --target ShellHomesTest -j4 > $L/build-green2.log` EXIT=0; `ctest -R ShellHomes --output-on-failure > $L/test-green2.log` EXIT=0 (1/1 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates.log` EXIT=0, RESULT: PASS (all 8 rows PASS).

Limitation: the drive is in-process (QTest sending a QContextMenuEvent under the offscreen platform), not the control socket, which has no way to open the header menu and may not get a command for a bug fix. The capture is of the menu while open, taken before the header is destroyed; after destruction nothing is left to draw, so that state is recorded as text. The zene binary was not rebuilt this round (no product change since round 1, where its build and control-shell run were EXIT=0). Concurrency was reasoned from the Qt design (single GUI thread, QPointer cleared on destruction); no TSan locally.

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
Delegation (round 2): Haiku ran the green build/test, the screenshot capture run, the revert/red/reapply/green cycle; I checked the PNG visually, the states file and the exit codes in the logs.
