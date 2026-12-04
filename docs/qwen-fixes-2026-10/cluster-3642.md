FIXED

3642: FIXED

# Cluster 3642 — Pool block statistics undercount queued blocks

## Verdict: REAL, fixed at the cause

`WasmWorkerPool::drainOnce()` incremented the pool's `blocks` counter by **one per
worker pass**, while `WasmWorker::drainOnLane()` runs **every** block queued for
that worker in that one pass. The documented contract and the user-visible help
text both say `blocks` is the number of queued *blocks* processed, so the counter
reported drain activity instead.

Evidence, read this session:

- `src/wasm/WasmWorkerPool.cpp:217-222` (before the fix) — one `m_blocks.fetch_add(1)`
  for the whole worker, guarded only by `workerDidWork`.
- `src/wasm/WasmWorker.cpp:265-298` — `while (m_commands.pop(index))` runs every
  queued block and bumps `m_processed` once per block (`:297`).
- `src/wasm/WasmWorkerPool.h:100-103` — "`blocks` is the number of queued blocks
  the lanes processed".
- `src/core/ControlCommandsWasmRender.cpp:157` (`wasm.pool` → `blocks`) and its
  help text at `:304-305` — "how many lane passes found work, how many queued
  blocks the lanes processed".

So a single drain of a full slot set (4 blocks) reported `blocks += 1`, and a
pass that only loaded a module reported `blocks += 1` for a block that never
existed. Both were measured red before the fix (below).

## The fix

`src/wasm/WasmWorkerPool.cpp:217-231`: the lane reads the worker's own
processed-block counter before and after the drain and adds **that difference**
to `m_blocks`. The worker's counter is exactly the block count, and the lane
holds the claim across both reads, so nothing else can advance it in between.
A pass that only loads (or fails to load) a module processed no block and now
adds nothing.

`didWork` still means "this pass had work" (`m_lanePasses` is unchanged), so the
pass counter and the block counter keep their separate, documented meanings.

## The regression test

`tests/src/wasm/WasmWorkerPoolTest.cpp` (registered target `WasmWorkerPoolTest`):

- `testPoolCountsEveryQueuedBlockOfOneDrain()` (`:367`) — one local pool with its
  lanes shut down, one hand-registered worker, the module loaded by one
  `drainOnce(0)`, then `WasmWorker::slotCount` (4) blocks queued before the next
  pass. Asserts `worker.processedBlocks() == 4`, `lanePasses` +1 (**one** pass)
  and `blocks` +4 (**every** block). Before the fix `blocks` moved by 1.
- `testPoolCountsNoBlockForALoadOnlyPass()` (`:397`) — a worker whose module path
  does not exist: the pass runs and fails the load, `blocks` must stay 0, and a
  following pass that finds nothing must add nothing either. Before the fix
  `blocks` was already 1 after the load pass.

Helper `queueBlocks()` (`:217`) submits the blocks synchronously at the worker's
own default rate, so no re-instantiation happens inside the measured drain.

## Commands and exit codes (this session, logs in the run's log folder)

Build tree reality of this lane (parent-configured, `WANT_WASM:BOOL=OFF`):

```
cmake -S . -B build-wasm -DWANT_QT6=ON -DBUILD_TESTING=ON -DWANT_WASM=ON \
      -DWASMTIME_ROOT=$PWD/third_party/wasmtime ...
EXIT=97   bunny-guard: configuring is the parent's job; the lane build tree is
          already configured. Use 'cmake --build build --target <t>'.

cmake -S . -B build -DWANT_WASM=ON -DWASMTIME_ROOT=$PWD/third_party/wasmtime
EXIT=97   same refusal (configure-2.log)

cd build && cmake --build . --target WasmWorkerPoolTest
EXIT=2    make: *** No rule to make target 'WasmWorkerPoolTest'.  Stop.
          (the target is inside `if(WANT_WASM)` at tests/CMakeLists.txt:6016)
```

Provisioning and the build of the registered target's own sources:

```
bash scripts/fetch-wasmtime.sh
EXIT=0    wasmtime-v48.0.1-x86_64-linux-c-api.tar.xz: OK
          installed at <worktree>/third_party/wasmtime (gitignored)

bash <logs>/wasm-test-build.sh          # g++ build of exactly the sources,
EXIT=0                                  # includes, defines and libraries that
                                        # tests/CMakeLists.txt:6101-6142 lists
```

RED — the product change reverted, rebuilt, run:

```
git diff -- src/wasm/WasmWorkerPool.cpp > <logs>/fix.patch        EXIT=0
git apply -R <logs>/fix.patch                                     EXIT=0
bash <logs>/wasm-test-build.sh > <logs>/build-11-red.log 2>&1     EXIT=0
cd build-wasm && ./WasmWorkerPoolTest testPoolCountsEveryQueuedBlockOfOneDrain \
                                     testPoolCountsNoBlockForALoadOnlyPass
EXIT=2
  FAIL!  testPoolCountsEveryQueuedBlockOfOneDrain()
     Actual   (after.blocks - before.blocks)                     : 1
     Expected (static_cast<std::uint64_t>(WasmWorker::slotCount)): 4
  FAIL!  testPoolCountsNoBlockForALoadOnlyPass()
     Actual   (pool.stats().blocks): 1
     Expected (std::uint64_t{0})   : 0
  Totals: 2 passed, 2 failed, 0 skipped
```

GREEN — restored, rebuilt, whole family run:

