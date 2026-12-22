FIXED

## The bug (REAL)

`readExports` accepted any export *named* `process` whose kind is a function and never looked at its
type. The finding's `src/wasm/WasmSandbox.cpp:403-409` is historical: `readExports` moved into the
shared internals header, and it lives at `src/wasm/WasmSandboxInternals.h:270-290`:

```cpp
		wasmtime_extern_t processExport;
		if (exportGet(abi::processExport, processExport)
			&& processExport.kind == WASMTIME_EXTERN_FUNC)
		{
			process = processExport.of.func;   // type never checked
			hasProcess = true;
		}
```

The contract it should have enforced is fixed by the ABI itself: `abi::processExport` at
`src/wasm/WasmAbi.h:40-41` (`process(in_ptr, out_ptr, frames, sample_rate) -> i32`) and
`docs/WASM-EFFECT-ABI.md:57-63` (`process(in_offset: i32, out_offset: i32, frames: i32,
sample_rate: f32) -> i32`). Before this fix the document recorded the gap as current behaviour
(`docs/WASM-EFFECT-ABI.md:92-96`, "enforced implicitly, by wasmtime rejecting a call ... fails at
*call* time ... not at load time").

Consequence, all read in this session: the load returned success with `hasProcess() == true`, the
effect's worker treats that as ready (`src/wasm/WasmWorker.cpp:311` starts from the same
`loadModuleFile`), the first block goes through `WasmSandbox::callProcess`
(`src/wasm/WasmSandbox.cpp:104-134`), which passes four `wasmtime_val_t` arguments; wasmtime refuses
a mismatched arity/type, the `CallResult` is `Status::Error`, and `WasmWorker` quarantines the module
(`src/wasm/WasmWorker.cpp:388-402`: dry passthrough, `m_trapped++`, `State::Corrupted`).

## The fix

- `src/wasm/WasmSandboxInternals.h:249-265` — `hasAbiProcessType()` asks wasmtime for the exported
  function's type (`wasmtime_func_type`) and compares the four parameters with
  `(i32, i32, i32, f32)` and the result with one `i32`.
- `src/wasm/WasmSandboxInternals.h:282-287` — `readExports` refuses the load when the type does not
  match, with `module exports process() with a type other than (i32, i32, i32, f32) -> i32`, and
  leaves `hasProcess` false. The `functype` handle from `wasmtime_func_type` is owned, so it is
  deleted on both paths.
- `docs/WASM-EFFECT-ABI.md:92-98` — the section that described the call-time-only enforcement now
  describes the load-time check; `docs/WASM-EFFECT-ABI.md:257-258` narrows the `Error` bullet, since a
  wrongly typed `process` can no longer reach a call.

Nothing on the audio path changed: `readExports` runs once per load on the control/worker-lane
thread, inside `WasmSandbox::loadModuleBytes` (`src/wasm/WasmSandboxModules.cpp:83`). No allocation,
lock, wait or log was added to any per-period function, and no command was added.

## Callers and siblings checked

- Both loaders go through `readExports`: `WasmSandbox::loadModuleFile` (used by
  `WasmWorker::loadModuleOnLane`, `src/wasm/WasmWorker.cpp:311`, and `reinstantiate` at `:438`) and
  `WasmSandboxHost::load` (`src/wasm/WasmSandboxHost.cpp:139`, the `wasm.load` command). A refused
  load never replaces a working module: the host loads into a candidate sandbox
  (`WasmSandboxHost.cpp:138-146`) and `loadModuleBytes` resets the sandbox before compiling.
- Siblings `callI32` / `callVoid` (`src/wasm/WasmSandbox.cpp:139-176`) are unchanged on purpose: they
  report a per-call `Error` to their caller at the moment of the call and make no "ready" claim, so
  there is no load-then-fail gap to close there.
- Every committed fixture already exports the ABI type, so the new check rejects none of them:
  `modules/wasm/{abort,gain,latency,latency_trap,oob,spin}.wat` and
  `tests/data/wasm-effect-abi/{softclip.wat,probes/grow.wat,probes/mutable-channels.wat}` all declare
  `(param i32 i32 i32 f32) (result i32)`; `modules/wasm/{hello,probe}.wat` export no `process` and
  still load (asserted by the new test).

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | the ABI type `(i32,i32,i32,f32)->i32` still loads, `hasProcess()` true | `abiProcessSignatureIsValidated` (control block), `abiExampleDeclaresItsSurface` |
| failure | too few params; sample rate `i32`; offset `f32`; missing result; `i64` result — each refused, `hasProcess()` false, message names `process` | `abiProcessSignatureIsValidated` (five modules) |
| no false rejection | a probe module with `memory` and no `process` still loads | `abiProcessSignatureIsValidated` (second control block) |
| reconfiguration | after a refused load the same sandbox accepts a good module | `abiProcessSignatureIsValidated` (reuse block) |
| exhaustion | no counting or budget is involved in the change; the existing out-of-fuel trap test still passes | `abiFuelExhaustionTraps` (ran, passed) |
| audio thread | load-only change; per-period code untouched; whole wasm family re-run | `WasmSandboxTest`, `WasmWorkerPoolTest`, `WasmSandboxHostFuelTest` (ran, passed) |
| platform build | only wasmtime C API calls that exist in the pinned v48.0.1 headers (`wasmtime_func_type`, `wasm_functype_params/results`, `wasm_valtype_kind`, `wasm_functype_delete`); no platform-specific code | build of `WasmAbiConformanceTest`, `WasmSandboxTest`, `WasmWorkerPoolTest`, `WasmSandboxHostFuelTest`, `zene` |

