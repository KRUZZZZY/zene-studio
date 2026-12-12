ALREADY-FIXED

Cluster new-p14-377: "`takeLog()` can race with replacement of the sandbox pointer" (`src/wasm/WasmWorker.cpp:476` historically).

## Verdict evidence

The bug was real in the historical code: `WasmWorker::takeLog()` guarded and dereferenced `m_sandbox` directly (`git show d67969060b^:src/wasm/WasmWorker.cpp`, old `takeLog()` body), while a pool lane replaced that `unique_ptr` in `loadModuleOnLane()` and `stop()` reset it. A control-thread log request overlapping initial loading or sample-rate re-instantiation could race on the pointer.

It is already fixed on this branch by commit `d67969060b` ("fix(wasm): close worker shutdown, log handoff and memory-growth races (clusters 2658, 4630, 3644)"), an ancestor of HEAD (`git merge-base --is-ancestor d67969060b HEAD` -> yes; HEAD is `be86a89e2f23dfaeef6f3a974ab828d89844673f`):

- `src/wasm/WasmWorker.cpp:551-556` — `takeLog()` now reads only the worker-owned snapshot: `return m_logs.take();`. It never touches `m_sandbox`. Comment at `:553-554`: "this reader never touches m_sandbox, which stop()/reload may replace."
- `src/wasm/WasmWorker.cpp:422-433` — `transferLogFromLane()` (lane-only) moves the sandbox's latest log into `m_logs` via `WasmLogBuffer::append` (`src/wasm/WasmWorker.h:248-251`, `src/wasm/WasmLogBuffer.h:35-43`; one atomic-flag attempt, bounded `abi::maxLogBytes` snapshot, added by `f4ccfd2d74`).
- Call sites of `transferLogFromLane()`: `loadModuleOnLane()` `src/wasm/WasmWorker.cpp:313` and `:318`, `processSlot()` `:392`.
- `stop()` resets `m_sandbox` only after the lane claim is released (`src/wasm/WasmWorker.cpp:100-110`, reset at `:134`); `start()` clears the snapshot (`:62`, `m_logs.clear()`), so a restart never inherits a replaced module's log.
- Header contract: `src/wasm/WasmWorker.h:216-219` and `:249-251` state the same invariant.

No control-thread dereference of `m_sandbox` remains (searched `m_sandbox` across `src/wasm/` this session: only lane-owned uses in `WasmWorker.cpp` and the separate single-threaded `WasmSandboxHost`).

Existing regression coverage for exactly this finding:

- `tests/src/wasm/WasmWorkerPoolTest.cpp:722-742` `testTakeLogSurvivesStopThroughTheLaneSnapshot`: logs from `process()`, calls `stop()` (destroying the sandbox), and still requires `"lane-log"`, with the next take empty. Comment at `:736-738`: "takeLog() must not dereference m_sandbox at all."
- `tests/src/wasm/WasmWorkerPoolTest.cpp:689-708` concurrent stress: a reader thread hammers `worker.takeLog()` while blocks run; every snapshot must be bounded and homogeneous, zero invalid.

## Commands run this session (with EXIT codes)

- `cmake --build build --target WasmWorkerPoolTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=2 (`make: *** No rule to make target 'WasmWorkerPoolTest'. Stop.`). This build tree has `WANT_WASM:BOOL=OFF` (`build/CMakeCache.txt`), so the wasm test target is not configured; `cmake -S . -B build -DWANT_WASM=ON` is refused by the lane guard ("bunny-guard: configuring is the parent's job", EXIT=97), so the test cannot be built or run in this worktree. The existing regression test is therefore verified by code inspection against the historical fix commit, not re-executed here.
- `cmake --build build --target zene -j4 > .../logs/build-zene-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (product builds clean on this branch).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0, all 8 gates PASS (see Self-check).
- `git log` / `git show d67969060b` / `git merge-base --is-ancestor` — inspected the fixing commit and the pre-fix `takeLog()` body.
- TSan is not available on this box (per brief: "Local TSan does not run on this box"); the race is absent by construction — the control thread never reads the pointer — which is why this is recorded as already-fixed by design rather than by a TSan run.

## Self-check

- Feature check (`feature_check.py`, EXIT=0): 8/8 PASS — `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity` (no new item), `file-length` (no new item). No product files changed, so no new complexity/file-length items.
- No new test was added: the tree already carries the deterministic regression for this exact race (`testTakeLogSurvivesStopThroughTheLaneSnapshot`, `tests/src/wasm/WasmWorkerPoolTest.cpp:722-742`), so adding a duplicate would prove nothing new. It could not be executed in this worktree because `WANT_WASM=OFF` and reconfiguration is guard-refused; that is stated above rather than claimed as a PASS. Red/green by revert was therefore not run — there is no product change to revert; the fix's own commit `d67969060b` is the evidence (pre-fix `takeLog()` dereferenced `m_sandbox`, post-fix it reads only `m_logs`).
- Determinism: the cited regression uses no wall-clock timing, sleeps or races — `stop()` completes (waiting out the lane claim, `src/wasm/WasmWorker.cpp:100-110`) before `takeLog()` is required to return `"lane-log"` then empty; ordering is by construction, and the concurrent stress at `:689-708` asserts snapshot boundedness/homogeneity only.
- Completeness: every `m_sandbox` use and every `takeLog`/`transferLogFromLane` call site was checked this session (`fff` exact-term search over `src/wasm/`): lane-owned uses only (`loadModuleOnLane` `:309-328`, `processSlot` via `transferLogFromLane` `:392`, `stop()` reset `:134` after claim release); no sibling path reintroduces a control-thread dereference. `WasmSandboxHost`'s own pointer is single-threaded and unrelated.
- No collateral change: no product code touched; `zene` rebuild EXIT=0. No audio-thread, undo, or control-command surface involved.
- Registration: no new/changed product files, so `tests/fork-sources.txt` / `tests/upstream-modifications.txt` unchanged; this report is the only added file.
