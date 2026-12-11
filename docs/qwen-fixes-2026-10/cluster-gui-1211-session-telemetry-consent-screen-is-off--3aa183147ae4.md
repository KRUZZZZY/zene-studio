FIXED

# gui-1211-session-telemetry-consent-screen-is-off--3aa183147ae4

## Verdict
REAL, fixed. A visible `--control-socket` (agent + display) session refused the
telemetry consent screen from the Help menu / command palette before creating
the dialog; the refusal was discarded, so the interaction returned to the
workspace with no screen and no reason.

## Evidence (verified this session)
- `src/core/ControlCommandsTelemetry.cpp:231` (pre-fix) gated the modal dialog
  with `isUnattendedRun()`; `src/core/UnattendedRun.cpp:81-84` defines that as
  `s_agentInstance || platformHasNoDisplay()`, conflating agent-driven with
  display-less. A visible GUI sweep sets the agent flag (`src/core/main.cpp`
  `lmms::setAgentInstance(true)` for `--control-socket`), so the direct Help
  path refused even though a person had just clicked.
- `include/UnattendedRun.h:39-42,53-57`: `hasNoDisplay()`/`hasDisplay()` are the
  display-only predicates; `human` is what keeps a modal screen away from an
  agent.
- `src/core/ControlRegistry.cpp:195-202,249-253`: `checkRequires` refuses
  `human` for every registry caller and `dispatch()` refuses before the
  handler, so socket callers were already refused; the handler guard was
  redundant for agents and harmful for direct GUI clicks.
- `src/gui/MainWindow.cpp:628-630` (pre-fix): the Help action discarded the
  `ControlResult`. `src/gui/CommandPalette.cpp:261,282`: palette menu entries
  trigger the same action, so both sweep paths hit the same discarded refusal.
- Precedents: `src/gui/CommandRun.cpp:111-117` (`announce` asks for a display,
  not a person) and `src/gui/MainWindow.cpp:1980-1988` (`browseHelp` calls the
  implementation directly, citing the Telemetry arrangement).

## Fix
- `src/core/ControlCommandsTelemetry.cpp:243`: the shared handler now refuses
  only on no display — `!hasDisplay() && !ControlRegistry::instance()->isDisplayAvailable()`
  (registry flag initialised from `hasDisplay()` at
  `src/core/ControlRegistry.cpp:125`, overridable in tests; production values
  agree). Message narrowed to the no-display case. The `ZENE_TELEMETRY_ENABLED`
  kill-switch shape is unchanged; commands and schemas unchanged (no new
  control commands, no snapshot move).
- `include/ControlRegistry.h:475-483`: doc comment updated to the new contract.
- `src/gui/MainWindow.cpp:629-639`: the Help action keeps the result and, on the
  remaining display-less refusal, says so on the status bar
  (`Could not run telemetry.consent: ...`, 8000 ms), as `dispatchShellCommand`
  does (`src/gui/ControlCommandsShell.cpp:504-517`). Never modal.
- Sibling check: the only callers of `openTelemetryConsentScreen()` are the
  Help action and the registry handler (`src/core/ControlCommandsTelemetry.cpp:297`).

## Regression test
`tests/src/gui/HelpAccessTest.cpp` (existing file; already registered upstream-modified):
- `theTelemetryConsentScreenOpensInAnAgentInstanceOnADisplay` (line 647):
  agent instance + display available (registry seam, the gui-1030 precedent),
  real Help-menu `Telemetry - what we send...` action triggered; pre-scheduled
  `QTimer::singleShot(0)` callbacks record the screen while `exec()` runs and
  capture it with `window.screenshot`. Asserts the screen was seen, shows
  consent off by default with a JSON payload preview, and that
  `registry->invoke("telemetry.consent")` is still `Requires`-refused.
- `theTelemetryConsentStaysRefusedWithoutADisplay` (line 678) and
  `theRefusedTelemetryMenuItemSaysSoOnTheStatusBar` (line 698): no-display
  refusal stays typed and is surfaced on the status bar.
Deterministic: no sleeps/races; flags restored. Screenshots via the product's
`window.screenshot` (fallback `QWidget::grab()`), land in `$QWEN_CAPTURE_DIR`.

Commands (all logs in the run log folder; EXIT taken unpiped):
- `cmake --build build --target HelpAccessTest -j4` (RED, after test added) → EXIT=0
- `ctest -R HelpAccessTest --output-on-failure` from `build/tests` → EXIT=8
  (FAIL: `m_consentSeen` / dialog absent; `Totals: 27 passed, 1 failed`)
- Patch-reversal proof (`git apply -R` logs/fix.patch, rebuild,
  `ctest -R HelpAccessTest`) → EXIT=8 (2 failed incl. both new assertions);
  `git apply` back, rebuild `HelpAccessTest zene` → EXIT=0
- `ctest -R "ControlRegistryTest|ControlRegistryDisplayTest|TelemetryConsentDialogTest"`
  from `build/tests` → EXIT=0 (3/3 passed)
- `python3 .../feature_check.py <worktree>` → first run EXIT=1
  (`check-namespace`: missing `#endif // ZENE_TELEMETRY_ENABLED` label at
  `src/gui/MainWindow.cpp:639`); label added, rerun → EXIT=0, all 8 gates PASS.
- GUI capture: `QWEN_CAPTURE_DIR=<logs>/capture ctest -R HelpAccessTest` →
  `telemetry-consent-off.png` (51007 bytes), sha256
  `78441a28955e89a06ad6d23865b982351c68571579487b76c7bd9a72bb2ffa16`.
  Opened and checked: all four checkboxes unchecked, payload preview shows
  only `client_version`/`payload_schema_version`, status line
  "Telemetry is off. Nothing is sent."

## Test matrix
| case | coverage |
|---|---|
| normal: agent instance + display, person clicks Help | opens screen, off by default, registry still refuses socket |
| failure: no display | typed `Requires` refusal, status-bar message, no dialog |
| exhaustion/reconfiguration | n/a (no limit added); kill-switch OFF shape unchanged |
| audio thread | UI-thread only; nothing added on the audio thread |
| platforms | no Qt-6-only API; builds with telemetry ON (this build); OFF build untouched |

## Self-check
- Sibling commands in the changed file: `telemetry.consent` keeps
  `requires: display, human` and its registry refusal (asserted in the test);
  `telemetry.status` is read-only and untouched (no requires, answers
  headless as before — `ControlRegistryTest` still passes). Both consistent.
- REAL with evidence: yes (handler line, predicate definition, registry refusal).
- Regression fails without fix / passes with it: yes, proven by patch reversal
  above (EXIT 8 → 0). No skips, no sleeps.
- Cause fixed, siblings checked: registry handler keeps `requires: human`
  refusal; palette path reaches the same now-fixed action; `browseHelp`
  precedent followed.
- No collateral damage: no command IDs/schemas added; consent persistence and
  project loading untouched; display-less modal hang guard retained.
- Gates: `feature_check.py` PASS (re-run after the namespace label fix).

## Limits / unverified
- No real display or Xvfb on this box (`DISPLAY` unset, `QT_QPA_PLATFORM=offscreen`),
  so the visible-display case is exercised through the registry display seam
  under offscreen, exactly as gui-1030 (`HelpAccessTest`) and gui-1201 do; the
  on-screen pixels were still captured and checked.
- The `ZENE_TELEMETRY=OFF` differential build was not rebuilt; the change is
  inside `#ifdef ZENE_TELEMETRY_ENABLED` blocks except the header comment.

## Other findings
- None.
