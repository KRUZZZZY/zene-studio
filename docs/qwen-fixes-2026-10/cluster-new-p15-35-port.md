FIXED

# Cluster new-p15-35-port — Latency compensation undo and redo skip refresh

## Verdict and cause

REAL, fixed at the cause in `src/core/Effect.cpp`.

`Effect::loadSettings` (`src/core/Effect.cpp:185-236` before the fix) restores
a device's enabled flag and its `DeviceOptions` (including `latencyOverride`,
which `Effect::compensatedLatencyFrames()` prefers over the device's own
`latencyFrames()`, `include/Effect.h:310-314`) in place, and never told the
owning chain. The attribute form of the enabled model lands in
`setInitValue` (`src/core/AutomatableModel.cpp:451`, `1104-1121`), which
emits no `dataChanged`, and `DeviceOptions::load`
(`src/core/DeviceOptions.cpp:127-140`) has no signal at all. So the chain's
cached frames (`EffectChain::m_latencyFrames`, `include/EffectChain.h:252`,
read per period by `Mixer::updateLatencyCompensation`,
`src/core/Mixer.cpp:2407-2523` via `prepareMasterMix` at `:2226`) kept
describing the pre-restore state.

That in-place restore is exactly what an undo/redo runs: a device-state
journal checkpoint restores through `JournallingObject::restoreState` ->
`SerializingObject::restoreState` -> `Effect::loadSettings`
(`src/core/JournallingObject.cpp:104-143`, `src/core/ProjectJournal.cpp:75-91`),
and every structural device-edit undo/redo drives
`controlRestoreEffectState` -> `effect->restoreState(body)`
(`src/core/ControlDeviceSupport.cpp:513-573`, called from
`src/core/ControlCommandsDeviceCopy.cpp:353-375`,
`src/core/ControlCommandsDeviceTools.cpp:384-394`,
`src/core/ControlCommandsWasmEdit.cpp:331-378`,
`src/core/ControlDeviceState.cpp:160-165`).

Paths already covered, verified by reading, not changed: chain topology
(`appendEffect`/`removeEffect`/`clear`/`loadSettings` refresh,
`src/core/EffectChain.cpp:270,295,344,578`), the enabled/bypass change
through `setValue` (`src/core/Effect.cpp:74-77`, the element form of a
model load also emits), `setDontRun` (`src/core/Effect.cpp:80-93`), and
whole-project snapshot restore, which republishes PDC at
`src/core/Song.cpp:2423` (`publishLatencyCompensationForProjectLoad`,
`include/Mixer.h:680`) followed by `refreshAfterProjectLoad`
(`src/core/AutomationLatency.cpp:259-263`).

## Fix

`src/core/Effect.cpp` (`Effect::loadSettings`, after the options load and
the alias adoption): if the device has an owning chain, refresh it. One
call, control thread only (a load never runs on the audio thread), no
allocation beyond what the load already does, no new control command, no
format or journal change. A device not yet on a chain has no parent to
tell, so the guard is the existing `m_parent` test the enabled-change
handler at `src/core/Effect.cpp:76` already uses. This completes the
invariant the rest of the tree relies on — "the chain's cached latency
describes the devices in front of it" — at the one mutation point that
silently bypassed it, so every caller (journal restore, state load,
preset load, A/B recall, impulse load, wasm device load, chain load on a
live device) is consistent without per-caller patches.

## Regression tests (RED -> GREEN)

Two cases added to the existing `tests/src/core/PdcMixerTest.cpp`, driven
through the real `ProjectJournal` on a `LatentDelayEffect` (257 frames)
whose `controls()` now returns a minimal `EmptyTestControls`
(`tests/src/core/PhaseDMixerTestSupport.h`), because `Effect::loadSettings`
dereferences `controls()` unconditionally and returning null segfaulted
the first RED attempt (a test-double defect, fixed in the double, not
counted as the RED proof):

- `latencyRefreshesOnDeviceStateUndoAndRedo` — checkpoint the device, set
  a latency override of 64 (with the refresh `applyOptions` performs),
  undo (chain must read 257 again), redo (chain must read 64).
- `latencyRefreshesOnBypassStateUndo` — checkpoint, bypass the device
  (chain reads 0), undo (chain reads 257), redo (chain reads 0). This
  passed even before the fix: the enabled model's element form emits
  `dataChanged`, which the chain already connects to. It pins that leg so
  the fix cannot regress it.

