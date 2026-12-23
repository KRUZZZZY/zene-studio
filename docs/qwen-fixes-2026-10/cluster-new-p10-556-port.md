FIXED

# new-p10-556-port: Reprepare resets CLAP steady time

## Verdict: REAL (fixed)

`HostedPlugin::prepare()` reset the CLAP steady-time counter to zero on every
call, including a reprepare of the same already-loaded plug-in instance. The
CLAP contract in the pinned headers used by this tree
(`plugins/CarlaBase/carla/source/includes/clap/process.h:31-38`) says the
`steady_time` value must be `>= 0` and must increase by at least `frames_count`
for the next call to `process()`. The only backward jump the spec allows is
after `clap_plugin.reset()` (`plugins/CarlaBase/carla/source/includes/clap/plugin.h:71-77`:
"clap_process.steady_time may jump backward" under `reset`), and this host
never calls `plugin->reset` (no call in `plugins/ClapEffect/`).

Evidence in the code before the fix:

- `plugins/ClapEffect/ClapHostLifecycle.cpp:69` (pre-fix) had
  `impl.steadyTime = 0;` in every `prepare()`, after `release()`/deactivate.
- `plugins/ClapEffect/ClapHost.cpp:509,519` is the only audio-thread
  hand-off/advance: `request.steady_time = steadyTime;` then
  `steadyTime += chunk;` in `runChunk()`. Resetting it in `prepare()` made the
  next `process()` after a reprepare see a smaller `steady_time` than the prior
  `process()` call.

## Fix (smallest change at the cause)

- `plugins/ClapEffect/ClapHostLifecycle.cpp:67-75`: `prepare()` no longer
  resets `steadyTime`. A reprepare deactivates/reactivates the *same* instance,
  so the counter continues where the last `process()` left it, satisfying
  "increased by at least `frames_count`".
- `plugins/ClapEffect/ClapHost.cpp:336-340` (`unload()`): `impl.steadyTime = 0;`
  added next to the other per-instance resets. The counter is per-instance
  (`process.h:33-34`), so a new instance loaded into the same `HostedPlugin`
  object starts at 0 again. `load()` calls `unload()` first, and its failure
  paths call `unload()` too, so every new-instance path is covered.
- `plugins/ClapEffect/ClapHostInternals.h:198-201`: comment on the field
  recording the ownership rule (advanced on the audio thread by `runChunk()`,
  preserved across reprepares, reset only by `unload()`).

Sibling/caller check: `steadyTime`/`steady_time` in `plugins/ClapEffect/`
occurs only at the field definition, the `runChunk()` hand-off/advance, the
removed `prepare()` reset and the new `unload()` reset - no other writer. The
VST3 host (`plugins/Vst3Effect/`) has no equivalent steady-time field to hand
to its plug-ins. All `prepare()` callers (restart/sample-rate/block-size
reprepares) keep one monotonic counter per instance; `release()` alone does not
reset it either.

Realtime/undo/commands: no audio-thread change (`runChunk()` is untouched; no
allocation, lock, log or wait added anywhere). The only new write is on the
main thread in `unload()`, beside resets that already existed there. No control
commands added. No saved-data change: the host stores real plug-in state
opaquely and this fix does not touch state serialisation. The test fixture's
state layout was extended (test-only, version 3 -> 4, 128 -> 152 bytes; see
below), and save/load stay symmetric within the fixture.

## Regression test

The gain fixture did not record `steady_time`, so it was extended
(test-only): `tests/data/clap-test-plugin/clap-test-gain.c` records the
first/last `steady_time` and the call count since `activate()` (state version
4, fields appended; mirror updated in the test). New case
`ClapHostTest::testReprepareKeepsSteadyTimeMonotonic`
(`tests/src/plugins/ClapHostTest.cpp:779`) is deterministic - no sleeps, no
wall clock; it drives `prepare()`/`process()` directly and reads the fixture's
recorded values back through `clap.state`:

- fresh instance: first `process()` at steady_time 0;
- reprepare same instance: next call at 256 (256 frames processed), not 0;
- reprepare with a 64-frame block: chunks at 512, 576, 640 and 704;
- a refused prepare (invalid sample rate, returns false before touching
  state) followed by a valid one: continues at 768;
- `load()` of a new instance into the same object: starts at 0 again.

Test matrix covered: normal path (fresh start at 0), reconfiguration paths
(reprepare same instance, chunked reprepare, refused-then-valid prepare),
new-instance reset, and the existing `testStateRoundTrip` case still passes
with the extended fixture layout (152-byte state). Audio-thread constraint:
the fix adds nothing to `process()`/`runChunk()`. Platform: the fixture and
host build as part of the existing `ClapHostTest`/`zene` targets on this
Linux/Qt6 build; no platform-specific code was added. Existing p15-291
restart, p10-557 huge-sidechain and resize features in the target tree were
preserved.

## Commands run (log folder: /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-556-port.r3/logs)

RED (test + fixture written first, no product change):

- `cmake --build build --target ClapHostTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClapHostTest --output-on-failure > .../logs/test-1.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  New case failed on the reported behaviour (47 passed, 1 failed):
  `FAIL!  : lmms::clap::ClapHostTest::testReprepareKeepsSteadyTimeMonotonic() Compared values are not the same`
  `Actual   (afterReprepare.firstSteadyTime): 0`
  `Expected (std::int64_t{TestFrames})      : 256`
  `Loc: [../../tests/src/plugins/ClapHostTest.cpp(805)]`

GREEN (after the product fix):

- `cmake --build build --target ClapHostTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClapHostTest --output-on-failure > .../logs/test-2.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=0
- `./ClapHostTest testReprepareKeepsSteadyTimeMonotonic > .../logs/test-2b.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=0
  (`PASS : lmms::clap::ClapHostTest::testReprepareKeepsSteadyTimeMonotonic()`; 3 passed, 0 failed)

Reverse proof (procedure 4b; product files only:
`plugins/ClapEffect/ClapHost.cpp`, `ClapHostLifecycle.cpp`, `ClapHostInternals.h`):

- `git diff -- plugins/ClapEffect/ClapHost.cpp plugins/ClapEffect/ClapHostLifecycle.cpp plugins/ClapEffect/ClapHostInternals.h > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ClapHostTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClapHostTest --output-on-failure > .../logs/test-3.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=8
  (same assertion failure: Actual 0, Expected 256, line 805)
