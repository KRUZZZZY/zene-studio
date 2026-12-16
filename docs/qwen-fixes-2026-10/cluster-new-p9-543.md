FIXED

## Finding

`new-p9-543` - BUG 11: "WASM status timer may outlive its raw controls pointer",
`plugins/WasmEffect/WasmEffectControlDialog.cpp:98` (historical). The dialog keeps the
`WasmEffectControls*` it reads as a raw pointer and starts a 500 ms timer that calls
`refreshStatus()`, which dereferences it.

## Decision: REAL (latent lifetime defect, fixed at the dialog)

The observation is true of the dialog itself: it has no lifetime link to the controls it reads.

- `plugins/WasmEffect/WasmEffectControlDialog.cpp:75-79` starts the status timer;
  `:109-120` (`refreshStatus()`) dereferences `m_wasmControls` on every tick.
- `plugins/WasmEffect/WasmEffectControlDialog.h:54` (before the fix) held it as a plain
  `WasmEffectControls*`.
- The controls are owned by the effect, not by the dialog: `WasmEffect::~WasmEffect()`
  deletes them (`plugins/WasmEffect/WasmEffect.cpp:74-78`), and `createView()` merely
  returns a new dialog (`plugins/WasmEffect/WasmEffectControls.h:70-73`).
- The dialog is owned by the window that shows it (`EffectView::m_subWindow`,
  `src/gui/EffectView.cpp:130-136`, or `DeviceCard::m_editor`,
  `src/gui/shell/DeviceCard.cpp:408-420`), so the two objects have independent owners
  and nothing in the dialog is destroyed when the controls are.

The current window owners happen to tear the dialog down before the effect (the rack
clears its views on `EffectChain::aboutToClear`, `src/gui/EffectRackView.cpp:293`, and the
Device panel retires cards on `dataChanged`/`aboutToClear`, `src/gui/shell/DevicePanel.cpp:274-275`
with `retire()` closing the editor at `:206-214`). That ordering is a contract of the
callers, not of the dialog, and the dialog's own timer is free-running. The fix makes the
dialog safe on its own, which is the only thing the reported file controls.

## Fix

- `WasmEffectControlDialog.h`: `m_wasmControls` is now `QPointer<WasmEffectControls>`,
  so it becomes null when the controls are destroyed.
- `WasmEffectControlDialog.cpp:85-88`: the controls' `destroyed` signal stops the status
  timer and closes the dialog whose models went with them.
- `WasmEffectControlDialog.cpp:101-104` and `:111-114`: `chooseModule()` and
  `refreshStatus()` return while the controls are gone.

No audio-thread code is involved: this is widget/control-thread code only. No command,
model, saved data or undo state changes.

## Regression test

`tests/src/gui/WasmEffectControlDialogLifetimeTest.cpp`, registered last in
`LMMS_TESTS` (`tests/CMakeLists.txt`) and in `tests/all-sources.txt`.
It compiles the shipping dialog source and drives the real
`WasmEffectControls::createView()`:

- `destroyingControlsStopsTheStatusTimer`: the dialog is created, its timer is running,
  the controls are deleted, and the test requires the timer to be stopped. Before the fix
  the timer keeps running against the freed object (the assertion fails); with the fix it
  is stopped by the `destroyed` handler.
- `aDialogDestroyedBeforeItsControlsLeavesThemAlone`: the normal order (dialog first) stays
  quiet - the lifetime link must not call into a dead dialog.

Test matrix: normal path = dialog destroyed first (second case); failure path = controls
destroyed first (first case); exhaustion/reconfiguration paths do not exist for this dialog
(no data path, no buffers); audio-thread constraints do not apply (GUI thread only);
platforms: plain Qt widgets, no POSIX-only code, so it builds on Qt 5/6 and MSVC.

