FIXED

4562: FIXED

# Cluster 4562 — the WASM host does not enforce the declared ABI version

## Verdict: REAL (fixed)

`src/wasm/WasmAbi.h:32-34` states the contract — "ABI version exported by every module as the `abi`
global. The host refuses to load modules that export a different value." — and `:54` defines
`abiVersionExport = "abi"` with `version = 1` (`:34`). The loader read only `channels` and `latency`
(`Impl::clampTuning`, `src/wasm/WasmSandboxInternals.h:273-283`). A search for `abiVersionExport` over
the tree found the declaration in the header and the documentation that records the gap
(`docs/WASM-EFFECT-ABI.md` §4.3), and no reader. Every module load goes through one function,
`WasmSandbox::loadModuleBytes` (`src/wasm/WasmSandboxModules.cpp:38`), whose only instantiation site is
`:68`, so a module declaring `abi = 0`, `2` or `999` was instantiated, accepted, and then called under
the v1 `process` contract. That is the finding, and it was still there on this branch.

## The fix (at the cause, one place)

- `src/wasm/WasmSandboxInternals.h:285-298` — new `Impl::checkAbiVersion`: reads the `abi` export with
  the existing `readGlobalI32` (`:229-243`), so a missing, non-`global` or non-`i32` export means
  version 1 exactly as it does for `channels` (§4.1); any other value sets `hasProcess = false` and
  returns `module declares ABI version N, this host implements 1`.
- `src/wasm/WasmSandboxModules.cpp:84` — called between `readExports` (`:83`) and `clampTuning` (`:85`),
  so a refused module never has its tuning applied and never becomes callable. `loadModuleBytes` CCN
  6 -> 7 (lizard, limit 10).
- Every caller inherits it: `WasmSandbox::loadModuleFile` delegates to `loadModuleBytes`
  (`WasmSandboxModules.cpp:148`), and the only other callers are `WasmWorker.cpp:311`,
  `WasmSandboxHost.cpp:139` and `WasmOfflineRender.cpp:78` — re-instantiation on a sample-rate change
  re-enters the same function (`WasmWorker.cpp:435-438`), so a mismatch stays refused there too.
- `docs/WASM-EFFECT-ABI.md`: §1 table row, §4.3 (rewritten to state the enforcement with file:line) and
  §12 item 1 (settled, was UNKNOWN) no longer describe an unimplemented part of the contract. The
  conformance file's header no longer claims it has never been executed.

No control command, no reversibility row and no undo change: a refused load already surfaced as one
typed `wasm.device_load` refusal with no undo step, and this only adds a reason for refusing.

## Test matrix

