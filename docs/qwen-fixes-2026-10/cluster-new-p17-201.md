FIXED

# Cluster new-p17-201: a newly loaded module starts with the model parameters

## Finding

"A newly loaded effect can process initial blocks with zeroed parameters"
(`plugins/WasmEffect/WasmEffectControls.cpp:73-90`; `src/wasm/WasmWorker.cpp`
ready publication). The finding's exact `when`: audio submits a block after the
worker becomes ready but before `loadModule()` returns and pushes the model
values.

## Verdict: REAL

The code shows the window, and the regression run measures it.

- The worker's parameter array is value-initialised to zero while the controls
  models default to 0.5:
  - `src/wasm/WasmWorker.h:264` - `std::array<std::atomic<float>, abi::maxParams> m_params{};`
    (C++20 `std::atomic<T>` value-initialisation makes every entry `0.0f`).
  - `plugins/WasmEffect/WasmEffectControls.cpp:42` - `new FloatModel(0.5f, 0.0f, 1.0f, ...)`,
    with the neutral-default comment above it.
- The module is handed those atomics for every block it processes:
  `src/wasm/WasmWorker.cpp:383` copies `m_params[i]` into the sandbox right
  before `process()` is called.
- The worker publishes `State::Ready` at `src/wasm/WasmWorker.cpp:353`, and
  `WasmWorker::start()` returns the moment it observes that state
  (`src/wasm/WasmWorker.cpp:84-96` polls until the state is no longer
  `Loading`; it does not wait for the lane to finish).
