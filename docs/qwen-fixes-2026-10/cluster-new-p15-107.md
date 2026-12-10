FIXED

# new-p15-107: missing STK files can block an unattended run with a modal dialog

## Verdict and evidence

REAL. Before the fix, `MalletsInstrumentView::MalletsInstrumentView` in
`plugins/Stk/Mallets/Mallets.cpp` opened the modal box under only
`_instrument->m_filesMissing && getGUI() != nullptr` (was line 688): an unattended
GUI/control-socket session (a `GuiApplication` exists, so `getGUI()` is non-null,
but the process was started with `--control-socket`) that opened a Mallets view on
a machine without the STK rawwaves parked in the dialog's nested event loop.
`include/UnattendedRun.h:44-51` describes exactly this hazard for
`isUnattendedRun()`, and `src/core/ConfigManager.cpp:563` / `:726` already guard
their `QMessageBox` calls with `gui::getGUI() != nullptr && !lmms::isUnattendedRun()`;
the Mallets view lacked that second term.

Fix (`plugins/Stk/Mallets/Mallets.cpp:690-709`): the dialog is now taken only when
`getGUI() != nullptr && !lmms::isUnattendedRun()` (:692), with the attended text
unchanged; an unattended run instead reports the missing directory through
`qWarning` (:700-707). The sibling paths are untouched: heads without a GUI and
without unattended mode stay silent in the view as before, `loadSettings` still
reports through `collectErrorForUI` (cluster new-p17-91), and `playNoteImpl` is
unchanged, so nothing new runs on the audio thread. This file holds the only
`QMessageBox` site in `plugins/Stk` (the whole Stk plugin tree is Mallets), so
there is no sibling dialog left unguarded.

Regression tests in the existing `tests/src/plugins/MalletsInstrumentViewTest.cpp`
(registered only where STK is found, tests/CMakeLists.txt:2271-2275):

- `missingRawwavesDoNotOpenAModalDialogInAnUnattendedRun`: with `setAgentInstance(true)`
  and the STK dir pointed at a non-existent `QTemporaryDir` (the seam), building the
  view leaves no modal widget and no `QMessageBox` child, and the captured warning
  names the missing directory; with the rawwaves present (reconfiguration back to the
  good dir) no missing-files warning is reported. Deterministic: no timing, sleeps or
  threads; agent flag, STK dir and message handler are restored before the asserts.
- `theMissingFilesDialogIsGuardedForUnattendedRuns`: pins that the attended branch
  keeps `m_filesMissing` + `getGUI()` and gains `!lmms::isUnattendedRun()`, with a
  `qWarning` on the unattended side. This binary cannot enter the attended branch at
  runtime (offscreen platform, `Engine::init(true)` with no `GuiApplication`, so
  `getGUI() == nullptr`; constructing one would re-run `Engine::init`), so, as with
  the voice-budget declaration test in the same file, the guard is pinned in the
  source while the unattended side is exercised behaviourally above.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-107.r1/logs)

| Step | Command | Result |
| --- | --- | --- |
| RED build | `cmake --build build --target MalletsInstrumentViewTest -j4 > logs/build-1.log 2>&1` | EXIT=0 |
| RED run (no fix) | `ctest -R MalletsInstrumentViewTest --output-on-failure > logs/test-1-red.log 2>&1` (from build/tests) | EXIT=8; both new tests FAIL (`missingReport.contains(absent)` returned FALSE, captured empty; the source pin lacks `UnattendedRun.h`) |
| GREEN build | `cmake --build build --target MalletsInstrumentViewTest -j4 > logs/build-2.log 2>&1` | EXIT=0 |
| GREEN run | `ctest -R MalletsInstrumentViewTest --output-on-failure > logs/test-2-green.log 2>&1` | EXIT=0 |
| Family | `ctest -R Mallets --output-on-failure > logs/test-3-family.log 2>&1` | EXIT=0 |
| 4b revert | `git diff -- plugins/Stk/Mallets/Mallets.cpp > logs/fix.patch && git apply -R logs/fix.patch` | REVERT_EXIT=0 |
| 4b no-fix build/run | build-3-nofix.log; `ctest -R MalletsInstrumentViewTest > logs/test-4-nofix.log` | build EXIT=0, run EXIT=8 |
| 4b reapply | `git apply logs/fix.patch`; rebuild `zene MalletsInstrumentViewTest` (build-4-fix.log); `ctest -R MalletsInstrumentViewTest > logs/test-5-green.log` | REAPPLY_EXIT=0, build EXIT=0, run EXIT=0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check.log 2>&1` | EXIT=0, RESULT: PASS (all 8 rows) |

## Registration

`tests/upstream-modifications.txt` gains a `cluster new-p15-107` line for
`plugins/Stk/Mallets/Mallets.cpp`. The test file was already registered; no new
product file and no header change.

## Self-check

- Red/green: RED_EXIT=8 without the product change (test-1-red.log, and again in the
  4b revert, test-4-nofix.log); GREEN_EXIT=0 with it (test-2-green.log, test-5-green.log
  after reapplying fix.patch). Both commands recorded above with exit codes.
- Deterministic: the seam is `setAgentInstance(true)` plus an STK dir inside a
  `QTemporaryDir` that does not exist; warnings are captured through
  `qInstallMessageHandler`. No sleeps, wall-clock timing or races.
- Complete: `m_filesMissing` has exactly three readers - the constructor latch, the
  view's dialog (now guarded) and `playNoteImpl`'s silent return (audio thread,
  by design unchanged). The only other report path, `loadSettings` via
  `collectErrorForUI`, already covers unattended project loads and is untouched.
  The attended dialog still requires a GUI and a non-unattended run, matching
  ConfigManager.cpp:563/:726.
- No collateral: attended behaviour (same dialog, same text) and headless
  no-GUI behaviour are unchanged; projects with rawwaves present get no warning
  (asserted in the test); saved data and settings are untouched; no control
  command was added.
- Realtime/undo: the change is in the view constructor (control/GUI thread only);
  `playNoteImpl` gained nothing - no allocation, lock, logging or wait on the
  audio thread; no undo state is involved.
- Gates: feature_check.py EXIT=0, RESULT: PASS, saved in logs/feature-check.log.
- ALREADY-FIXED/FALSE-POSITIVE evidence: not applicable; the verdict is FIXED (REAL),
  shown by the unguarded `getGUI()`-only condition at Mallets.cpp:688 before the fix
  and the `UnattendedRun.h:44-51` contract it violated.

## Other findings

- None in this cluster. The vendored CarlaBase frontend under
  `plugins/CarlaBase/carla/` has its own modal boxes; it is upstream third-party
  code outside this finding and was not changed.