| Path | Test | Expectation |
|---|---|---|
| normal: `abi = 1`, and `abi` absent (default 1) | `abiVersionIsEnforcedOnLoad` | loads, `hasProcess()`, `process()` runs; `channels = 2` / `latency = 64` still applied |
| failure: `abi` = 0, 2, 999, -1 | `abiVersionMismatchIsRefused` | refused, error names both versions, `hasProcess()` false |
| wrong-typed sibling export: a *function* named `abi` | `abiVersionFunctionExportIsIgnored` | not a declaration, so the default 1 applies and it loads (same rule as `channels`) |
| reconfiguration / recovery: refused load, then a supported module in the same sandbox | `abiVersionRefusalLeavesTheSandboxUsable` | the supported module loads and runs |
| audio thread | no test needed | the check runs in `loadModuleBytes` only, reached from `WasmWorker::drainOnLane()` (`WasmWorker.cpp:249-258`, the pool's DSP lane thread), the `wasm.*` host and the offline renderer — never from `submit()`/`collect()` |
| supported platforms | the cases are in the existing `if(WANT_WASM)` suite, no new platform API | WASM-off configurations do not compile the sandbox at all (unchanged) |

Test file: `tests/src/wasm/WasmAbiConformanceTest.cpp` (existing conformance suite for
`docs/WASM-EFFECT-ABI.md`; helper `abiGlobal` at `:112`, cases at `:340`, `:360`, `:379`, `:395`).
No skip, no sleep, no wall clock: the cases inject the declared version and read the load result.

## Commands and exit codes (all logs in the run's `logs/` folder)

Build tree note: this lane's tree was configured without WASM (`ctest -R Wasm` ran 0 tests), so it was
reconfigured against the wasmtime C API an existing tree already vendors. Build-tree change only; nothing
under version control changed for it.

```
cmake -S . -B build -DWANT_WASM=ON \
  -DWasmtime_INCLUDE_DIR=<zene-cachyos>/third_party/wasmtime/include \
  -DWasmtime_LIBRARY=<zene-cachyos>/third_party/wasmtime/lib/libwasmtime.so
  (configure-1.log)                                                  CONFIGURE_EXIT=0
cmake --build build --target WasmSandboxTest WasmAbiConformanceTest WasmWorkerPoolTest
  WasmSandboxHostFuelTest -- -j4   (build-1.log)                        BUILD_EXIT=0
cd build/tests && ctest -R 'Wasm' --output-on-failure  (test-1.log)     EXIT=8
  5/7 passed; ControlWasmRenderTest "Not Run" (target not built yet),
  ControlWasmDevice FAILED
cmake --build build --target zene ControlWasmRenderTest -- -j4 (build-2.log)  BUILD_EXIT=0
cd build/tests && ctest -R 'Wasm' --output-on-failure  (test-2.log)     EXIT=8
  6/7 passed; ControlWasmDevice FAILED  <- BASELINE, before any product change
```

RED, test added and no fix:

```
cmake --build build --target WasmAbiConformanceTest -- -j4 (build-3.log)       BUILD_EXIT=0
cd build/tests && ctest -R '^WasmAbiConformanceTest$' --output-on-failure
  (test-3-red.log)                                                            EXIT=8
  FAIL! abiVersionMismatchIsRefused '!loadWat(...)' returned FALSE. (accepted abi 0)
  FAIL! abiVersionRefusalLeavesTheSandboxUsable ... (abi 3 accepted)
```

GREEN, fix in place:

```
cmake --build build --target zene wasm_effect WasmSandboxTest WasmAbiConformanceTest
  WasmWorkerPoolTest WasmSandboxHostFuelTest ControlWasmRenderTest -- -j4
  (build-4.log)                                                               BUILD_EXIT=0
cd build/tests && ctest -R '^WasmAbiConformanceTest$' --output-on-failure
  (test-4-green.log)                                                          EXIT=0
cd build/tests && ctest -R 'Wasm' --output-on-failure (test-5-family.log)     EXIT=8
  6/7 passed; only ControlWasmDevice, same two checks as the baseline
```

Step 4b, the product patch reverted and restored (`fix.patch` holds the two product hunks only):

```
git diff -- src/wasm/WasmSandboxInternals.h src/wasm/WasmSandboxModules.cpp > logs/fix.patch
                                                                        DIFF_EXIT=0
git apply -R logs/fix.patch                                          REVERT_EXIT=0
cmake --build build --target WasmAbiConformanceTest -- -j4 (build-5-red.log)  BUILD_EXIT=0
cd build/tests && ctest -R '^WasmAbiConformanceTest$' --output-on-failure
  (test-6-red-proof.log)                                                      EXIT=8
  FAIL! abiVersionMismatchIsRefused '!loadWat(sandbox, wat, error)' returned FALSE. (accepted abi 0)
  FAIL! abiVersionRefusalLeavesTheSandboxUsable ... (abi 3 accepted)
git apply logs/fix.patch                                           REAPPLY_EXIT=0
cmake --build build --target zene wasm_effect WasmAbiConformanceTest WasmSandboxTest
  WasmWorkerPoolTest WasmSandboxHostFuelTest ControlWasmRenderTest -- -j4
  (build-6-green.log)                                                         BUILD_EXIT=0
cd build/tests && ctest -R '^WasmAbiConformanceTest$' --output-on-failure
  (test-7-green-proof.log)                                                    EXIT=0
cd build/tests && ctest -R 'Wasm' --output-on-failure (test-8-family-after-fix.log)  FAMILY_EXIT=8
  WasmSandboxTest, WasmAbiConformanceTest, WasmWorkerPoolTest, WasmSandboxHostFuelTest,
  ControlWasmRenderTest, ControlWasmSandbox all Passed; ControlWasmDevice Failed
```

Tests were run with `LD_LIBRARY_PATH=<that prefix>/lib` because the vendored `libwasmtime.so` has no
RUNPATH; that is a runner detail, not a source change.

Gate:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gate-1-feature-check.log
  (gate-1-feature-check.log)                                            GATE_EXIT=0
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
       no-tautology, doc-figures, complexity, file-length
  RESULT: PASS
```

## Self-check

- **The regression test fails with the product change reverted and passes with it.** RED
  `test-6-red-proof.log` EXIT=8 (assertions quoted above, taken after `git apply -R logs/fix.patch`,
  `REVERT_EXIT=0` and a rebuild `BUILD_EXIT=0`); GREEN `test-7-green-proof.log` EXIT=0 after
  `git apply logs/fix.patch` (`REAPPLY_EXIT=0`) and a rebuild. The first RED run before any fix
  (`test-3-red.log`) shows the same two assertions.
- **The test is deterministic.** No clock, sleep, thread or race: each case assembles a `.wat` module
  whose `abi` global is a literal (`abiGlobal`, `tests/src/wasm/WasmAbiConformanceTest.cpp:112`) and
  asserts the load result and the error text; the values are injected by the module itself.
- **The fix is at the cause and complete.** One check inside the single load function. Every caller was
  listed and checked: `WasmSandbox::loadModuleFile` -> `loadModuleBytes`
  (`WasmSandboxModules.cpp:148`), `WasmWorker.cpp:311` (+ re-instantiation `:435-438`),
  `WasmSandboxHost.cpp:139`, `WasmOfflineRender.cpp:78`, and the plugin's device path through the worker.
  `clampTuning` stays behind the check, so a refused module never contributes tuning.
- **No collateral damage.** No fixture or demo module in the tree exports `abi` (a tree-wide search for
  `export "abi"` found none), so every in-tree module loads exactly as before — `WasmSandboxTest`,
  `WasmWorkerPoolTest`, `WasmSandboxHostFuelTest`, `ControlWasmRenderTest` and `ControlWasmSandbox` all
  passed after the change (`test-8-family-after-fix.log`). Projects keep loading: the saved attribute is
  the module path, and a module that is refused now reports the existing "refused" status text on the
  device instead of being called. The check adds no limit to any other caller: it only rejects a declared
  version the host does not implement, which is the contract in `WasmAbi.h:32-34`.
- **ALREADY-FIXED / FALSE-POSITIVE**: not claimed; the verdict is FIXED with the code above.
- **Realtime, undo and commands.** `checkAbiVersion` runs in the load path only — `WasmWorker::drainOnLane()`
  (`WasmWorker.cpp:249-258`) on the pool's DSP lane thread, `WasmSandboxHost::load` on the control thread,
  and the offline renderer. `WasmWorker::submit()` and `collect()` (the audio-thread entry points) are
  untouched, and the new error string is built once per load, not per period. One `wasm.device_load` call
  remains one undo step; nothing new is recorded and no control command was added.

## Other findings (not fixed here)

- `ControlWasmDevice` (ctest #973) fails in this build **before and after** this change, with identical
  text (`test-2.log` vs `test-8-family-after-fix.log`, `diff` EXIT=0): it needs a second loadable
  `builtin` effect to test refusal (`tests/control-wasm-device.py:68-77`, `:107-108`), and the build's
  `plugin.list` reports only one (`wasm_effect`); every other effect is `ladspa`
  (`probe-1-plugin-list.log`, `other_loadable_builtin_effect=None`). The second failure is a consequence
  of that early return (one `control.undo` cannot reach the module load). Unrelated to ABI versions and
  out of scope for this cluster.
- The `abi` version is read only at load, so a module cannot change it later — the same "read once"
  policy `channels`/`latency` already have (`docs/WASM-EFFECT-ABI.md` §12 item 4).
