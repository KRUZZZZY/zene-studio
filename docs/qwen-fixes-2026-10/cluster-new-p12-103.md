FIXED

# cluster new-p12-103: extreme hardware-insert latency from a project file

## Verdict and evidence

REAL, but narrower than the finding states.

- The finding's "excessive delay storage or invalid internal indexing" is **not real**. The dry delay line already clamps: `LatencyCompensation::setDelayFrames` (`src/core/LatencyCompensation.cpp:44-55`) limits to `MaxFrames` (16384), and `effectiveDelay` (`:64-80`) limits it again to the ring room. The ring is fixed-size (`:37`).
- The real defect is the **reported latency**. `HardwareInsert::latencyFrames()` (`src/core/HardwareInsert.cpp:168`) returned the loaded `latencyOverride` (or `measured`) unbounded. `HardwareInsert::load` (`:419-420`) accepted any int, so `latency="2147483647"` loaded as-is (the red run shows `settings().latencyOverride` = 2147483647).
- That figure is consumed by `hardwareio::insertLatency` (`src/core/HardwareIo.cpp:249-252`). It feeds the PDC sum in `Mixer::resolveLatency` (`src/core/Mixer.cpp:2296-2301`): `input + fxChain + postInserts + insertLatency - offset` in plain `int`, so INT_MAX can overflow (signed overflow on the per-period latency recompute). It is also published in `control` replies (`ControlCommandsRenderRealtime.cpp:92`, `ControlMixerSupport.cpp:166`, `ControlHardwareIoSupport.cpp:98`).
- Contract: the control command already rejects `latency_frames > LatencyCompensation::MaxFrames` (`src/core/ControlCommandsHardwareInsert.cpp:82`), and `DeviceOptions` clamps its loaded latency to `MaxLatencyOverride` (`src/core/DeviceOptions.cpp:117`). The project loader of the insert was the one path that did not bound it.

## Fix (`src/core/HardwareInsert.cpp`)

- `load`: `loaded.latencyOverride = std::min(latency, LatencyCompensation::MaxFrames)`.
- `latencyFrames()`: both the override and the measured figure are capped at `LatencyCompensation::MaxFrames`. This covers a loaded `measured` and any other path into `setSettings` (undo, commands).
- Collateral: in-range values (including the ping's measured figures, bounded by the 16384-frame input stage) are unchanged; negative values keep meaning "use the measured figure". The audio thread gains only a `std::min` (no allocation, lock or log). No control command added.

## Regression test

`HardwareIoTest::savedExtremeInsertLatencyIsBoundedToTheDelayLine` (`tests/src/core/HardwareIoTest.cpp`, `tests/src/core/HardwareIoTestParts1.h`). It loads `latency="2147483647"` and `measured="2147483647"` and expects `MaxFrames`, and that `latency="512"` still reports 512. It uses only APIs that exist on the base (the red build compiled).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p12-103.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target HardwareIoTest -j4 > build-1.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R HardwareIoTest --output-on-failure > test-1.log 2>&1` | 8 (FAIL: Actual 2147483647, Expected 16384, HardwareIoTestParts1.h:307) |
| GREEN build | `cmake --build build --target HardwareIoTest HardwareOutputBusTest -j4 > build-2.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R "HardwareIoTest\|HardwareOutputBusTest" --output-on-failure > test-2.log 2>&1` | 0 (2/2 passed) |
| 4b revert | `git diff -- src/core/HardwareInsert.cpp > fix.patch && git apply -R fix.patch` | 0 |
| 4b build (reverted) | `cmake --build build --target HardwareIoTest -j4 > build-3.log 2>&1` | 0 |
| 4b test (reverted) | `ctest -R HardwareIoTest --output-on-failure > test-3.log 2>&1` | 8 (FAIL, same assertion) |
| 4b re-apply | `git apply fix.patch` | 0 |
| 4b build (fixed) | `cmake --build build --target HardwareIoTest -j4 > build-4.log 2>&1` | 0 |
| 4b test (fixed) | `ctest -R HardwareIoTest --output-on-failure > test-4.log 2>&1` | 0 |
| Gates | `python3 .../feature_check.py <worktree> > gates-1.log 2>&1` | 0, RESULT: PASS (all 8 rows PASS) |

## Not verified

- No TSan (not available locally). The change adds only a pure `std::min` on values the audio thread already read, so no new shared state.
- Only the `HardwareIoTest` and `HardwareOutputBusTest` families were run; the GUI test `MixerInsertLatencyTest` (override 300, in range) was not run.

## Other findings

- `Mixer::resolveLatency` sums latencies in plain `int` with no clamp of its own. I did not check whether the other terms (`fxChain`, `postInserts`) are bounded, and made no change there.

Delegation: Haiku ran the red build/test (build-1/test-1) and the green build/test plus the revert/re-apply proof (build-2..4, test-2..4); I read the logs myself and made all code changes.

## Self-check

- **Fails without the fix, passes with it:** with `src/core/HardwareInsert.cpp` reverted the test failed (ctest EXIT=8, `Actual 2147483647, Expected 16384`, test-3.log); with the fix it passed (EXIT=0, test-4.log). The red run built without any helper the fix adds (build EXIT=0).
- **Deterministic:** the test builds `<hardwareinsert>` DOM elements with fixed attribute strings and calls `load()` and `latencyFrames()`. It renders no audio, uses no timers, sleeps, threads or clock.
- **Cause and siblings:** the unbounded figure entered through `load()` (`latency`) and `loadMeasurement` (`measured`), and left through `latencyFrames()`, the single source for `hardwareio::insertLatency` (PDC, `Mixer.cpp:2300`) and the control replies. Capping in `latencyFrames()` covers every entry (load, undo via `setSettings`, ping results); capping in `load()` keeps the saved/reported `latency_override` consistent. The control command already rejects values above `MaxFrames` (`ControlCommandsHardwareInsert.cpp:82`).
- **No collateral damage:** values up to `MaxFrames` (16384) load and report as before (the test checks 512; existing tests check 123, 300, 512 and `2 * fpp`, all green in test-2.log). Negative values are untouched. The only values that change are those above 16384, which the delay line already clamped to 16384 when delaying. The measured figure a ping can produce is bounded by the 16384-frame input stage (`AudioEngine.h:474`), so no legitimate caller exceeds the cap.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable; the verdict is FIXED (the storage/indexing half of the finding is false, see the evidence above).