- The controls copy their values into the worker only *after* that return:
  `plugins/WasmEffect/WasmEffectControls.cpp:85-89` ("Push the current
  parameter values into the freshly loaded module") sits below the
  `m_effect->loadModule(path, &error)` call at line 76.
- `WasmWorker::submit()` accepts a block as soon as the state is `Ready`, and
  `drainOnLane()` processes queued blocks in the same drain pass that loaded the
  module, so a block submitted in that window is run by the module with every
  parameter still at zero. For the reference gain fixture
  (`modules/wasm/gain.wat`, `out = in * host_get_param(0)`, documented default
  0.5) that is a silenced block, not a gain of 0.5.

Measured, not argued: the RED run of the new regression test reads the worker's
parameters on the pool lane at the instant it publishes `Ready` and gets
`0` where the model holds `0.5`
(`logs/harness-test-red-1.log`, exit 1):

```
FAIL!  : lmms::wasm::WasmSandboxTest::p11_moduleStartsReadyWithTheModelParameters() Compared floats are not the same (fuzzy compare)
   Actual   (recorder.paramAtReady(static_cast<std::uint32_t>(i))): 0 (0x0p+0)
   Expected (effect.controls()->paramValue(i))                    : 0.5 (0x1p-1)
```

## Fix

`plugins/WasmEffect/WasmEffect.cpp` (`startWorker()`, line 151) and a new
private helper (:165):

- `seedWorkerParamsFromModels()` copies all eight parameter models into the
  worker (`m_worker.setParam(i, m_controls->paramValue(i))`).
- It is called in `startWorker()` after `stopWorker()` and *before*
  `m_worker.start()` (:153), so the worker holds the model values before it can
  publish `State::Ready` - the first block after the load cannot see zeros.

Why this point, and not only the controls' push loop: `startWorker()` is the
single funnel every load of this effect passes through - the controls' path
(dialog chooser, `WasmEffectControls::loadSettings()` for a project load), a
direct `WasmEffect::loadModule()` call, and the internal reload of the previous
module when a replacement cannot be hosted (`WasmEffect::loadModule`, the
`startWorker(previous, ...)` recovery branch). Seeding only the controls' path
would have left the other two with the same zero window. The post-load push in
`WasmEffectControls::loadModule()` (lines 85-89) is kept: it is idempotent and
still covers a model changed while a load was in flight.

Test seam (`src/wasm/WasmWorker.h/.cpp`, `LMMS_TESTING` only, next to the
existing `setModuleLoadTestHook` / `setProcessBlockTestHook` seams):
`setModuleReadyTestHook()`, fired by `notifyModuleReadyForTest()` at
`src/wasm/WasmWorker.cpp:351`, immediately before the `State::Ready` store at
:353.

Realtime: nothing was added to an audio-thread path. `startWorker()` and
`seedWorkerParamsFromModels()` run on the control thread; the audio thread only
reads the same atomics it already read. No allocation, lock, wait or log was
added anywhere.

Undo and commands: unchanged - no control command, no undo step and no
`ControlCommandsSnapshot` entry was added.

## Regression test

`tests/src/wasm/WasmSandboxTest.cpp` (registered test file for this area):

- `ModuleReadyParamRecorder` (:310) - arms the readiness seam and records the
  worker's eight parameter values at that instant.
- `p11_moduleStartsReadyWithTheModelParameters()` (:1765) - sets models 0 and 3
  to values the models do not default to (0.125, 0.75), loads the gain fixture
  through `controls()->loadModule()`, asserts the seam was reached (:1776),
  compares every recorded parameter with its model *at readiness* (:1781-1786),
  and checks that a parameter left at its model default arrives as that default
  (0.5, :1785).

Determinism, no timing and no race: the seam runs on the pool lane
`before` the `State::Ready` store; the loading thread is still blocked in
`WasmWorker::start()`'s poll loop at that moment (the state is still `Loading`),
so it cannot have written a parameter, and no block can have been submitted
(the state is not `Ready`). No sleep, no polling for a state, no wall-clock
input. The only thread is the worker pool this code always has.

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-201.r1/logs`.
This lane's build tree is configured with `WANT_WASM:BOOL=OFF`
(`build/CMakeCache.txt`; no system wasmtime, `build/plugins/WasmEffect/` holds
no plugin), so `tests/CMakeLists.txt` does not create the `WasmSandboxTest`
target and `ctest -R Wasm` finds 0 tests (row 9 below). Reconfiguring is refused
by the lane shim (row 1). The registered test source was therefore compiled and
run directly, exactly as the `WANT_WASM=ON` target would: the tree's own flags
from `build/tests/CMakeFiles/EqPeakHandoffTest.dir/flags.make`, the tree's own
`lmmsobjs` objects, the wasm sources `src/wasm/CMakeLists.txt` and
`src/core/CMakeLists.txt:111-115` add when the sandbox is enabled, the
`WasmEffect` plugin sources, Qt6 moc, and the wasmtime C API 48.0.1 from the
programme's `zene-cachyos/third_party/wasmtime` (the version
`scripts/fetch-wasmtime.sh` pins). The build script is kept at
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-201.r1/wasm-harness/build.py`.

`H` below is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-201.r1/wasm-harness`,
`L` is the log folder above, `WT` the worktree,
`WT_ROOT=/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program`.

| # | What | Exact command | Exit | Result |
|---|---|---|---:|---|
| 1 | Reconfigure with the sandbox on (refused) | `cmake -S WT -B <run>/probe-build -DWANT_WASM=ON` | 97 | `cmake-probe-1.log`: `bunny-guard: configuring is the parent's job; the lane build tree is already configured.` |
| 2 | Build the registered test source (unmodified tree) | `WASMTIME_ROOT=WT_ROOT/zene-cachyos/third_party/wasmtime python3 H/build.py WT H` | 0 | `harness-build-4.log`: `built H/WasmSandboxTest (13 objects)` |
| 3 | Baseline of the whole family, before any change | `cd H && QT_QPA_PLATFORM=offscreen ./WasmSandboxTest` | 1 | `harness-test-baseline-1.log`: `Totals: 28 passed, 1 failed, 1 skipped` - the failure is `p5_pluginFactoryDiscoversPlugin` (`libwasm_effect.so` is not built in a `WANT_WASM=OFF` tree), the skip is `g4_compiledCDemoModule` (no zig toolchain) |
| 4 | RED: build + run the new test, fix absent (test seam only) | `python3 H/build.py WT H` then `cd H && QT_QPA_PLATFORM=offscreen ./WasmSandboxTest p11_moduleStartsReadyWithTheModelParameters` | build 0, test 1 | `harness-build-red-1.log`, `harness-test-red-1.log`: `Actual ... 0` vs `Expected ... 0.5`, `Totals: 2 passed, 1 failed` |
| 5 | GREEN: same, fix applied | same two commands | build 0, test 0 | `harness-build-green-1.log`, `harness-test-green-1.log`: `P11 seed: at readiness param0=0.125 param1=0.500 param3=0.750 (models: 0.125, 0.500, 0.750)`, `Totals: 3 passed, 0 failed` |
| 6 | Family with the fix | `cd H && QT_QPA_PLATFORM=offscreen ./WasmSandboxTest` | 1 | `harness-test-family-green-1.log`: `Totals: 29 passed, 1 failed, 1 skipped` - the same `p5` environmental failure and the same `g4` skip as the baseline, plus the new `p11` passing |
| 7 | 4b reversal: patch out the fix | `cd WT && git diff -- plugins/WasmEffect/WasmEffect.cpp plugins/WasmEffect/WasmEffect.h > L/fix.patch` (52 lines) then `git apply -R L/fix.patch` | 0, 0 | `fix.patch`; `git status` then lists only `src/wasm/WasmWorker.*` and the test file as modified |
| 8 | 4b reversal RED: rebuild + run | `python3 H/build.py WT H` then `cd H && QT_QPA_PLATFORM=offscreen ./WasmSandboxTest p11_moduleStartsReadyWithTheModelParameters` | build 0, test 1 | `harness-build-red-2-reversed.log`, `harness-test-red-2-reversed.log`: the same `0` vs `0.5` failure |
| 9 | 4b restore + GREEN | `cd WT && git apply L/fix.patch`; rebuild; run the test | 0, 0, 0 | `harness-test-green-2-restored.log`: `P11 seed: at readiness ...`, `Totals: 3 passed, 0 failed` |
| 10 | Product build | `cmake --build WT/build --target zene -j4` | 0 | `build-zene-1.log`: `[100%] Built target zene` (the wasm plugin is not part of this tree's build) |
| 11 | ctest family as registered | `cd WT/build/tests && ctest -R Wasm --output-on-failure` | 0 | `ctest-wasm-1.log`: `No tests were found!!!` - the target is compiled out with `WANT_WASM=OFF` (row 1 shows the reconfigure is refused) |
| 12 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py WT` | 0 | `gate-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS, `RESULT: PASS` |

**Affected-family test count.** 0 registered / 0 executed ctest tests in this
lane (row 11). The same registered test source was built and executed directly:
30 slots, 29 pass, 1 fails for a missing build artefact (`p5`, identical before
and after the change), 1 skips for a missing fixture (`g4`, no zig).

## Self-check

1. **ASK: "The regression test FAILS with your product change reverted and
   PASSES with it (exit codes)."** Yes, both directions measured. RED (row 4) and RED after
   `git apply -R` of the fix (row 8) exit 1 with `paramAtReady = 0` against
   `paramValue = 0.5`; GREEN (rows 5 and 9) exit 0 with the seeded values. The
   reverted patch is the behavioural fix in
   `plugins/WasmEffect/WasmEffect.cpp/.h` only; the `LMMS_TESTING` seam in
   `src/wasm/WasmWorker.*` is test instrumentation (it changes no behaviour and
   is not compiled into a release build), so it stays in place to let the test
   run at all - with it reverted the test would not compile, not "fail".
2. **ASK: "The test is deterministic: no wall-clock timing, sleeps or races
   (name the seam or injected values it uses)."** The seam is
   `WasmWorker::setModuleReadyTestHook` -> `notifyModuleReadyForTest()`
   (`src/wasm/WasmWorker.cpp:351`), fired on the pool lane immediately before
   the `State::Ready` store (`:353`); the injected values are the two model
   values 0.125 and 0.75. Yes - see the argument above (seam before the
   `Ready` store; the loader is still in its poll loop; no block can be
   submitted while the state is `Loading`). No sleep, no polling, no injected
   timestamp, and nothing depends on how fast the machine is.
3. **ASK: "The fix is at the cause and complete: every caller and sibling of
   what you changed was checked and stays consistent."** The cause is that the worker could
   become ready before it held the models' values. The fix seeds in
   `startWorker()` before `m_worker.start()`. Every caller checked:
   `WasmEffectControls::loadModule()` (:76), `WasmEffectControls::loadSettings()`
   (project load, same function), `WasmEffect::loadModule()` called directly
   (the effect's public API; `tests/src/wasm/WasmSandboxTest.cpp` p2 does), and
   the recovery branch `startWorker(previous, ...)` inside
   `WasmEffect::loadModule`. `WasmWorker::start()` has exactly two non-test
   callers in the tree - `WasmEffect::startWorker()` and the offline render
   bench
   (`src/wasm/WasmOfflineRender.cpp:160`), which sets its own parameter
   immediately after `start()` and runs no audio thread; it is deliberately
   unchanged. (The test callers - `WasmSandboxTest.cpp:908`, `:1200` and
   `WasmWorkerPoolTest` - set their parameters explicitly or do not use them,
   and they all pass in the runs above.) The `WasmSandboxHost` used by the
   `wasm.*` commands (`src/core/ControlWasmSupport.cpp:97-103`) is a different
   host with its own parameters and is untouched.
4. **ASK: "No collateral damage: old projects and saved data still load as
   before, and any limit or check you added does not hit other callers that
   legitimately exceed it."** `saveSettings()`/`loadSettings()` are unchanged, so
   saved projects load exactly as before (p2 still passes: it restores
   `module` + eight `<param>` values and renders 0.125 through the gain
   fixture). Nothing was added that can reject a caller: no new limit, no new
   error path, and a failed load behaves as before (the seed only writes the
   eight atomics the worker already owned). Older projects whose element omits
   parameters keep their model defaults, and now the module sees those defaults
   instead of zeros - the reported behaviour and the only changed one.
5. **ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code
   (file:line) or the intended contract that shows it."** The verdict is
   neither, so nothing here shows either of them - the opposite is shown:
   `plugins/WasmEffect/WasmEffectControls.cpp:76` loads the module and
   `:85-89` copies the model values into the worker only afterwards, while
   `src/wasm/WasmWorker.cpp:353` publishes `State::Ready` and `:383` hands the
   still-zero atomics (`src/wasm/WasmWorker.h:264`, model default `0.5` at
   `WasmEffectControls.cpp:42`) to the module. The RED run measures it
   (`harness-test-red-1.log`: `0` where the model says `0.5`). On this branch,
   before the fix, nothing seeded the worker before the `Ready` store; the
   finding is not a false positive and it was not already fixed.
6. **Realtime, undo, commands?** No audio-thread path was touched: the seeding
   and the `stop()`/`start()` calls are control-thread, the seam is
   `LMMS_TESTING`-only and never fires in a release build. No allocation,
   mutex, wait or logging was added to `processImpl()`/`submit()`/`collect()`.
   No control command was added or changed and no undo step moved, so
   `ControlCommandsSnapshot` is untouched.
7. **Registration and portability.** No new file, so `tests/fork-sources.txt`
   needs no change, and every edited file is already registered there
   (`plugins/WasmEffect/*`, `src/wasm/WasmWorker.*`,
   `tests/src/wasm/WasmSandboxTest.cpp`); the `fork-sources` and
   `all-sources-reproduce` gates pass (row 12). The change is plain C++20 with
   no Qt-6-only API, no platform-specific code and no new dependency; the seam
   follows the three existing `LMMS_TESTING` seams in the same class, so the
   Qt5/MSVC CI builds compile the same code path.
8. **Anything not verified here?** The wasm targets are not part of this lane's
   build tree (`WANT_WASM=OFF`, configure refused), so `ctest -R Wasm` runs 0
   tests (row 11) and the direct harness is the evidence instead. `p5` and `g4`
   cannot pass on this box for reasons that predate the change and are identical
   in the baseline (row 3) and with the fix (row 6). Local TSan does not run on
   this box; the race was reasoned about in the design instead (the seam fires
   before the state store the loading thread waits on, and the seeded values are
   atomics written before `start()`).

## Other findings

- `tests/src/wasm/WasmSandboxTest.cpp` grew to 1802 lines; the file-length
  ratchet reports "no new item in your files" (row 12), but the file is close to
  the 500-line rule's spirit for new files and may deserve a split later.
- This lane cannot execute any wasm test through ctest (`WANT_WASM=OFF` and the
  configure shim refuses a second tree). Every wasm lane pays the harness cost;
  a parent-configured `WANT_WASM=ON` tree would remove it.
- Unrelated: `cleanupTestCase()` warns `Could not save file /home/<user>/.zenestudio.xml`
  in this sandbox; it does not affect the assertions.

## Files committed

- `plugins/WasmEffect/WasmEffect.cpp`, `plugins/WasmEffect/WasmEffect.h` - the fix.
- `src/wasm/WasmWorker.cpp`, `src/wasm/WasmWorker.h` - the readiness test seam.
- `tests/src/wasm/WasmSandboxTest.cpp` - `ModuleReadyParamRecorder` and
  `p11_moduleStartsReadyWithTheModelParameters`.
- `docs/qwen-fixes-2026-10/cluster-new-p17-201.md` - this report.
