FIXED

# cluster new-p10-437 — WASM log text can be stale across calls

Verdict: **FIXED**. The finding is real: `takeLog()` did hand back an earlier call's text when a
later call logged nothing, and the documented contract says the text belongs to the most recent call.

## The finding, against the code

The finding points at the historical `src/wasm/WasmSandbox.cpp:561` and a field named `logSize`. Both
moved when the log handoff was reworked into `WasmLogBuffer` (`f4ccfd2d7`), but the defect did not:
the buffer is still emptied only when someone reads it.

- `src/wasm/WasmSandbox.cpp:256-259` — `takeLog()` is `m_impl->log.take()`.
- `src/wasm/WasmLogBuffer.h:45-58` — `take()` copies and zeroes `m_size`; nothing else zeroed it.
  `clear()` exists (`src/wasm/WasmLogBuffer.h:60-66`) but no call path called it.
- `src/wasm/WasmSandboxInternals.h:324-352` — `Impl::callWithFuel()` entered wasm without touching
  the buffer, so a call that logged nothing left the previous call's message in place.

The intended contract, stated in four places, is per call:

- `docs/WASM-EFFECT-ABI.md:298-299` — "the text is retrieved once by `takeLog()`, which then clears
  it ('text passed by the most recent call')".
- `src/wasm/WasmSandboxHost.h:138` — "Text the most recent call passed to host_log(); cleared on read."
- `src/core/ControlCommandsWasm.cpp:210-213` — "the log belongs to the most recent call".
- `src/core/ControlReversibilityTablePassive.cpp:425-427` — "the text belongs to the most recent call".

Before this commit, the sequence *call A logs → call B logs nothing → `takeLog()`* returned A's text,
which is exactly the "when" in the finding. Executed: `test-12.log` below.

## The fix

`src/wasm/WasmSandboxInternals.h:333-337` — one call to `log.clear()` immediately before
`wasmtime_func_call()`, after the fuel priming, so a call the embedder refuses (fuel error, which
cannot happen with fuel enabled) is not an invocation and does not touch the buffer.

This is the only funnel into wasm: `wasmtime_func_call` appears once in the tree
(`src/wasm/WasmSandboxInternals.h:339`), and `callProcess` (`src/wasm/WasmSandbox.cpp:104`),
`callI32` (`:133`) and `callVoid` (`:154`) all reach it through `callWithFuel`. The two loaders
(`loadModuleFile`/`loadModuleBytes`) instantiate rather than call, so a module's start-up banner is
still readable until the first call — unchanged.

`src/wasm/WasmSandbox.h:112-116` — the `takeLog()` comment now states the contract the code
implements ("empty if that call logged nothing ... text from an earlier call is never returned"),
instead of the ambiguous "latest host_log() text" that let the two readings coexist.

Realtime and concurrency: the sandbox is owner-thread only (`src/wasm/WasmSandbox.h:60-64`) and is
never touched by the audio thread. `clear()` is one `atomic_flag::test_and_set` plus one store
(`src/wasm/WasmLogBuffer.h:61-66`): no allocation, free, lock, wait, I/O or log line. The control
thread may `takeLog()` concurrently, and contention cannot leave stale text: `clear()` drops its
attempt, but the concurrent `take()` zeroes `m_size` before releasing the flag, and the call's own
`append()` runs after that release. Reasoned from the code; local TSan does not run on this box.

## Regression test

`tests/src/wasm/WasmAbiConformanceTest.cpp:516-530`, slot
`abiHostLogBelongsToTheMostRecentCall`, with its module and helpers at `:120-191`.

- Deterministic: the module logs only while a byte the host writes into its linear memory (offset
  1024) is non-zero, so a logging call and a silent call are driven by the host — no sleeps, no wall
  clock, no threads, no second module. The probe exports cannot log.
- Cases: (1) a `process()` call that logs nothing after one that logged; (2) the same across the other
  two entry points, `callVoid()` then `callI32()`; (3) a call that logs nothing and traps; (4) the
  normal path — the call that logged is reported once, and a second read is empty.

### Test matrix