The test is deterministic: modules are assembled from `.wat` text with the runtime's own parser and
loaded synchronously; there is no timing, sleep, thread or injected clock.

## Commands and exit codes (all from this session's logs)

The lane build tree was configured with `WANT_WASM:BOOL=OFF`, so none of the sandbox targets existed.
I provisioned the pinned wasmtime C API into the gitignored `third_party/wasmtime` (copied from the
pinned v48.0.1 tree named in `docs/luna-easy-fixes-2026-10-06/wasmtime-provisioning.md`) and
reconfigured, per that document:

```
bash /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-200.r1/logs/02-configure.sh
  -> CONFIGURE_EXIT=0        (task log 02-configure.log; "* WASM DSP sandbox : Enabled")
```

RED — test added, product code untouched:

```
cmake --build build --target WasmAbiConformanceTest -j4     -> BUILD_EXIT=0   (03-build-red.log)
cd build/tests && ctest -R 'WasmAbiConformanceTest' --output-on-failure
  -> TEST_EXIT=8        (04-test-red.log)
     FAIL! abiProcessSignatureIsValidated '!loadWat(...)' returned FALSE
     (accepted a wrongly typed process(): ...(param i32) (result i32)...)
```

GREEN — fix in place:

```
cmake --build build --target WasmAbiConformanceTest WasmSandboxTest WasmWorkerPoolTest \
      WasmSandboxHostFuelTest zene -j4                       -> BUILD_EXIT=0   (05-build-green.log)
cd build/tests && ctest -R 'WasmAbiConformanceTest|WasmSandboxTest|WasmWorkerPoolTest|WasmSandboxHostFuelTest' \
      --output-on-failure                                    -> TEST_EXIT=0    (06-test-green.log)
      WasmSandboxTest Passed, WasmAbiConformanceTest Passed, WasmWorkerPoolTest Passed,
      WasmSandboxHostFuelTest Passed — "100% tests passed out of 4"
```

4b — the test catches the bug (repeatable scripts, exit code is ctest's):

```
bash .../logs/10-proof-red.sh     # git apply -R logs/fix.patch, rebuild, run
  -> EXIT=8        (10-proof-red.log; GIT_APPLY_REVERSE_EXIT=0, BUILD_EXIT=0 in 07-4b-red.log)
bash .../logs/11-proof-green.sh   # git apply logs/fix.patch, rebuild, run
  -> EXIT=0        (11-proof-green.log; GIT_APPLY_EXIT=0, BUILD_EXIT=0 in 08-4b-green.log)
```

`logs/fix.patch` is `git diff -- src/wasm/WasmSandboxInternals.h` (50 lines). During the red runs
`git status` showed the test file alone, i.e. the product change really was absent.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
  fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS, check-namespace PASS,
  no-tautology PASS, doc-figures PASS, complexity PASS, file-length PASS
  RESULT: PASS   -> FEATURE_CHECK_EXIT=0      (09-feature-check.log)
```

Registration: `src/wasm/WasmSandboxInternals.h` is already a product fork file listed in
`tests/fork-sources.txt:767`, and `tests/src/wasm/WasmAbiConformanceTest.cpp` is already built and
registered inside `if(WANT_WASM)` in `tests/CMakeLists.txt:5515-5519`, so no list file changed.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `10-proof-red.sh` EXIT=8 (`FAIL! abiProcessSignatureIsValidated`). Restored: `11-proof-green.sh`
  EXIT=0. Both rebuilt `WasmAbiConformanceTest` first; each script's exit code is the ctest exit code.
- **The test is deterministic.** It assembles five `.wat` modules with `WasmSandbox::assembleWat` and
  loads them synchronously in one thread; no sleep, clock, thread or race. The only seam it needs is
  the runtime's own text parser. The exit codes above are from runs I made in this session.
- **The fix is at the cause and complete.** Cause: `readExports` never compared the function type.
  Callers: `loadModuleBytes` (both loaders), `WasmSandboxHost::load`, `WasmWorker::loadModuleOnLane`
  and `reinstantiate` — all refuse the module and report the error string; the effect's status cannot
  become ready because `hasProcess()` stays false. Siblings `callI32`/`callVoid` stay as they are
  (per-call errors, no ready claim). The document that stated the old behaviour was corrected in the
  same commit.
- **No collateral damage.** The check only refuses a `process` whose type is not the ABI's. Every
  committed fixture, the ABI example, and the three probe modules carry the ABI type or no `process`
  (listed above), so old projects and saved data load exactly as before; `hello`/`probe` still load
  with `hasProcess() == false`. No limit was added to any other caller.
- **Verdict is not ALREADY-FIXED / FALSE-POSITIVE.** The commit that fixes it is this one;
  `src/wasm/WasmSandboxInternals.h:256-269` before this commit contained no type check (see the
  patch in `logs/fix.patch`).
- **No audio-thread work.** The added code runs in `loadModuleBytes` only. `WasmWorker::processSlot`
  and `WasmSandbox::callProcess` are unchanged, and the whole wasm test family still passes.

## Other findings

- `docs/WASM-EFFECT-ABI.md:380-387` still says the conformance suite and the example "have not been
  executed ... on the reference box". On this box, with wasmtime provisioned, both the sandbox test
  targets and the conformance suite were built and run in this session. The statement is about the
  reference box, so I left it alone; it is stale relative to
  `docs/KNOWN-LIMITATIONS.md:664-691`, which already records the runnable configuration.
- The lane build tree carried `WANT_WASM:BOOL=OFF`, so before this session no wasm target existed in
  it. I enabled it for this worktree only (gitignored `third_party/wasmtime`); nothing about that is
  committed.
