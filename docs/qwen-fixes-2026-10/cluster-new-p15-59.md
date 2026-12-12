FIXED

# new-p15-59: the effect picker's row menu could be deleted twice

## Verdict: REAL
`EffectSelectDialog::addOrganiserControls` (src/gui/modals/EffectSelectDialog.cpp:258, pre-fix) built `QMenu menu(this);` on the stack, parented to the dialog, and called `menu.exec()` (a nested event loop). If the dialog is destroyed inside that loop (e.g. application shutdown), Qt deletes the menu as its child and the stack frame then destroys it again. I reproduced it: the regression test, run without the fix, aborts with `double free or corruption (out)` / SIGABRT in `destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice` (logs/test-red-3.log lines 32-33, and again in logs/test-proof-red2.log lines 32-33).

## Fix
src/gui/modals/EffectSelectDialog.cpp:263-268: the menu is a heap `QMenu` (still the dialog's child), held by `QPointer<QMenu> owned`. After `exec()` it is deleted with `delete owned.data()`, which is a no-op when the dialog already took the menu with it. This mirrors the already-proven fix in src/gui/shell/ShellChrome.cpp:397-423 (`ShellHeader::contextMenuEvent`, cluster new-p15-212).

The parent is kept (not unparented, as `DeviceCard::contextMenuEvent` does at src/gui/shell/DeviceCard.cpp:379): the menu's entries run against the dialog — `pickerorganiser::fillRowMenu(&menu, ..., this, ...)` (EffectSelectDialog.cpp:266) passes the dialog as `parent` to `organise()`/`moveToFolder()` (EffectPickerOrganiser.cpp:157-167), which pass it to `runCommand(parent, ...)` and `QInputDialog::getItem(parent, ...)` (EffectPickerOrganiser.cpp:52,65). An unparented menu would leave those dialogs parentless and lose the dialog's modality/placement. Keeping the child relationship preserves that behaviour while the heap+QPointer removes the double-destroy.

Sibling check: the same stack-`QMenu(this)`+`exec()` shape exists elsewhere (e.g. src/gui/noteeditor/NoteEditorToolbar.cpp:258-260, src/gui/BrowserSearchView.cpp:311-314) — they are the same defect class but out of scope for this unit; only the flagged site (EffectSelectDialog.cpp:258) is fixed here. `DeviceCard::contextMenuEvent` is already safe (`menu.setParent(nullptr)`, DeviceCard.cpp:379), and `ShellHeader::contextMenuEvent` already uses the heap+QPointer pattern (ShellChrome.cpp:397).

No audio-thread code, no control command, no saved data touched. No collateral behaviour change: same menu, same entries, same order, same parent.

## Regression test
tests/src/gui/EffectPickerOrganiserTest.cpp: `destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice`. It opens a real `EffectSelectDialog`, emits the plugin list's `customContextMenuRequested` for its first row, and a zero-delay timer (it runs inside the menu's nested loop, no wall-clock dependence) deletes the dialog and then closes the popup if it still exists. It uses only code that exists on the base (no new helper), so the red run builds and fails on behaviour.

Enabler (tests/CMakeLists.txt): the dialog lists effects from the plug-in scan, so the test now depends on the `amplifier` module (`add_dependencies(... amplifier)`, guarded by `TARGET`, the pattern `DeviceToolsChainTest` uses at tests/CMakeLists.txt:3534-3536). Without it the scan finds 0 effects, the list is empty, the row menu never opens, and the test fails for the wrong reason (logs/test-red-2.log line 32) — seen this session before adding the dependency. No skip was added.

Test matrix: normal path (the existing organiser tests in the same file plus `EffectSelectDialogFilterTest` still pass — logs/test-family2.log EXIT=0); failure path (dialog destroyed during exec: this test, red below); exhaustion and reconfiguration: not applicable; audio thread: not involved (GUI thread only); platform: only `QPointer`, present in Qt 5 and Qt 6.