| path | case | result |
| --- | --- | --- |
| normal | call logs, text read once | pass (new slot + existing `abiHostLogIsBoundedAndSafe`) |
| silent | `process()` logs nothing after a logging call | pass with fix, **fail** without it |
| sibling entry points | `callVoid()`, `callI32()` log nothing | pass with fix |
| failure | call traps without logging | pass with fix |
| exhaustion | fuel exhaustion traps; the budget is re-primed before the clear, so no invocation happens without a clear | existing `abiFuelExhaustionTraps` still passes |
| reconfiguration | reload path unchanged; the next call clears | reasoned: `loadModule*` does not call `callWithFuel` |
| audio thread | sandbox is owner-thread only; `clear()` allocates/locks/logs nothing | reasoned from `WasmSandbox.h:60-64`, `WasmLogBuffer.h:61-66` |
| platform | header-only change, C++20, no new API or Qt call; MSVC/Qt5 unaffected | reasoned: `WasmLogBuffer` is already header-only |

## Commands and exit codes

Every log is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-437.r1/logs`.

This lane's build tree is configured `-DWANT_WASM:BOOL=OFF` (`prepare.log` line 1;
`WASM DSP sandbox : Disabled`), so the registered targets do not exist here:

```
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -N -R 'Wasm'      → EXIT=0, "Total Tests: 0"   (test-6.log)
```

Following the accepted precedent (`docs/qwen-fixes-2026-10/cluster-5439.md`: "compiled and linked by
hand from the same sources, flags and objects the CMake target uses"),
`logs/handbuild/build.sh` compiles the registered target's own sources
(`tests/src/wasm/WasmAbiConformanceTest.cpp`, `src/wasm/WasmSandbox.cpp`,
`src/wasm/WasmSandboxModules.cpp`) with the target's defines (`LMMS_TESTING`,
`WASM_ABI_EXAMPLE_WAT=<worktree>/tests/data/wasm-effect-abi/softclip.wat`), moc for the `Q_OBJECT`,
and links wasmtime 48.0.1 from the sibling `zene-cachyos/third_party/wasmtime` install.

Harness check — the unmodified suite, before the test was added:

```
cd <logs>/handbuild && ./build.sh > ../build-1.log 2>&1; echo BUILD_EXIT=$?          → BUILD_EXIT=0
QT_QPA_PLATFORM=offscreen ./WasmAbiConformanceTest > ../test-1.log 2>&1; echo TEST_EXIT=$?
                                                                                    → TEST_EXIT=0 (15 passed)
```

RED / GREEN on the final test (product change reverted, then restored):

```
cd <worktree> && git diff -- src/wasm/WasmSandboxInternals.h src/wasm/WasmSandbox.h > <logs>/fix.patch
                                                                                    → DIFF_EXIT=0 (30 lines)