```
git apply <logs>/fix.patch                                        EXIT=0
bash <logs>/wasm-test-build.sh > <logs>/build-12-green.log 2>&1   EXIT=0
cd build-wasm && ./WasmWorkerPoolTest                             EXIT=0
  Totals: 24 passed, 0 failed, 0 skipped, 0 blacklisted
  PASS   testPoolCountsEveryQueuedBlockOfOneDrain()
  PASS   testPoolCountsNoBlockForALoadOnlyPass()
```

The first RED run, made before any product change existed, is the same result:
`./WasmWorkerPoolTest testPoolCounts… testPoolCounts…` EXIT=2,
`Actual 1 / Expected 4` (`test-5-red.log`).

Gates:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
EXIT=0    PASS fork-sources, all-sources-reproduce, no-upstream-regression,
          check-namespace, no-tautology, doc-figures, complexity, file-length
          (complexity and file-length: "no new item in your files")
```

## Self-check

- **The regression test fails with the product change reverted and passes with
  it.** Exit codes above, from runs I made this session: RED `EXIT=2` (two
  failures, quoted values), GREEN `EXIT=0` (24/24 in the family). The same
  assertions were red before the fix existed (`test-5-red.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** Both
  tests build a local `WasmWorkerPool`, call `pool.shutdown()` (no lane threads
  are left), register one worker by hand through the existing friend seam and
  drive `drainOnce(0)` on the test thread. Blocks are queued synchronously
  (`WasmWorker::submit`, 4 of 4 slots) before the measured pass; there is no
  second thread, no timer, no sleep and no polling. The failure case uses a
  `QTemporaryDir` whose `missing.wasm` provably does not exist.
- **The fix is at the cause and complete; callers and siblings checked.**
  `drainOnLane()` has exactly one caller (`WasmWorkerPool.cpp:225`, plus the
  declaration and comments in `WasmWorker.h:150,212,228`). `blocks` has one
  consumer chain: `stats()` → `wasm.pool` (`ControlCommandsWasmRender.cpp:157`);
  its help text (`:304-305`) and the header contract (`WasmWorkerPool.h:102`)
  both say "queued blocks processed", which is what the code now does. The
  sibling counters keep their meanings: `lanePasses` is still one per pass that
  found work (`:232`), `wakeups`/`wakesSuppressed`/`parks` are per call. The
  worker's own `processedBlocks()`/`waitForIdle()` semantics are untouched.
- **No collateral damage.** No save format, project data, model, command or
  registry entry changed: the counter is process-wide diagnostics that is never
  reset (before and after). No limit or check was added, so no other caller can
  be rejected. The load-only and failed-load passes now add 0 instead of 1,
  which is the reported undercount seen from the other side and is covered by
  the second test.
- **Realtime.** `drainOnce()` runs on a pool lane (or, in the test, the test
  thread) — never on the audio thread. The added code is two relaxed atomic
  loads of the worker's counter and one relaxed `fetch_add`; no allocation, no
  lock, no wait, no logging, no I/O. The audio-thread entry points
  (`WasmWorker::submit()`/`collect()`, `WasmWorkerPool::notifyWork()`) were not
  touched.
- **Undo and commands.** No undo step and no control command was added or
  changed; `wasm.pool` is a read-only row whose fields did not change.
- **Registration and gates.** No new product file. `src/wasm/WasmWorkerPool.cpp`
  is already registered in `tests/fork-sources.txt:2609`; the test file is
  already registered in `tests/upstream-modifications.txt:2301`. The full gate
  table passes (`EXIT=0` above).
- **Portability.** C++20 only; the one new include is `QTemporaryDir` (Qt 5.15
  and MSVC safe); no platform-specific API, no absolute-path assumption in the
  test (the missing module lives in a `QTemporaryDir`).
- **Verdict is FIXED, not ALREADY-FIXED or FALSE-POSITIVE**, so the fifth ASK
  (evidence for a not-real verdict) does not apply. For the record, the pre-fix
  code is quoted at the top: `src/wasm/WasmWorkerPool.cpp:217-222` added 1 per
  worker pass while `src/wasm/WasmWorker.cpp:265-297` ran every queued block,
  against the contract at `src/wasm/WasmWorkerPool.h:102-103` — and the red run
  measured it (1 counted for 4 processed).
- **Pre-submit check.**
  `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> 3642`
  → `EXIT=0`, `RESULT: PASS - submit`, with every mechanical item PASS
  (commits on the branch, working tree clean, report, tests changed, gates).
  The five ASK items are answered by the bullets above.

## What could not be run here, and why

This lane's build tree is parent-configured with `-DWANT_WASM:BOOL=OFF`
(`build/CMakeCache.txt:WANT_WASM:BOOL=OFF`, `prepare.log`), so
`tests/CMakeLists.txt`'s `if(WANT_WASM)` never defines `WasmWorkerPoolTest`, and
lane-side configure is refused by the harness (`EXIT=97`, quoted above). The
test binary above is therefore built with `g++` from exactly the sources,
defines, include paths and libraries that target lists, and run directly; the
`ctest` wrapper and the full `zene` product build (which also compiles out all
of `src/wasm`) could not be used. The product change is one `.cpp` the
configured tree does not compile, so no other target is affected by it.

## Other findings

- The WASM test family (`WasmWorkerPoolTest`, `WasmSandboxTest`,
  `WasmAbiConformanceTest`, `ControlWasmRenderTest`) is unbuildable in this
  lane for the reason above. `README.md:180-181` records that CI provisions no
  wasmtime either, so those tests only run in a tree someone configured with
  `WANT_WASM=ON`.
- `WasmWorker::submit()` requires the audio endpoints to be open; a
  hand-registered test worker must call `openAudioEndpoints()` (as the new test
  does). The existing `testEveryLaneCanReachTheOnlyRegisteredWorker` does not
  submit, so this was not visible before.