- `git apply .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ClapHostTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R ClapHostTest --output-on-failure > .../logs/test-4.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=0

Whole-product and wider family (header changed, so `zene` and every target
including `ClapHostInternals.h` rebuilt):

- `cmake --build build --target zene -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target ClapHostPortCountTest ClapLoaderErrorTest ClapEffectIntegrationTest ClapInstrumentViewTest ClapBusMapTest ClapNoteQueueTest ClapTestInstrumentUnitTest -j4 > .../logs/build-6.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R Clap --output-on-failure > .../logs/test-6.log 2>&1; echo EXIT=$?` (from `build/tests`) -> EXIT=0
  (10/10 tests passed, including `ClapEffectIntegrationTest` and `ClapInstrumentViewTest` against the extended fixture)

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-556-port > .../logs/gates-1.log 2>&1; echo EXIT=$?` -> EXIT=0
  (`RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity and file-length all
  PASS; complexity/file-length report "no new item in your files".)

Registration: every changed file was already listed before this change
(`plugins/ClapEffect/ClapHost.cpp`, `ClapHostLifecycle.cpp`,
`ClapHostInternals.h` in `tests/fork-sources.txt`; `tests/src/plugins/ClapHostTest.cpp`
and `tests/data/clap-test-plugin/clap-test-gain.c` in
`tests/upstream-modifications.txt`), so no list-file change was needed; the
registration gate above passes.

TSan: not run on this box (per the brief, local TSan does not run here).
Race reasoning: the change *removes* a main-thread write to `steadyTime` from
`prepare()` and adds one in `unload()`, where the plug-in is destroyed and the
owner has already stopped processing via `release()`; all other fields are
reset there the same way. `runChunk()` (audio thread) is unchanged.

## Other findings

None in the touched code beyond this bug. Pre-existing behaviour: the host
advances `steadyTime` before calling `process()`, so a `CLAP_PROCESS_ERROR`
still leaves the counter advanced past the failed chunk - that keeps the next
call monotonic and is unchanged here.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).**
  Reverted product hunks with `git apply -R .../logs/fix.patch` (EXIT=0), rebuilt
  `ClapHostTest` (`build-3.log`, EXIT=0), then
  `ctest -R ClapHostTest --output-on-failure` (`test-3.log`) -> EXIT=8 with
  `Actual (afterReprepare.firstSteadyTime): 0`, `Expected (std::int64_t{TestFrames}) : 256`
  at `tests/src/plugins/ClapHostTest.cpp(805)`. Restored the fix with
  `git apply .../logs/fix.patch` (EXIT=0), rebuilt (`build-4.log`, EXIT=0), and
  reran the same ctest (`test-4.log`) -> EXIT=0. Initial RED before any product
  change was `test-1.log` EXIT=8 with the same assertion; GREEN with the fix was
  `test-2.log` EXIT=0 and direct `./ClapHostTest testReprepareKeepsSteadyTimeMonotonic`
  (`test-2b.log`) EXIT=0 (`3 passed, 0 failed`).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  It drives `HostedPlugin::prepare()` / `process()` synchronously on the main
  thread and reads exact recorded integer `steady_time` values through the test
  fixture's `clap.state` save/load seam (`firstSteadyTime`/`lastSteadyTime`/
  `steadyCalls` in `clap-test-gain.c`, version 4, mirrored in `PluginState`).
  Every expected value is a fixed frame count (0, 256, 512/576/640/704, 768,
  then 0 for a new instance); no clocks, timers, sleeps or threads are used.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.**
  `steadyTime`/`steady_time` in `plugins/ClapEffect/` has only the field
  (`ClapHostInternals.h:198-201`), the `runChunk()` hand-off/advance
  (`ClapHost.cpp:509,519`), the removed `prepare()` reset
  (`ClapHostLifecycle.cpp:69`) and the new per-instance reset in `unload()`
  (`ClapHost.cpp:340`). All reprepare callers go through `prepare()` on the
  same instance and retain the counter; `release()` does not reset it; new
  instances go through `unload()` before `load()` succeeds. VST3 host has no
  equivalent steady-time hand-off. Rebuilt `zene` and all five test targets
  compiling `ClapHostInternals.h` (`build-5.log`, `build-6.log`, both EXIT=0),
  and `ctest -R Clap` (`test-6.log`) -> EXIT=0, 10/10 passed.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.**
  No product state/serialisation format changed; the host still stores plug-in
  state opaquely. Only the test fixture's own state layout was extended
  (version 3 -> 4, 128 -> 152 bytes) with the mirror updated, and the existing
  `testStateRoundTrip` passes in the 47-passed `ClapHostTest` run (`test-4.log`).
  No new limit or check was added to product code; only an existing reset was
  removed from `prepare()` and moved to `unload()`.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  Not applicable: verdict is FIXED (REAL). Pre-fix `prepare()` reset at
  `plugins/ClapEffect/ClapHostLifecycle.cpp:69` violated the CLAP contract in
  `plugins/CarlaBase/carla/source/includes/clap/process.h:31-38`.