git apply -R <logs>/fix.patch                                                       → REVERT_EXIT=0
cd <logs>/handbuild && ./build.sh > ../build-10.log 2>&1; echo BUILD_EXIT=$?        → BUILD_EXIT=0
QT_QPA_PLATFORM=offscreen ./WasmAbiConformanceTest > ../test-12.log 2>&1; echo TEST_EXIT=$?
                                                                                    → TEST_EXIT=1
  FAIL! : ...::abiHostLogBelongsToTheMostRecentCall() 'silentProcessCallDropsEarlierText(sandbox)'
          returned FALSE. (a process() call that logged nothing returned the previous call's text)
  Totals: 15 passed, 1 failed, 0 skipped
cd <worktree> && git apply <logs>/fix.patch                                         → APPLY_EXIT=0
cd <logs>/handbuild && ./build.sh > ../build-11.log 2>&1; echo BUILD_EXIT=$?        → BUILD_EXIT=0
QT_QPA_PLATFORM=offscreen ./WasmAbiConformanceTest > ../test-13.log 2>&1; echo TEST_EXIT=$?
                                                                                    → TEST_EXIT=0 (16 passed)
```

The same pair had already been executed before the trap case was added (`build-8.log`/`test-10.log`
EXIT=1, `build-9.log`/`test-11.log` EXIT=0); the final pair above is the one that matches the
committed test source.

Product build and the command canary:

```
CCACHE_DISABLE=1 cmake --build build --target zene -- -j4 > <logs>/build-6.log 2>&1; echo EXIT=$?
                                                                                    → EXIT=0 ("Built target zene")
cd build/tests && QT_QPA_PLATFORM=offscreen ctest -R '^ControlCommandsSnapshot$' --output-on-failure
    > <logs>/test-8.log 2>&1; echo EXIT=$?                                          → EXIT=0 (Passed 4.36 s)
```

`zene` legitimately rebuilds nothing: `WANT_WASM=OFF` means no compiled target includes
`WasmSandbox.h`/`WasmSandboxInternals.h`; the wasm sources exist only under `IF(WANT_WASM)`
(`src/CMakeLists.txt:35,163,300-307`, `tests/CMakeLists.txt:6016`).

Gates (`feature_check.py`, final tree):

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/gate-2.log 2>&1
                                                                                    → EXIT=0
  PASS fork-sources | all-sources-reproduce | no-upstream-regression | check-namespace
  PASS no-tautology | doc-figures | complexity (no new item) | file-length (no new item)
  RESULT: PASS
```

Registration: `src/wasm/WasmSandbox.h` (`tests/fork-sources.txt:2603`) and
`src/wasm/WasmSandboxInternals.h` (`tests/fork-sources.txt:799`) are already listed fork files;
`tests/src/wasm/WasmAbiConformanceTest.cpp` is already in `tests/all-sources.txt:3846`. No list file
changed.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted: `git apply -R fix.patch` EXIT=0, build-10 EXIT=0, run EXIT=1 with the new slot failing
   (`test-12.log`). Restored: `git apply fix.patch` EXIT=0, build-11 EXIT=0, run EXIT=0 with 16/16
   (`test-13.log`).
2. **Deterministic, no timing.** The module's logging is gated by a host-written byte at linear-memory
   offset 1024 (`runProcessCall`, `WasmAbiConformanceTest.cpp:151-157`); the logged text is written by
   the host at `kScratch`. No sleeps, no wall clock, no threads, no polling. The probes and the trap
   export cannot log at all.
3. **Cause and completeness.** One clear at the single wasm entry funnel
   (`WasmSandboxInternals.h:337`), covering `callProcess`, `callI32`, `callVoid`. Siblings checked:
   `WasmSandboxHost::process` drains after each block (`WasmSandboxHost.cpp:255,267`),
   `WasmSandboxHost::takeLog` (`:271`), `WasmWorker::transferLogFromLane` (`WasmWorker.cpp:428`),
   `WasmWorker::takeLog` (`:551-555`), `wasm.get_state` (`ControlCommandsWasm.cpp:210-213`). None
   changed; each now sees the most recent call's text, which is what it documents.
4. **No collateral damage.** The 15 pre-existing conformance slots still pass (`test-13.log`); the
   `ControlCommandsSnapshot` canary passes (`test-8.log`), so no command id, schema or reversibility
   class moved; no project data, undo path or loader changed; no limit or check was added. The only
   behaviour that changes is the reported one. Modules that log on the call being read are unchanged:
   `gain_clip` logs on its first call which `WasmSandboxTest` reads immediately
   (`modules/wasm/demo/gain_clip.c:81-86`, `WasmSandboxTest.cpp:798`), `writeLoggingModule` logs on
   every call (`WasmWorkerPoolTest.cpp:214-232`), `softclip.wat` logs once per call
   (`tests/control-wasm-sandbox.py:350`).
5. **ALREADY-FIXED / FALSE-POSITIVE ask:** not applicable — the verdict is FIXED, the pre-fix failure
   was executed, and the contract citations are in "The finding, against the code".

Limitations, stated rather than implied: the other wasm test binaries (`WasmSandboxTest`,
`WasmWorkerPoolTest`) were not built here — their fixtures come from the `wasm-modules` target, which
does not exist with `WANT_WASM=OFF`; their log assertions were checked at source level (item 4). TSan
does not run on this box, so the concurrency argument in "The fix" is a design argument.

## Other findings

- `tests/src/wasm/WasmAbiConformanceTest.cpp:30-34` still says "IT HAS NEVER BEEN EXECUTED". Its
  sources now have been, by the hand build above; the registered target still has not, in this lane.
  Left alone: outside this fix.
- The sandbox still keeps a module's *load-time* (`start` function) log across a later reload of the
  same `WasmSandbox` instance. No call is involved, so it is outside this finding; not changed.
- The lane build tree is `WANT_WASM=OFF` by design, so `ctest` cannot run any wasm test here
  (`test-6.log`, 0 tests). A merge train configured with the wasmtime C API will run the same slot
  through the registered `WasmAbiConformanceTest` target.
