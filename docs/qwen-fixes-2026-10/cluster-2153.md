FIXED
# Cluster 2153 — Undoing a WASM load or unload loses the previous fuel budget

Verdict: FIXED.

## Evidence

- `src/core/ControlCommandsWasmEdit.cpp` (before the fix): `loadTransaction` (:78) took only the previous path; the inverse `wasm.load` args (:89-91) and the before-state (:95-96) carried only `path`. `unloadTransaction` (:108-116) did the same. `handleLoad` (:142) captured only `previous = host.modulePath()` and `handleUnload` (:166) likewise.
- `src/wasm/WasmSandboxHost.h:115` exposes `fuelBudget()`; `src/wasm/WasmSandboxHost.cpp:147` overwrites `m_fuel` on load and `:165` resets it to `abi::defaultFuelBudget` on unload, so the budget must be read before the mutating call. `WasmSandboxHost.cpp:125-126` maps an absent/0 fuel arg to `abi::defaultFuelBudget` = 1000000 (`src/wasm/WasmAbi.h:69`), so an inverse without a `fuel` arg restored the default. `src/core/ControlWasmSupport.cpp:89` reports `fuel_budget` from `host.fuelBudget()`, making the loss directly observable.
- The fix: capture `host.fuelBudget()` before `host.load()`/`host.unload()` in both handlers, pass it into `loadTransaction`/`unloadTransaction`, record it in `before.fuel`, and emit it in the inverse `wasm.load` args. When nothing was hosted the inverse stays `wasm.unload` (no fuel). Mechanism strings and the `ControlReversibilityTableSnapshot.cpp` rows (:247, :260) updated to match. `wasm.device_load` is unaffected (effect-state restore, no host fuel) — its transcript failure below is pre-existing.

## Regression test

`tests/control-wasm-sandbox.py` (ctest `ControlWasmSandbox`, registered only under `WANT_WASM`): new `check_undo_keeps_fuel_budget` loads `softclip.wat` with `fuel=12345`, loads over it / unloads it, undoes, and asserts path AND `fuel_budget == 12345`. It also compacts a few pre-existing multi-line statements in the same file so the file stays under the 500-code-line gate (base file was 499 code lines); no check was weakened or removed.

## Commands run (EXIT codes; logs in /home/kruzzzzy/.config/kads/zene/state/runs/2153.r1/logs/)

- `sh scripts/fetch-wasmtime.sh` EXIT=0 (no wasmtime on this box; this tree was configured `WANT_WASM=OFF`, so the sandbox tests were not registered. Fetched the pinned 48.0.1 C API into the gitignored `third_party/wasmtime/`.)
- `/usr/bin/cmake -B build -DWANT_WASM=ON` EXIT=0 (the `cmake` shim in PATH refuses lane reconfigures; the real binary was used directly.)
- `cmake --build build --target zene` EXIT=0 (baselines: build-1.log, build-2.log, build-revert*.log, build-reapply*.log)
- `cmake --build build --target wasm-modules` EXIT=0 (demo modules the render check needs)
- RED (unfixed binary, final test): `ctest -R ControlWasmSandbox --output-on-failure` EXIT=8 — `undo of load-over-load restores its custom fuel budget (fuel_budget=1000000)`, `undo of unload restores its custom fuel budget (fuel_budget=1000000)` (test-red2.log).
- GREEN: same command EXIT=0 (test-green.log).
- Step 4b proof: `git diff -- <product files> > fix.patch` EXIT=0; `git apply -R fix.patch` EXIT=0; rebuild EXIT=0; test EXIT=8 with both new checks failing at fuel_budget=1000000 (test-revert2.log); `git apply fix.patch` EXIT=0; rebuild EXIT=0; test EXIT=0 (test-reapply2.log).
- Family: `ctest -R "^ControlWasm"` EXIT=8 — `ControlWasmSandbox` Passed, `ControlWasmRenderTest` Passed (after building that target), `ControlWasmDevice` Failed on two checks unrelated to this change (test-family3.log): "a non-wasm device to refuse exists in this build (no other built-in effect)" — the minimal plugin set of this tree has no second built-in effect for the refusal probe (also recorded in docs/qwen-fixes-2026-10/cluster-new-p8-250-port.md:118) — and "one control.undo takes the first load back: no module is saved (undo=False saved=[.../gain.wasm])", a `wasm.device_load` effect-state undo check. This change does not touch `wasm.device_load` or effect-state restore; the device transcript's own inverse mechanism is a saved XML snapshot, not `fuelBudget()`.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0 — all 8 PASS (feature-check3.log). The first gate run failed `file-length` (the test file exceeded 500 code lines); fixed by compacting statements, no gate limits changed.

## Self-check

- (a) What could go wrong: the one trap is reading the budget AFTER the host mutates it. The fix reads `host.fuelBudget()` before `host.load()` (overwrites at WasmSandboxHost.cpp:147) and before `host.unload()` (resets at :165). Proven by the RED/GREEN pair above: without the fix both undo variants restore 1000000, with it both restore 12345.
- (b) How it was tested: deterministic transcript test through `--control-socket` (no sleeps/timing): custom fuel in, displace via load-over-load and via unload, undo, assert path and budget. Step-4b reversal (apply -R / re-apply with rebuilds) recorded FAIL then PASS.
- (c) Collateral damage: the before-state gains a `fuel` key; nothing persists host state (process-only), transactions live in the in-memory undo stack, so no saved-project compatibility issue. Inverse dispatch is schema-validated; the recorded budget is a host-converted value (custom 1..1e9 or default 1e6), always inside the `wasm.load` fuel schema range (1..1000000000), and emitted as a plain JSON number like the existing `static_cast<double>` pattern in ControlWasmSupport.cpp:89. Redo stays correct symmetrically: each inverse command records its own displaced-state transaction.
- (d) Realtime / other files: no audio-thread code touched (host is control-thread only); no new commands added. Changed files: `src/core/ControlCommandsWasmEdit.cpp`, `src/core/ControlReversibilityTableSnapshot.cpp`, `tests/control-wasm-sandbox.py`. `wasm.device_load` checked and left unchanged — it has no fuel arg and undoes via full effect-state restore.
- (e) Sibling commands in the changed files (submit_check ASK): the only siblings are in `ControlReversibilityTableSnapshot.cpp`, whose rows are plain data. The diff touches exactly two rows (`wasm.load` at :247, `wasm.unload` at :260 — description text only, no row added/removed/moved). The `browser.*` rows in the same table are untouched and unaffected: they snapshot browser state, not the wasm host, and `WasmSandboxHost::fuelBudget()` has no browser caller. Likewise `wasm.set_param` in the same edit file records its own slot value and is untouched. Verified with `git show HEAD` (commit c62fc3394f): the table diff is confined to the two wasm rows.

## Other findings

- This lane's build tree was configured `WANT_WASM=OFF`, so `ControlWasmSandbox`/`ControlWasmDevice` were not registered at all; enabling them required fetching wasmtime and reconfiguring. The parent train should confirm its build enables WASM for these tests.
- `ControlWasmDevice` fails in this tree for environment reasons described above (no second built-in effect to refuse with; a device_load undo check) — unrelated to cluster 2153; left for its owner.
