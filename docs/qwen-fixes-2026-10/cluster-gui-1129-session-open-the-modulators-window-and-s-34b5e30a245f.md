FIXED

# gui-1129: the Modulators panel has no working close affordance

## Verdict: REAL — the panel's own layout had no close control at all

The Modulators panel is a `QDialog` shown as its own non-modal window
(`include/ModulatorPanel.h:49`, `src/gui/ControlCommandsShell.cpp:331-335`: `new gui::ModulatorPanel(window)`,
`setAttribute(Qt::WA_DeleteOnClose)`, `setModal(false)`, `show()`), and the shell gives it no frame of its
own. Before this fix its layout ended at the status label — `src/gui/ModulatorPanel.cpp:259`
(`layout->addWidget(m_status);`) was the last row, then `resize(620, 480)`. There was no `Close` button, no
`QDialogButtonBox`, no `closeEvent` and no key handler; the only way out was `QDialog`'s built-in Escape,
which needs a key the window may never receive.

The reported session shows exactly that: the panel is painted as an undecorated window over the arranger
(`.../ux-sweep/session/runs/m0-train-55/chunk-03/shot-85.png`), the driver pressed Escape
(`chunk-03/events.jsonl` item_66, `gui.py key Escape`), and the verdict record
(`verdicts.jsonl`, `session|a-modulators-window`) reads FAIL: "A non-modal modulation panel … appeared, but it
had no visible close control and remained after Escape."

The codebase already gives an explicit Close to the dialogs that have to be dismissible without a frame —
`src/gui/CrossfadeEditorDialog.cpp:167-169`, `src/gui/SurroundPanner.cpp:350-351`,
`src/gui/TelemetryConsentDialog.cpp:86` — so an explicit control on a frame-less panel is the intended
pattern here, not an invention.

## Fix (product code)

`src/gui/ModulatorPanel.cpp:260-270`: a `Close` button in the panel's own bottom row
(object name `closeModulatorPanel`, accessible name "Close the Modulators panel", wired to
`QDialog::close`). `close()` rather than `reject()` matters for the real window: `window.modulators` sets
`WA_DeleteOnClose`, which a close event honours, so the panel is freed; Escape's `reject()` path still hides
it as before. Nothing else changes: the button carries no command property, so `showSelected()`'s
`needsModulator` gating is untouched and the button stays enabled with nothing selected.

## Test matrix (regression target: `tests/src/gui/ModulatorPanelTest.cpp`, existing file)