## Commands (copied from logs; L = /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-59.r1/logs)
- Green: `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-green-1.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --output-on-failure > $L/test-green-1.log` EXIT=0 (1/1 passed).
- Interaction capture (GUI harness): `cd build/tests && ZENE_EFFECT_MENU_SHOT=$L/shots QT_QPA_PLATFORM=offscreen ./EffectPickerOrganiserTest destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice > $L/shot-run.log` EXIT=0. `$L/shots/effect-menu-open.png` (sha256 7a5b079e4fd860209eb4cd08068bfd5375f9047c87163c5034b45115566e3b66) shows the real effect dialog (Amplifier row, description pane) with its open row menu (Add to Favourites / Hide / Move to Folder...), taken while the menu's loop runs, just before the dialog is deleted; I opened the PNG and checked this. `$L/shots/effect-menu-states.txt` records: "menu open, dialog alive", "dialog destroyed inside menu exec; menu alive after delete: no", "exec returned, no double free". The menu goes with the dialog (it is the dialog's child) and exec returns cleanly. With `ZENE_EFFECT_MENU_SHOT` unset the test writes nothing and asserts exactly what it did before.
- Red proof (procedure 4b): `git diff -- src/gui/modals/EffectSelectDialog.cpp > $L/fix.patch && git apply -R $L/fix.patch` EXIT=0; `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-proof-red.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --timeout 180 --output-on-failure > $L/test-proof-red2.log` EXIT=8 (aborts: `double free or corruption (out)`, SIGABRT, in the regression test; the crash handler then hangs and ctest reports Timeout at 180 s).
- Green again: `git apply $L/fix.patch` EXIT=0; `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-proof-green.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --output-on-failure > $L/test-proof-green.log` EXIT=0 (1/1 passed).
- Family: `cmake --build build --target EffectSelectDialogFilterTest -j4 > $L/build-family.log` EXIT=0; `cd build/tests && ctest -R 'EffectPickerOrganiser|EffectSelectDialogFilter' --output-on-failure > $L/test-family2.log` EXIT=0 (2/2 passed). (The first family run, $L/test-family.log EXIT=8, was only the filter test binary not yet built — "Could not find executable" — not a code failure.)
- Product build: `cmake --build build --target zene -j4 > $L/build-zene.log` EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates.log` EXIT=0, RESULT: PASS (all 8 rows PASS). Unpiped exit code recorded in the shell line above the table in $L/gates.log's run (EXIT=0 echoed by the harness).

Limitation: the drive is in-process (QtTest emitting `customContextMenuRequested` under the offscreen platform), not the control socket, which has no way to open this row menu and may not get a command for a bug fix. The capture is of the menu while open, taken before the dialog is destroyed; after destruction nothing is left to draw, so that state is recorded as text. Concurrency was reasoned from the Qt design (single GUI thread, QPointer cleared on destruction); no TSan locally.

## Verification re-run (second session, fresh binaries)

The branch arrived already fixed and committed (`d5dbe55beb`); this session re-verified it end to end rather than trusting the prior report:

- Green with the fix: `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-verify-green.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --output-on-failure > $L/test-verify-green.log` EXIT=0 (1/1 passed, 33.25 s).
- Red without the fix (procedure 4b replay): `git diff HEAD~1 HEAD -- src/gui/modals/EffectSelectDialog.cpp > $L/fix-verify.patch` EXIT=0; `git apply -R $L/fix-verify.patch` EXIT=0; `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-verify-red.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --timeout 180 --output-on-failure > $L/test-verify-red.log` EXIT=8 — `double free or corruption (out)`, SIGABRT in `destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice` (logs/test-verify-red.log), then `git apply $L/fix-verify.patch` EXIT=0 and the family run passes again. (An initial `git diff -- <file>` produced an empty patch because the fix is already committed, so `git apply -R` failed with EXIT=128 "No valid patches in input"; the HEAD~1..HEAD diff above is the correct equivalent.)
- Family: `cmake --build build --target EffectPickerOrganiserTest EffectSelectDialogFilterTest -j4 > $L/build-verify-family.log` EXIT=0; `cd build/tests && ctest -R 'EffectPickerOrganiser|EffectSelectDialogFilter' --output-on-failure > $L/test-verify-family.log` EXIT=0 (2/2 passed).
- Product build: `cmake --build build --target zene -j4 > $L/build-verify-zene.log` EXIT=0.
- Screenshot re-capture: `cd build/tests && ZENE_EFFECT_MENU_SHOT=$L/shots-verify QT_QPA_PLATFORM=offscreen ./EffectPickerOrganiserTest destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice > $L/shot-verify-run.log` EXIT=0; sha256 `7a5b079e4fd860209eb4cd08068bfd5375f9047c87163c5034b45115566e3b66` (identical to the committed capture) and `effect-menu-states.txt` records "menu open, dialog alive" / "dialog destroyed inside menu exec; menu alive after delete: no" / "exec returned, no double free". I opened the PNG this session: real effect dialog (Amplifier row, description pane) with the open row menu (Add to Favourites / Hide / Move to Folder...).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-verify.log` EXIT=0, RESULT: PASS (all 8 rows PASS, 4 changed files).
- Working tree clean after the apply (`git status --porcelain` empty, EXIT=0).