Build-environment limit: this lane's build tree has `WANT_WASM=OFF` (no wasmtime C API
installed), so `WasmEffect.cpp`/`WasmEffectControls.cpp` and `WasmSandboxTest` are not
built. The regression therefore compiles the shipping dialog unchanged and supplies the
controls' non-hosting definitions in the test file (real `FloatModel` parameters parented
to the controls, exactly as the shipping constructor makes them). The module-hosting half
is not exercised; the reported defect is entirely in the dialog half.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-543.r1/logs/`.

| Step | Command | Exit |
|---|---|---|
| Regenerate build files for the new target | `cmake --build build --target cmake_check_build_system` | 0 |
| RED build | `cmake --build build --target WasmEffectControlDialogLifetimeTest -j4` | 0 |
| RED run (from `build/tests`) | `ctest -R WasmEffectControlDialogLifetimeTest --output-on-failure` | 8 (1 failed) |
| GREEN build | same build command | 0 |
| GREEN run | same ctest command | 0 |
| Save product diff | `git diff -- plugins/WasmEffect/WasmEffectControlDialog.cpp plugins/WasmEffect/WasmEffectControlDialog.h > .../fix.patch` | 0 |
| Revert product diff | `git apply -R .../fix.patch` | 0 |
| Reverted build | `cmake --build build --target WasmEffectControlDialogLifetimeTest -j4` | 0 |
| Reverted run | `ctest -R WasmEffectControlDialogLifetimeTest --output-on-failure` | 8 (1 failed) |
| Restore product diff | `git apply .../fix.patch` | 0 |
| Restored build | `cmake --build build --target WasmEffectControlDialogLifetimeTest -j4` | 0 |
| Restored run | `ctest -R WasmEffectControlDialogLifetimeTest --output-on-failure` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (8/8 PASS) |

The first gate run exited 1 because the new test file was still untracked, so the
all-sources recipe could not derive it; after `git add tests/src/gui/WasmEffectControlDialogLifetimeTest.cpp`
the second run passed every row.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit
  codes).** Reverted: ctest exit 8, `FAIL! : ... 'stopped' returned FALSE. (the status
  timer still runs after the controls it reads were destroyed)`. Restored: ctest exit 0,
  `100% tests passed`. Both runs rebuilt the target first (exit 0 each).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It never waits for
  the 500 ms timer. It creates the dialog through `createView()`, deletes the controls
  synchronously, and reads `QTimer::isActive()`; the `destroyed` signal is delivered
  synchronously by `delete controls`. The only time-like value is the timer interval,
  which the test does not depend on.
- **The fix is at the cause and complete.** The cause is the dialog's unguarded raw
  pointer plus its free-running timer. All readers of the pointer were checked:
  `refreshStatus()` (timer slot) and `chooseModule()` (button slot); both are guarded, and
  the timer is stopped at the source. The header and implementation changed together, and
  the only target that compiles them (the new test target) was rebuilt. Sibling dialogs do
  not share this member; the shared base's own raw `m_effectControls` is noted under Other
  findings.
- **No collateral damage.** No project data, model, command, undo or saved XML path is
  touched. The change only runs when the controls are destroyed, where the previous
  behaviour was a dangling read. `aDialogDestroyedBeforeItsControlsLeavesThemAlone` covers
  the normal order.
- **Verdict-code item (ALREADY-FIXED/FALSE-POSITIVE).** Not applicable: the verdict is
  FIXED.

## Other findings

- `EffectControlDialog` itself stores `EffectControls* m_effectControls` raw
  (`include/EffectControlDialog.h:48`) and `ModelView` keeps only a `QPointer`. Other
  plugin dialogs with timers could have the same shape; this unit fixes only the reported
  WasmEffect dialog.
- `EffectRackView::modelChanged()` has `clearViews()` commented out
  (`src/gui/EffectRackView.cpp:291`). No current caller re-points a rack at another chain,
  so it is not a defect today, but a future model switch would leave old views connected
  to nothing.
- This lane's build has `WANT_WASM=OFF`, so the WasmEffect plugin is not part of the
  `zene` binary here; the regression is the only executable proof of the dialog's
  behaviour in this lane.
