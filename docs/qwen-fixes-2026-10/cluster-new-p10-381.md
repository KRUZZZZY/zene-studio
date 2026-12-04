FIXED

# cluster new-p10-381: SideBarWidget::setChromeless() called resizeEvent(nullptr)

## Verdict and evidence
REAL. `src/gui/SideBarWidget.cpp` (before the fix, line 63) called the virtual `resizeEvent(nullptr)` from `setChromeless()`.
A subclass override that reads its event gets a null pointer. An override that does not forward to the base also left the contents un-laid-out.
Production caller: `src/gui/shell/BrowserPanel.cpp:283` (`source->setChromeless(true)`); subclasses are BrowserSearchView, FileBrowser and PluginBrowser.
None of them override `resizeEvent` today, so the crash is latent, but the contract is wrong for any subclass.

## Fix
`include/SideBarWidget.h` declares a private `layoutContents()`. `src/gui/SideBarWidget.cpp`: `resizeEvent()` now only calls it, with the former body moved unchanged. `setChromeless()` calls it directly instead of the virtual handler.
Geometry is unchanged for existing callers. Nothing is on the audio thread. No control command was added. Both files were already in `tests/upstream-modifications.txt`.

## Regression test
`tests/src/gui/BrowserSearchRowsTest.cpp`, `chromelessLaysOutWithoutAResizeEvent`. It uses a `SideBarWidget` subclass whose `resizeEvent` counts null events and never forwards to the base.
It asserts no null event, and that the contents geometry is the chromeless rect (4 px inset) and, after `setChromeless(false)`, the normal margins (6, 46). Deterministic, with no timing.
It builds and fails on its behaviour assertion without the fix, because it uses only API on the branch base.

## Commands (from the logs)
- RED build (fix absent): `cmake --build build --target BrowserSearchRowsTest -j4 > logs/build-1.log` EXIT=0
- RED run: `cd build/tests && ctest -R BrowserSearchRowsTest --output-on-failure > logs/test-1.log` EXIT=8: `FAIL! chromelessLaysOutWithoutAResizeEvent  Actual (probe.nullEvents): 1  Expected (0): 0`
- GREEN: `cmake --build build --target zene BrowserSearchRowsTest LibraryMenusTest -j4 > logs/build-2.log` EXIT=0; `ctest -R "BrowserSearchRowsTest|LibraryMenusTest"` passed both. LibraryMenusTest also includes SideBarWidget.h and passed.
  (My first green ctest used `-R Browser`, which also matched 14 unbuilt tests: "Not Run". That is why test-2.log shows EXIT=8; it is not a failure of the two built tests. The clean rerun is test-4.log.)
- 4b: `git diff -- include/SideBarWidget.h src/gui/SideBarWidget.cpp > logs/fix.patch && git apply -R logs/fix.patch` EXIT=0; build (build-3.log) EXIT=0; ctest EXIT=8 (test-3.log: same FAIL, nullEvents 1 vs 0).
  `git apply logs/fix.patch` EXIT=0; build (build-4.log) EXIT=0; `ctest -R "BrowserSearchRowsTest|LibraryMenusTest"` (test-4.log) EXIT=0, 100% passed (2 of 2).
- Gates: `feature_check.py <worktree>` (logs/gates-1.log) EXIT=0, RESULT: PASS (all 8 gates PASS).

## GUI harness
`PYTHONPATH=tests QT_QPA_PLATFORM=offscreen python3 logs/drive-chromeless-browser.py build/zene logs` EXIT=0 (logs/gui-1.log).
It starts the real `zene`, checks the Browser panel is docked, detaches and re-attaches it (re-laying out the chromeless sources), and captures `window.screenshot`.
The screenshot `logs/chromeless-browser.png` (sha256 ca327768abbb72b250c6de544084c90c3d38354f0d07bbce18a12e63ef792739) shows the Browser panel with the chromeless plugin source filling it: search field, filter and body, with no title band or close button.
The driver is a scratch driver kept in the log folder, not added to the repo.

## Test matrix
Normal path: chromeless true/false geometry (covered). Failure path: override that dereferences or ignores the event (covered). Exhaustion and reconfiguration: toggle true then false (covered). Audio thread: not touched. Platform: plain Qt widgets, no new API, so Qt 5 and MSVC are unaffected.

## Self-check
- Test fails without the fix and passes with it: test-3.log (EXIT=8) against test-4.log (EXIT=0).
- Header changed: rebuilt zene, BrowserSearchRowsTest and LibraryMenusTest (the other test that includes it). Unverified: a full rebuild of every target.
- Red/green exit codes: red EXIT=8 (test-3.log, product change reverted), green EXIT=0 (test-4.log).
- Deterministic: no timers, sleeps or races. The test never shows the widget or runs the event loop. The seam is a test subclass of SideBarWidget whose resizeEvent counts null events, and the fixed size is resize(300, 400).
- Complete: the only production caller of setChromeless is src/gui/shell/BrowserPanel.cpp:283. The only other user of the old behaviour was resizeEvent itself, whose body now lives in layoutContents(). No other code calls resizeEvent(nullptr).
- No collateral damage: pure widget layout, nothing is saved or loaded, no limit or check added. Geometry for chromeless and normal mode is identical to before (asserted in the test).
- ALREADY-FIXED / FALSE-POSITIVE: not applicable, the verdict is FIXED.
- No QSKIP/QEXPECT_FAIL added. No new function over CCN 10 (complexity gate PASS). No new file.

Delegation: Haiku ran the RED build and test, the green build and test, and the 4b revert/reapply sequence with the GUI driver. I checked its results against the log files and `git diff`.

## Other findings
None.
