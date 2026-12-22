FIXED

# cluster new-p21-231: Lv2Proc destroys its ports before joining the worker thread

## Verdict

REAL, and fixed at the cause in `Lv2Proc::shutdownPlugin()`.

## Evidence

- `include/Lv2Proc.h:209-213`: `m_worker` is declared before `m_workLock` and `m_ports`. C++ destroys members in reverse declaration order, so `m_ports` and then `m_workLock` were destroyed before `m_worker`'s destructor joined the worker thread.
- `src/core/lv2/Lv2Proc.cpp:216`: `~Lv2Proc()` calls `shutdownPlugin()` in the destructor body, i.e. before any member is destroyed.
- `src/core/lv2/Lv2Proc.cpp:516-533` (before the fix): `shutdownPlugin()` called `lilv_instance_deactivate()` and `lilv_instance_free()` while the worker thread could still be running the plug-in's `work()`.
- `src/core/lv2/Lv2Worker.cpp:152-157`: `~Lv2Worker()` sets `m_exit`, posts `m_sem` and joins `m_thread` - the join that came too late.
- `src/core/lv2/Lv2Worker.cpp:190-213`: the worker thread calls `m_interface->work(m_handle, ...)`; `m_handle` is the plug-in instance handle (`Lv2Proc.cpp:484`), and a plug-in's `work()` may touch the instance and the port buffers `connectPort()` gave it. Freeing either under it is a use-after-free.
- The same window existed on the reload path: `Lv2ProcSuspender` (`Lv2Proc.cpp:183-199`) calls `shutdownPlugin()` and then `initPlugin()`.

## Fix

`src/core/lv2/Lv2Proc.cpp:516-533`: `shutdownPlugin()` now starts with `m_worker.reset()`, which destroys `Lv2Worker` and joins its thread before the instance is deactivated/freed. `initPlugin()` re-creates the worker through `initPluginSpecificFeatures()` (`Lv2Proc.cpp:575-584`), so reload keeps its behaviour. This covers both callers (destructor and reload) and makes the later member destruction order harmless.

Test seams (only under `LMMS_TESTING`, `include/Lv2Proc.h:271-281`): `startWorkerForTest()` starts the worker a worker-enabled plug-in would get, `hasWorkerForTest()` checks it exists, and `workerAliveAtInstanceFreeForTest` records whether a worker was still alive immediately before `lilv_instance_free()`. The record is taken after the join, so a missing join reads as `true` and fails the test.

## Regression test

`tests/src/core/Lv2MidiHandoffTest.cpp`, slot `workerIsJoinedBeforeInstanceIsFreed()` (helper `checkWorkerTeardown()`).

It drives the production `Lv2Proc` of the LV2 fixture instrument, starts a worker through the seam, and checks the invariant on both paths: `reload()` and track removal (destruction). Without the join the recorded value at instance-free time is `true`; with it, `false`. On code without the seam the test calls `QFAIL` instead of silently passing. There is no thread in flight and no timing: the worker is idle and the observation is taken synchronously at the free point.

## Commands run and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-231.r1/logs/`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target Lv2MidiHandoffTest -j4` | 0 | `build-1.log` |
| 2 | `ctest -R Lv2MidiHandoffTest --output-on-failure` (from `build/tests`) | 0 | `test-1.log` |
| 3 | `cmake --build build --target Lv2MidiHandoffTest -j4` (after the final test shape) | 0 | `build-2.log` |
| 4 | `ctest -R Lv2MidiHandoffTest --output-on-failure` | 0 | `test-2.log` |
| 5 | `git diff -- include/Lv2Proc.h src/core/lv2/Lv2Proc.cpp > .../fix.patch` | 0 | `fix.patch` (42 lines) |
| 6 | `git apply -R .../fix.patch` | 0 | - |
| 7 | `cmake --build build --target Lv2MidiHandoffTest -j4` (fix reverted) | 0 | `build-3.log` |
| 8 | `ctest -R Lv2MidiHandoffTest --output-on-failure` (fix reverted) | **8** | `test-3-red.log`: `FAIL! : ...workerIsJoinedBeforeInstanceIsFreed() Lv2Proc frees its instance and ports without joining the worker first: cluster new-p21-231` |
| 9 | `git apply .../fix.patch` | 0 | - |
| 10 | `cmake --build build --target Lv2MidiHandoffTest -j4` (fix restored) | 0 | `build-4.log` |
| 11 | `ctest -R Lv2MidiHandoffTest --output-on-failure` (fix restored) | 0 | `test-4-green.log` |
| 12 | `cmake --build build --target Lv2MidiHandoffTest Lv2StateTest Lv2ViewBaseLifetimeTest Lv2InstrumentKeyRegressionTest -j4` | **2** | `build-5-lv2-family.log`: the last name is a ctest name, not a target (`No rule to make target`); the other three built |
| 13 | `cmake --build build --target ControlDeviceCatalogueTest -j4` | 0 | `build-6-catalogue.log` |
| 14 | `ctest -R Lv2 --output-on-failure` | 0 | `test-5-lv2-family.log`: 4/4 passed (`Lv2StateTest`, `Lv2MidiHandoffTest`, `Lv2ViewBaseLifetimeTest`, `Lv2InstrumentKeyRegressionTest`) |
| 15 | `cmake --build build --target zene -j4` | 0 | `build-7-zene.log` |
| 16 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: `RESULT: PASS` |

## Self-check

1. **Regression test RED/GREEN.** With the product hunks reverted (`git apply -R`, EXIT 0) and rebuilt (EXIT 0), `ctest -R Lv2MidiHandoffTest` exited 8 with the `QFAIL` at `Lv2MidiHandoffTest.cpp:303`. With the fix restored (`git apply`, EXIT 0) and rebuilt (EXIT 0), the same command exited 0. Logs: `test-3-red.log`, `test-4-green.log`.
2. **Deterministic.** No sleeps, wall-clock timing or in-flight work. The test uses the `LMMS_TESTING` seam (`startWorkerForTest`, `hasWorkerForTest`) and a synchronous record (`workerAliveAtInstanceFreeForTest`) taken immediately before `lilv_instance_free()`; the worker is idle, so the only thing measured is whether it was joined first.
3. **Cause and completeness.** The join is in `shutdownPlugin()`, the one place both callers pass through: `~Lv2Proc()` (`Lv2Proc.cpp:216`) and `Lv2ProcSuspender`/`reload()` (`Lv2Proc.cpp:183-199`, `:221`). `initPlugin()` re-creates the worker via `initPluginSpecificFeatures()` (`:575-584`). Both paths are driven by the test (reload and destruction). No other caller of `shutdownPlugin()` exists (searched the tree with fff).
4. **No collateral damage.** No save/load format, project data, limit, command, undo step or audio-thread code changed. `shutdownPlugin()` is control-thread code; the join/allocate-free work already existed when the worker was destroyed, and now happens earlier. The test seams exist only under `LMMS_TESTING`, so production builds are unchanged except for the join. The full Lv2 ctest family (4 tests) still passes.
5. **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED; the pre-fix code and the RED run show the defect.
