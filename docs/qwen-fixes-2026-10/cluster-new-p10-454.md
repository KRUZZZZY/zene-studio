ALREADY-FIXED

# cluster new-p10-454: huge module read without a limit (`WasmSandboxHost.cpp:48`)

## Verdict and evidence

**ALREADY-FIXED on this branch** (by cluster new-p16-259, report
`docs/qwen-fixes-2026-10/cluster-new-p16-259.md`, commit 786fba7e4b). Code read this session:

- `src/wasm/WasmSandboxHost.cpp:38-42`: `readWholeFile` no longer grows a vector to EOF. It
  delegates to `WasmSandbox::readModuleFile`. `decodeModule` (`:50-70`) calls it for both `.wasm` and `.wat`.
- `src/wasm/WasmSandboxModules.cpp:88-139`: `readModuleFile` opens with `std::ios::ate`, takes
  `tellg()`, and refuses a file over `abi::maxModuleBytes` (`:106-112`) **before** allocating.
  It refuses an empty file (`:113-117`), allocates exactly the file size once (`:121`), and turns
  `std::bad_alloc` into a typed error (`:132-137`).
- `src/wasm/WasmAbi.h:75`: `maxModuleBytes = 64 MiB`; documented at `docs/WASM-EFFECT-ABI.md:313`.
- `src/wasm/WasmSandboxModules.cpp:44-49`: `loadModuleBytes` applies the same cap to direct callers.
- Regression test already present: `tests/src/wasm/WasmSandboxTest.cpp:460`
  `loaderRejectsModuleFileOverSizeLimit` (64 MiB + 1 sparse file through `loadModuleFile` and
  through `WasmSandboxHost::load`), plus `loaderReportsAllocationFailure`.

Finding's "read in bounded chunks": a pre-checked exact-size single read is bounded by the 64 MiB cap
and needs no chunking, so no change is warranted. "WAT makes additional full-size copies": `decodeModule`
(`WasmSandboxHost.cpp:56-68`) holds bytes + text + assembled, but each is capped at 64 MiB by the
reader, so peak is bounded (~3x cap) and not an unbounded-memory defect. I left it unchanged.

## Not run this session (unverified)

I did not build or run `WasmSandboxTest`. The build tree has `WANT_WASM:BOOL=OFF` in
`build/CMakeCache.txt` and `third_party/wasmtime` is absent, so the target does not exist
(`ls build/tests/WasmSandboxTest` fails). Enabling it needs a network fetch plus a reconfigure of the
shared build tree. The verdict rests on the code references above and on the p16-259 report's recorded
RED (exit 8) / GREEN (exit 0) runs, which I did not reproduce. No product change was made, so no
RED/GREEN cycle applies.

## Delegation

None. No builds or edits were needed, and the checks were short reads I did myself.

## Other findings

None.