No wall-clock, sleep or race: the journal drives the restore
synchronously on the control thread and the assertions read the chain's
atomic cache directly.

## Commands and EXIT codes (logs in the run log folder)

- `cmake --build build --target PdcMixerTest -j4` (build-1.log) EXIT=0;
  `ctest -R PdcMixerTest --output-on-failure` (test-1.log) EXIT=8 —
  SEGFAULT in the new case (null `controls()` in the test double, see
  above). Not counted as RED proof.
- After giving the double an `EmptyTestControls`: build-3.log EXIT=0;
  test-2.log EXIT=8 — `FAIL! latencyRefreshesOnDeviceStateUndoAndRedo:
  Actual (chain->latencyFrames()): 64, Expected (kLatency): 257` at
  `PdcMixerTest.cpp:923`. This is the RED proof.
- With the fix: build-4.log EXIT=0; test-3.log EXIT=0 (14 passed,
  0 failed — the whole `PdcMixerTest` family).
- 4b revert proof: `git diff -- src/core/Effect.cpp > logs/fix.patch &&
  git apply -R logs/fix.patch` EXIT=0; build-5.log EXIT=0; test-4.log
  EXIT=8 (same FAIL! at :923). `git apply logs/fix.patch` EXIT=0;
  build-6.log EXIT=0; test-5.log EXIT=0.
- `cmake --build build --target zene -j4` (build-7.log) EXIT=0.
- Neighbouring suites (the other unrestored-leg callers): built
  ScriptDawRemovalUndoTest, ReversibilityUndoDeviceTest, UndoHonestyTest,
  DeviceToolsChainTest, W3EngineTest, InstrumentLatencyPdcTest
  (build-8.log EXIT=0); test-7.log EXIT=0, 6/6 passed. (test-6.log EXIT=8
  was "Not Run" — the executables had not been built yet; not a failure
  of the change.)
- `python3 feature_check.py <worktree>` (feature-1.log) EXIT=0,
  RESULT: PASS.

## Collateral damage check

Old projects load exactly as before: the save format is untouched, and a
load through `EffectChain::loadSettings` already refreshes at
`src/core/EffectChain.cpp:270`; the new call is a second recompute of the
same sum for effects already on a chain (during a project load the
restored effects are pushed onto the chain before `refreshLatency()` at
:270 runs, so the value is identical, only computed twice). No new limit,
no rejected caller, no behaviour outside the stale-cache leg changes.
Realtime: `refreshLatency()` is control-thread work the tree already
calls from load paths (`EffectChain::loadSettings`); nothing new runs on
the audio thread, and the audio thread only reads the atomic cache as
before. Undo stays one honest step: the refresh pushes no checkpoint.

## Self-check

- "A decision with evidence": REAL — the cause is cited above with
  file:line, and the RED run (test-2.log, test-4.log) shows the stale
  cache (64 where 257 is expected) on this branch.
- "A deterministic regression test": `latencyRefreshesOnDeviceStateUndoAndRedo`
  fails without the fix and passes with it (4b above, EXIT 8 -> 0); no
  timing, sleeps or races. The bypass sibling
  `latencyRefreshesOnBypassStateUndo` pins the already-working leg.
- "The fix is at the cause and complete": every in-place device-state
  restore funnels through `Effect::loadSettings`; fixing there covers the
  journal checkpoint restore and all `controlRestoreEffectState` callers
  (DeviceCopy, DeviceTools, WasmEdit, DeviceState, StructuralSupport)
  without touching each one. Sibling mutation points checked and already
  refreshing: `appendEffect`, `removeEffect`, `clear`, chain load,
  enabled `setValue`, `setDontRun`, `applyOptions` (options command).
- "No collateral damage": save format unchanged; project-load path
  behaviour identical (double compute of the same sum); neighbours green
  (test-7.log).
- "Realtime, undo and commands": control-thread only, no allocation or
  lock added to process/render code, no checkpoint pushed by the refresh,
  no control command added (`feature_check.py` PASS includes the
  canary-relevant gates).
- "Registration and gates": no new product file; `src/core/Effect.cpp` is
  an inherited file changed for this fix (already registered); the test
  files are existing registered sources. `feature_check.py` RESULT: PASS
  (feature-1.log, EXIT=0). Complexity/file-length: no new item.

## Other findings

None. (The `controls() == nullptr` dereference in `Effect::loadSettings`
is a pre-existing contract every real device satisfies; only the test
double violated it. Not changed here.)
