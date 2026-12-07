ALREADY-FIXED

# cluster 4628: stopping a worker can race a lane into use-after-free

## Verdict and evidence

**ALREADY-FIXED on this branch.** The finding's mechanism was: a lane loads the
raw `WasmWorker*` in `drainOnce`, has not yet claimed it, `stop()` removes the
worker, sees `m_laneClaimed == false`, and destroys the worker/sandbox under
the lane. The pool-side lifetime guard the finding proposes is already in
place, landed in commit `e481ddf9df` ("fix(wasm): quiesce worker access and
refresh grown memory (cluster 2658)"), an ancestor of this branch's HEAD
(`git merge-base --is-ancestor e481ddf9df HEAD` exit 0 this session). Code
read this session:

- `src/wasm/WasmWorkerPool.cpp:182-189`: `acquireWorker(slot)` increments the
  per-slot reader count `m_workerReaders[slot]` with `memory_order_seq_cst`
  **before** loading `m_workers[slot]` (also seq_cst). A non-null result is
  always returned with the pin held.
- `src/wasm/WasmWorkerPool.cpp:210-224`: `drainOnce` holds that pin through
  `claimForLane()` (`:212`) and `drainOnLane()` (`:217`); the claim-failure
  path releases it (`:214`), the success path releases it after the drain
  (`:224`). So the exact window in the finding — pointer loaded, claim not
  yet made — is pinned.
- `src/wasm/WasmWorkerPool.cpp:173-177`: the sibling reader,
  `hasPendingWork()`, uses the same acquire/release pair around
  `worker->hasPendingWork()`.
- `src/wasm/WasmWorkerPool.cpp:118-148`: `removeWorker` unpublishes the slot
  with a seq_cst store (`:124`), then waits for `m_workerReaders[i] == 0`
  (`:142-145`) before returning. In seq_cst order: a reader that incremented
  before the unpublish is seen by the wait until it releases (after claim and
  drain); a reader that increments after the unpublish loads `nullptr` (or a
  later re-registered worker, which is alive and pinned for its own removal).
- `src/wasm/WasmWorker.cpp:94-142`: `stop()` calls `removeWorker(this)` at
  `:102` **before** the `m_laneClaimed` wait (`:106-109`) and before
  `m_sandbox.reset()` (`:134`). The destructor (`:53-56`) stops through the
  same path, so neither the sandbox nor the worker object can be freed while
  a lane holds a loaded pointer between load and claim.
- No other product reader dereferences a loaded pool pointer: searching
  `m_workers`/`acquireWorker`/`claimForLane` under `src/wasm/` this session
  shows dereferencing loads only via `acquireWorker`; `addWorker`
  (`WasmWorkerPool.cpp:98-116`) only publishes, and `removeWorker`'s scan
  (`:123`) and shrink scan (`:132`) only compare pointer values.

## Regression test (already present, executed this session)

`tests/src/wasm/WasmWorkerPoolTest.cpp:536-576`,
`testRemovalWaitsForLoadedWorkerReaders`: the test pins a registered worker
with `acquireWorker(slot)` itself (`:551`), starts `removeWorker` on another
thread, and asserts the removal has **not** completed while the pin is held
(`:573`), then completes after `releaseWorker` (`:566-568`). Local TSan does
not run on this box (per brief), so the race argument above is by design
(seq_cst pin + grace wait), and the test covers the load-before-claim window
by holding the pin across the removal attempt.

This build tree has `WANT_WASM:BOOL=OFF` (`build/CMakeCache.txt`), so the
`WasmWorkerPoolTest` ctest target does not exist here, and the lane guard
refuses a reconfigure ("configuring is the parent's job", configure exit 97,
log `01-configure-wasm.log`). I therefore built the test manually with the
exact source list and defines of `tests/CMakeLists.txt:6101-6142` (pool,
worker, sandbox, offline render, `AudioWorkerWake`, the three CrashReporter
units on Linux), Qt 6.12 moc at `/usr/lib/qt6/moc`, the pinned wasmtime
48.0.1 C API fetched into this worktree by `scripts/fetch-wasmtime.sh`, and
`gain.wasm` assembled with the in-tree `tools/wasm/wat2wasm.cpp`. This is a
deviation from "run ctest from build/tests" forced by the missing target;
the compiled test binary and sources are the product/test files verbatim.

RED/GREEN proof that the test detects this bug (the guard is already
committed, so the "reversal" was a temporary local break, restored
byte-identical — `git diff` empty afterwards):

| Step | Command (full text in logs) | Exit |
|---|---|---|
| Fetch pinned wasmtime | `sh scripts/fetch-wasmtime.sh > logs/fetch-wasmtime-1.log 2>&1` | 0 |
| Configure attempt (refused by lane guard) | `cmake -S . -B build-wasm/build -DWANT_WASM=ON > logs/01-configure-wasm.log 2>&1` | 97 |
| Build `wat2wasm`, assemble `gain.wasm` | logs `02-wat2wasm-build.log`, `03-assemble-gain.log` | 0, 0 |
| moc with Qt5 `/usr/bin/moc` then Qt6 `/usr/lib/qt6/moc` | logs `04-moc.log`, `06-moc-qt6.log` (first build attempt log `05-...` exit 1: Qt5 moc output; log `08-...` exit 1: PIE copy-relocation, fixed by `-fPIC`) | 0 |
| Build test binary, guard present | `g++ -std=c++20 -O1 -fPIC -DLMMS_TESTING ... -o $S/WasmWorkerPoolTest ... > logs/09-build-pooltest-green.log 2>&1` | 0 |
| GREEN, single test | `QT_QPA_PLATFORM=offscreen $S/WasmWorkerPoolTest testRemovalWaitsForLoadedWorkerReaders > logs/10-test-removal-green.log 2>&1` | 0 |
| RED: grace-wait loop in `removeWorker` temporarily removed, rebuild | logs `11-build-pooltest-red.log` | 0 |
| RED run | same test command `> logs/12-test-removal-red.log 2>&1` | **1** — `FAIL! ... '!removedWhileReaderHeld' returned FALSE. (removeWorker returned while a lane still held its raw worker pointer)` at `WasmWorkerPoolTest.cpp:573` |
| Restore loop via edit; `git diff --stat` + `git status --porcelain` both empty | — | 0 |
| Rebuild restored, full `WasmWorkerPoolTest` suite | logs `13-build-pooltest-green2.log`, `14-test-pooltest-full-green.log`: 22 passed, 0 failed (incl. `testRemovalWaitsForLoadedWorkerReaders`, `testEntryRacesWithStopWithoutPostStopEndpointUse`, `testStopWaitsForAudioEndpointsToQuiesce`) | 0 |
| Rebuild host | `cmake --build build --target zene -j4 > logs/15-build-zene.log 2>&1` | 0 |
| Feature gates | `python3 .../feature_check.py <worktree> > logs/16-feature-check.log 2>&1` — RESULT: PASS (all 8 gates) | 0 |

No product change is made by this cluster: the final tree's
`src/wasm/WasmWorkerPool.cpp` is byte-identical to HEAD before this report
(temporary break fully restored, verified by empty `git diff`).

## Self-check

1. **Regression test fails with the product change reverted / passes with
   it:** there is no new product change — the fix is already committed
   (`e481ddf9df`). The existing regression test
   `testRemovalWaitsForLoadedWorkerReaders` was run both ways this session:
   with the `removeWorker` grace-wait temporarily removed it FAILS (exit 1,
   assertion at `WasmWorkerPoolTest.cpp:573`, log `12-test-removal-red.log`);
   restored, it PASSES (exit 0, log `10-test-removal-green.log`), and the
   full suite passes (exit 0, log `14-test-pooltest-full-green.log`).
2. **Deterministic:** the test itself holds the `acquireWorker` pin before
   starting the remover thread, so while the pin is held a correct
   `removeWorker` cannot return on any schedule; the synchronisation seam is
   the pin API, not a sleep on the lane side. (The pre-existing test uses a
   bounded 250 ms negative wait at `:565`; my RED run failed in 1 ms and the
   GREEN runs are schedule-independent.) I added no sleeps, timestamps or
   races; no product code changed.
3. **Cause and completeness:** the pin covers both dereferencing readers
   (`drainOnce` load→claim→drain, `hasPendingWork`), both release paths in
   `drainOnce` (claim-fail and drained), and `stop()` orders removal before
   the claim wait and sandbox reset. `removeWorker`'s scan/shrink only
   compare pointer values. One unrelated observation is listed under
   "Other findings" and deliberately not fixed here.
4. **No collateral damage:** no product or test file changed in the final
   commit (report only); `zene` rebuilds (exit 0, log `15-build-zene.log`);
   the full pool suite passes (22/22, exit 0); no data formats, limits or
   commands touched, so old projects/saved data are unaffected. Realtime:
   nothing added anywhere; the existing pin is seq_cst atomic increments on
   lane threads only, never the audio thread (`submit`/`collect` untouched).
   Undo/commands: not applicable, no command change.
5. **ALREADY-FIXED evidence:** `src/wasm/WasmWorkerPool.cpp:124,142-145`
   (unpublish-then-wait), `:182-189` (pin before load), `:210-224` (pin held
   through claim and drain), `src/wasm/WasmWorker.cpp:102,134` (removal
   before claim-wait and sandbox reset); fix commit `e481ddf9df` is an
   ancestor of HEAD (merge-base check exit 0).

## Other findings

- (Reading only, not reproduced, not this bug) `WasmWorkerPool::addWorker`
  (`src/wasm/WasmWorkerPool.cpp:108`) sets `m_workerCount = i + 1` for the
  first free slot `i`. If a hole exists below a still-registered worker in a
  higher slot, adding into the hole shrinks the scanned prefix below that
  worker, so lanes would not visit it until a later add/remove changes the
  count. That is a possible starvation issue in a different path; I did not
  change it in this cluster.
