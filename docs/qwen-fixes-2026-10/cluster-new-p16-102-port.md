FIXED

Cluster new-p16-102-port: Port: Large autosave intervals overflow during conversion to milliseconds

## Verdict evidence

REAL. The configured autosave interval (`ui/saveinterval`, minutes, text config) was converted to milliseconds in 32-bit `int` arithmetic in the default argument of `MainWindow::autoSaveTimerReset()` (`include/MainWindow.h`, formerly lines 125-127: `value("ui","saveinterval").toInt() * 60 * 1000`). `INT_MAX / 60000 = 35791`, so any configured value above 35791 minutes overflowed `int` before the short-time guard (`msec < m_autoSaveShortTime`) ever ran: 35792 wrapped negative and fell back to the 2-minute default, 100000 wrapped to a positive 1705032704 ms (~19.7 days instead of the configured ~69 days), 2000000000 wrapped to -60000 and fell back. Observed in the RED run (`test-2.log` / `test-4-red-proof.log`): `Actual 120000 Expected 2147483647` and `Actual 1705032704 Expected 2147483647` at `tests/src/gui/MainWindowTest.cpp:477`.

Fix (cause, smallest): `include/MainWindow.h:128-148` — new `static int autoSaveIntervalMsec()` does the minutes→ms conversion in `qint64` and clamps to `[INT_MIN, INT_MAX]` with `std::clamp` (`<algorithm>`, `<limits>` added). `autoSaveTimerReset(int msec = autoSaveIntervalMsec())` keeps its signature and short-time fallback, so every caller (`src/core/main.cpp:1996`, `src/gui/MainWindow.cpp:2021,2028`) is fixed at once and ordinary values are byte-identical to before. Siblings checked: `m_autoSaveInterval` (`src/gui/MainWindow.cpp:224-228`) stores raw minutes and is never multiplied — no overflow there; the SetupDialog slider is ranged 1..20 minutes (`src/gui/modals/SetupDialog.cpp:451`) so it cannot reach the overflow. A large-but-legitimate configured interval now arms at `INT_MAX` ms (~24.8 days, the most `QTimer` holds) instead of wrapping; no caller is rejected. No audio-thread, undo or control-command surface touched (GUI-thread timer only).

Registration: `include/MainWindow.h` line appended in `tests/upstream-modifications.txt` (ends with newline, verified). Gate table PASS (below).

## Regression test

`tests/src/gui/MainWindowTest.cpp` (`autoSaveTimerResetClampsALargeConfiguredInterval`, `autoSaveTimerResetKeepsFallbacksAndExplicitIntervals`): drives `ConfigManager::setValue("ui","saveinterval",...)` + `autoSaveTimerReset()` and reads back `getAutoSaveTimerInterval()` — a deterministic seam, no sleeps/wall-clock. Cases: 5 min exact, 35791 boundary exact, 35792/100000/2000000000 → `INT_MAX`; missing/0/-5 → default 120000; explicit 5000 ms → default, explicit `INT_MAX` → exact.

Note on the first RED attempt: the slots were initially placed in the `private:` helper section and QtTest silently skipped them (test-1.log PASS is void). Moved into `private slots:` before the recorded RED below.

## Commands (all output in /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-102-port.r2/logs/)

- `cmake --build build --target MainWindowTest -j4 > .../build-2.log 2>&1` EXIT=0; `ctest -R MainWindowTest --output-on-failure > .../test-2.log 2>&1` EXIT=8 (RED: 120000/1705032704 vs 2147483647).
- GREEN: `cmake --build build --target MainWindowTest zene -j4 > .../build-3.log 2>&1` EXIT=0; `ctest -R MainWindowTest --output-on-failure > .../test-3.log 2>&1` EXIT=0.
- 4b proof: `git diff -- include/MainWindow.h > .../fix.patch` EXIT=0; `git apply -R .../fix.patch` EXIT=0; rebuild `.../build-4-red-proof.log` EXIT=0; `ctest ... > .../test-4-red-proof.log 2>&1` EXIT=8 (FAIL without fix); `git apply .../fix.patch` EXIT=0; rebuild `.../build-5-green-proof.log` EXIT=0; `ctest ... > .../test-5-green-proof.log 2>&1` EXIT=0 (PASS with fix).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1` EXIT=0 — fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS, file-length PASS. RESULT: PASS.
- GUI harness (change under src/gui): `ZENE_GUI_PROOF_DIR=.../gui-proof ctest -R MainWindowTest --output-on-failure > .../gui-proof.log 2>&1` EXIT=0. The changed entry point is the autosave `QTimer` arming, which has no drawable widget: the proof shots (`gui-proof/*.png`, sha256 in proof.json) show the live main window the harness drove, and the behavioural evidence is `getAutoSaveTimerInterval()` read back in-test. No control command was used to trigger the change.

## Self-check

- Completion check (`submit_check.py ... new-p16-102-port`): see run output in report discussion; every FAIL fixed and every "?" answered here with evidence.
- Verdict backed by code citation: fixed site `include/MainWindow.h:132-141`, overflow threshold 35791 verified by RED output above.
- Regression test fails without fix (EXIT 8, test-4-red-proof.log) and passes with it (EXIT 0, test-5-green-proof.log); deterministic, no sleeps.
- Siblings checked: `m_autoSaveInterval` raw minutes never multiplied; SetupDialog slider 1..20; explicit-msec callers unchanged.
- No collateral: ordinary/missing/negative values and explicit msec behave exactly as before (test case 2); old configs load unchanged; clamp only affects values that previously overflowed.
- Realtime/undo/commands: GUI-thread timer only; no allocation/lock/log on audio thread; no new control commands.
- Registration: upstream-modifications.txt entry added, file ends with newline; feature_check PASS (complexity/file-length: no new item).
- GUI harness run EXIT=0 and screenshots captured as above; no unrequested GUI features added.

## Other findings

- None.