## Self-check
- Regression test fails without the fix and passes with it: yes, EXIT=8 (double-free abort) then EXIT=0, above.
- Deterministic: the only seam is the event loop's own order: `QTimer::singleShot(0)` queued before the signal runs inside `QMenu::exec`'s nested loop (the popup is already shown by then); no sleeps or timings.
- Fix complete: callers/siblings are listed under "Fix" (DeviceCard and ShellHeader already safe; other stack-menu sites noted but out of scope).
- No collateral damage: no saved data, limits or commands involved; the menu is still the dialog's child, so its entries' dialogs keep their parent and the menu's contents and order are unchanged.
- ALREADY-FIXED/FALSE-POSITIVE: not applicable (REAL).
- No skips (QSKIP/QEXPECT_FAIL) added: none in the test.
- New function CCN: no new function; the menu lambda gained no branch. Gate `complexity` PASS.
- Registration: no new file; the three changed files were already registered; gate PASS.
- Headers changed: none.

## Verification re-run 3 (third session, fresh binaries)

The branch remains at `41698e21a4` (fix `d5dbe55beb`); this session re-verified it end to end again:
- Green with the fix (rebuilt `zene` + both tests): `cmake --build build --target zene EffectPickerOrganiserTest EffectSelectDialogFilterTest -j4 > $L/build-verify3.log` EXIT=0; `cd build/tests && ctest -R 'EffectPickerOrganiserTest' --output-on-failure > $L/test-verify3-green.log` EXIT=0 (1/1).
- Red without the fix (procedure 4b replay): `git diff d5dbe55beb^ d5dbe55beb -- src/gui/modals/EffectSelectDialog.cpp > $L/fix-verify3.patch && git apply -R $L/fix-verify3.patch` EXIT=0; `cmake --build build --target EffectPickerOrganiserTest -j4 > $L/build-verify3-red.log` EXIT=0; `cd build/tests && ctest -R '^EffectPickerOrganiserTest$' --timeout 180 --output-on-failure > $L/test-verify3-red.log` EXIT=8 — `double free or corruption (out)`, SIGABRT in `destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice`. Restored with `git apply $L/fix-verify3.patch` EXIT=0, rebuilt EXIT=0, re-ran green EXIT=0 (`$L/test-verify3-green2.log`, 1/1); family `ctest -R 'EffectPickerOrganiser|EffectSelectDialogFilter'` EXIT=0 (2/2, `$L/test-verify3-family.log`).
- Screenshot re-capture: `cd build/tests && ZENE_EFFECT_MENU_SHOT=$L/shots-verify3 QT_QPA_PLATFORM=offscreen ./EffectPickerOrganiserTest destroyingTheDialogWhileItsRowMenuIsOpenDoesNotDeleteTheMenuTwice > $L/shot-verify3-run.log` EXIT=0; sha256 `7a5b079e4fd860209eb4cd08068bfd5375f9047c87163c5034b45115566e3b66` (identical to commits `d5dbe55beb`/`41698e21a4`); `effect-menu-states.txt`: "menu open, dialog alive" / "dialog destroyed inside menu exec; menu alive after delete: no" / "exec returned, no double free". I opened the PNG this session: real effect dialog (Amplifier row selected, description pane) with its open row menu (Add to Favourites / Hide / Move to Folder...) captured inside the menu's nested loop, before `delete dialog`.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-verify3.log` EXIT=0, RESULT: PASS (all 8 rows PASS).
- Working tree clean after restore (`git status --porcelain` empty).

## Other findings
The same stack-`QMenu(this)` + `exec()` pattern (a dialog/widget destroyed during the menu's nested loop double-deletes the stack menu) also exists at src/gui/noteeditor/NoteEditorToolbar.cpp:258-260 and src/gui/BrowserSearchView.cpp:311-314 (and more `QMenu menu(this)` sites were found by search). Not fixed here — out of scope for cluster new-p15-59 — but each is the same one-line-class hazard and a candidate for its own ticket.