| Path | Case | Before | After |
| --- | --- | --- | --- |
| Normal path: a real click on the panel's own control ends it | `thePanelHasACloseControlWhicheverModulatorIsSelected` → `QTest::mouseClick(closeButton, LeftButton)`, `!panel.isVisible()` | FAIL (`closeButton != nullptr` false) | PASS |
| Failure path: no modulator selected, so every command button is disabled (`showSelected()` gate) | same case: `selectModulator(-1)`, `closeButton->isEnabled()`, then click | FAIL | PASS |
| Keyboard dismissal still works (no regression) | same case: `QTest::keyClick(&panel, Qt::Key_Escape)`, `!panel.isVisible()` | PASS (QDialog default) | PASS |
| Exhaustion / reconfiguration | not data-bounded: the control is not created, gated or re-enabled by `refresh()`/`showSelected()` (only `needsModulator` buttons are), so a full layer (16 modulators, `aRefusedButtonSaysWhy`) cannot disable it | n/a | covered by the same case |
| Audio thread | no audio-path file touched: `git diff --stat` is `src/gui/ModulatorPanel.cpp` + the test file only; nothing added to a process/render function, no allocation, lock, wait or log on the audio thread | n/a | n/a |
| Platforms | `QPushButton`/`QHBoxLayout` only, no Qt-6-only API (no `QString::midRef`, no new `enum class` cast, nothing Qt 5.15 lacks) | n/a | n/a |

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-open-the-modulators-window-and-s-34b5e30a245f.r1/logs/`
(`L` below). Every command ran in the worktree; `ctest` ran from `build/tests`.

| Step | Command | Exit |
| --- | --- | --- |
| RED build (test added, no fix) | `cmake --build build --target zene ModulatorPanelTest -j4 > L/build-01-red.log 2>&1` | 0 |
| RED run | `ctest -R "^ModulatorPanelTest$" --output-on-failure > L/test-01-red.log 2>&1` | 8 |
| RED output | `FAIL!  : ModulatorPanelTest::thePanelHasACloseControlWhicheverModulatorIsSelected() 'closeButton != nullptr' returned FALSE. (the Modulators panel offers no Close control)` at `ModulatorPanelTest.cpp(443)`; `0% tests passed, 1 tests failed out of 1` (the other 11 cases passed, one pre-existing skip) | — |
| GREEN build (fix in) | `cmake --build build --target zene ModulatorPanelTest -j4 > L/build-02-green.log 2>&1` | 0 |
| GREEN run | `ctest -R "^ModulatorPanelTest$" --output-on-failure > L/test-02-green.log 2>&1` | 0 |
| 4b patch | `git diff -- src/gui/ModulatorPanel.cpp > L/fix.patch` | 0 |
| 4b reverse | `git apply -R L/fix.patch` | 0 |
| 4b rebuild (fix reverted) | `cmake --build build --target zene ModulatorPanelTest -j4 > L/build-03-reverted.log 2>&1` | 0 |
| 4b RED (fix reverted) | `QT_QPA_PLATFORM=offscreen ZENE_CONTROL_CHECK_RESULTS=set:1 ./ModulatorPanelTest thePanelHasACloseControlWhicheverModulatorIsSelected > L/test-03-red-case.log 2>&1` | 1 (`Totals: 2 passed, 1 failed`) |
| 4b re-apply | `git apply L/fix.patch` | 0 |
| 4b rebuild | `cmake --build build --target zene ModulatorPanelTest -j4 > L/build-04-reapplied.log 2>&1` | 0 |
| 4b GREEN (fix back) | `./ModulatorPanelTest thePanelHasACloseControlWhicheverModulatorIsSelected > L/test-04-green-case.log 2>&1` | 0 |
| Final build | `cmake --build build --target zene ModulatorPanelTest -j4 > L/build-05-final.log 2>&1` | 0 |
| Final case | `./ModulatorPanelTest thePanelHasACloseControlWhicheverModulatorIsSelected > L/test-06-final-case.log 2>&1` | 0 (`Totals: 3 passed, 0 failed`) |
| Family (`ctest -R` family = this binary, all 12 cases) | `ctest -R "^ModulatorPanelTest$" --output-on-failure > L/test-07-final-family.log 2>&1` | 0 (`100% tests passed out of 1`) |
| GUI harness (real `build/zene`, control socket) | `cd tests && PYTHONPATH=. QT_QPA_PLATFORM=offscreen python3 L/gui-modulators-close.py ../build/zene L/gui > L/gui-harness-1.log 2>&1` | 0 — `PASS: Modulators panel GUI harness (every check held)`; `window.modulators` then `window.screenshot {window: "active"}` → `L/gui/modulators-panel.png`, 620 × 480 (the panel, not the 1600 × 1000 main window), sha256 `051d9bfcafd7a4b966a74b1782d81110a3cddb17f20a042c2867df397877022c` |
| Gates | `FEATURE_CHECK_LOG_DIR=L/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > L/gates-01.log 2>&1` | 0 (`RESULT: PASS`, all eight rows PASS) |

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
  (`git apply -R L/fix.patch`, exit 0) → rebuilt (`build-03-reverted.log`, exit 0) → `./ModulatorPanelTest
  thePanelHasACloseControlWhicheverModulatorIsSelected` exit **1**, `FAIL! : … 'closeButton != nullptr'
  returned FALSE` (`test-03-red-case.log`). Restored (`git apply L/fix.patch`, exit 0) → rebuilt
  (`build-04-reapplied.log`, exit 0) → same command exit **0** (`test-04-green-case.log`). The earlier RED
  run with no fix at all (`test-01-red.log`) exits 8 for the same case.
- **The test is deterministic.** No sleeps, no wall-clock, no timers, no threads: it builds the panel in
  process, shows it, sends one synthetic click (`QTest::mouseClick`) and one synthetic key
  (`QTest::keyClick`), and reads `isVisible()`. The only seam it needs is the button's object name
  (`closeModulatorPanel`), which is product state, not a test hook. No event loop is entered.
- **The fix is at the cause and complete — callers and siblings checked.** The cause is the layout, so the
  change is in the constructor that builds it; `showSelected()` walks `findChildren<QPushButton*>()` but
  touches only buttons with `needsModulator` true, and the new button has no such property, so it is never
  disabled. `window.modulators` (`src/gui/ControlCommandsShell.cpp:331-335`) is the only caller that creates
  the panel, and it reads `modulatorCount()` from the live panel before returning, unaffected by the new row.
  Sibling dismissals: the other `window.*` panels (Tempo Map, Undo History, Live Code, Progression, Shortcuts)
  have the same gap; they are listed under Other findings rather than changed here, because this job's scope
  is the reported panel (scope guard).
- **No collateral damage.** No command, no schema, no saved data and no control-command surface changed
  (`git diff --stat`: `src/gui/ModulatorPanel.cpp | 11 +`, `tests/src/gui/ModulatorPanelTest.cpp | 24 +`).
  The panel still reads the same `modulator.get_state` / `dsp.get_state` state, so an old project opens as
  before; the new row adds no limit and refuses nothing. Undo: the Close button runs no command and writes
  nothing, so no undo step is added — the existing cases that assert one undo per edit
  (`thePerSampleSwitchDrivesTheRouteAndShowsItsValue`, `theLayerIsEditedFromThePanel`) still pass.
- **Verdict evidence** (the ASK for ALREADY-FIXED/FALSE-POSITIVE does not apply): the verdict is REAL and the
  citations are in the section above — `src/gui/ModulatorPanel.cpp:259` (pre-fix last layout row),
  `include/ModulatorPanel.h:49`, `src/gui/ControlCommandsShell.cpp:331-335`.
- **Completion check.** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
  gui-1129-session-open-the-modulators-window-and-s-34b5e30a245f` → **exit 0**, `RESULT: PASS - submit`
  with every mechanical row PASS (commits on the branch, working tree clean, report, tests changed, gates)
  and these five ASK items answered above (`L/submit-check-01.log`). Re-run on the final commit:
  `L/submit-check-02.log` exit 0, `L/gates-02.log` `RESULT: PASS` (all eight gate rows PASS).

## Other findings (not fixed here)

- The other non-modal panels are opened the same way — `new gui::…Panel(window)`, `WA_DeleteOnClose`,
  `setModal(false)`, `show()`, in `src/gui/ControlCommandsShell.cpp:235-239` (shortcuts), `:259-263` (undo
  history), `:281-285` (tempo map), `:308-312` (live code), `:356-360` (progression) — so they carry the same
  risk. `src/gui/TempoMapPanel.cpp:183-293` builds its whole layout without a Close control (verified by
  reading it); the others I did not audit. The sweep hit it for Take Lanes as well
  (`chunk-03/events.jsonl` item_162: "remains as an undecorated overlay after Escape and Alt+F4"). Each is its
  own cluster, not this one.
- Escape on `window.modulators` closes and hides the panel but leaves the object alive (`QDialog::reject()`
  does not emit a close event, so `WA_DeleteOnClose` never fires); the new Close button frees it. Harmless
  (one hidden dialog), out of scope for this bug.
