FIXED

# cluster new-p9-384 - static audio-port counts could overrun the access table

## Verdict: REAL

`RemotePluginAudioPorts<settings>::updateBuffers()` (include/RemotePluginAudioPorts.h) only `assert`ed that the advertised
channel counts matched the compile-time counts of a static configuration. The loop that fills `m_accessBuffer`
(a `std::array` of `inputs + outputs` entries) ran on the advertised total, so with asserts compiled out a
larger count wrote past the array.

Reachability: `ZynAddSubFxInstrumentTest`'s product, `ZynAddSubFxInstrument`, uses the static settings
`{inputs = 0, outputs = 2}` (plugins/ZynAddSubFx/ZynAddSubFx.h:86-91) through `DefaultConfigurableAudioPorts`
(a `RemotePluginAudioPorts`). A remote client's `IdChangeInputOutputCount` (src/core/RemotePlugin.cpp:1174) is range-checked
only against `MaxChannelsPerAudioBuffer`, then reaches `AudioPortsModel::setChannelCounts()` ->
`bufferPropertiesChanging()` -> `updateBuffers(in, out, frames)` (src/core/AudioPortsModel.cpp:225-299), with the client's counts.
Reporting 2/2 to a 0/2 configuration therefore wrote 4 entries into a 2-entry table.
The RED run confirms the release-style behaviour: the assert is compiled out in this build tree (no abort).

## Fix (include/RemotePluginAudioPorts.h)

For static configurations, `updateBuffers()` now refuses mismatched counts at runtime before the shared block is
sized and before the table is written, and leaves the buffers reporting not initialised
(`m_insOuts = nullptr; m_frames = 0`, the same state the existing failed-reallocation branch uses, factored into
`deactivateViews()`). Nothing allocates, locks or logs on this path; the dynamic-count path is unchanged.

## Regression test

`tests/src/core/RemotePluginAudioPortsTest.cpp`: `staticCountMismatchIsRefusedBeforeWritingTheTable`, with a new
`StaticRemotePorts` (0 in / 2 out). It checks the configured counts still work, then that 2/2 and 1/1 leave
`initialized() == false` and `frames() == 0`. No timing, no skip.

## Commands (EXIT codes copied from the runs; logs in the log folder)

- RED, test added, no fix: `cmake --build build --target RemotePluginAudioPortsTest -j4` (build-1.log) EXIT=0;
  `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure` (test-1.log) EXIT=8: 35 passed, 1 failed,
  `staticCountMismatchIsRefusedBeforeWritingTheTable` at RemotePluginAudioPortsTest.cpp:1040 (`initialized()` was 1, expected 0).
- GREEN, with fix: build (build-2.log) EXIT=0; ctest (test-2.log) EXIT=0, all pass.
- 4b revert: `git diff -- include/RemotePluginAudioPorts.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` EXIT=0;
  rebuild (build-3.log) EXIT=0; ctest (test-3.log) EXIT=8, the new test fails at :1040 and 35 others pass.
  `git apply .../logs/fix.patch` EXIT=0; rebuild (build-4.log) EXIT=0; ctest (test-4.log) EXIT=0.
- Header consumers: `cmake --build build --target vestige vsteffect zynaddsubfx PluginAudioPortsTest AudioPluginTest ZynAddSubFxInstrumentTest VstEffectControlsTest -j4`
  (build-6.log) EXIT=0; `ctest -R "PluginAudioPortsTest|AudioPluginTest|ZynAddSubFxInstrumentTest|VstEffectControlsTest|RemotePluginAudioPortsTest"`
  (test-6.log) EXIT=0, 5/5 passed. Earlier build-5 also built `zene`, `RemotePluginClientE2ETest`, `VestigeMidiHandoffTest`
  (EXIT=0 each); `RemotePluginClientE2ETest` and `VestigeMidiHandoffTest` passed in test-5.log.
- Gates: `python3 .../feature_check.py <worktree>` (gates-1.log) EXIT=0, RESULT: PASS (all eight gates PASS).

## Self-check

- Red/green: with the product change reverted the new test fails (ctest EXIT=8, test-3.log); with it restored it passes (EXIT=0, test-4.log).
- Deterministic: it calls `updateBuffers()` directly with fixed counts (0/2, 2/2, 1/1) and the engine's frame count; no clock, sleep or thread.
- Complete: the only caller path is `AudioPortsModel::bufferPropertiesChanging()`/`init()`/`activate()` -> `updateBuffers()`; `ConfigurableAudioPorts` forwards to the same function. Dynamic-count users (Vestige, VstEffect) are unaffected. Local-buffer siblings listed under Other findings.
- No collateral damage: nothing is saved or loaded here; matching static counts (what init()/activate() pass) behave as before, and no limit was added for dynamic configurations.
- Not an ALREADY-FIXED or FALSE-POSITIVE verdict (REAL, FIXED).
- Realtime: the new check is two integer compares plus two stores; no allocation, lock, wait or log was added.
  The shared block is no longer allocated for a refused count.
- Undo/commands: none touched; no control command added.
- Old data: dynamic-count configurations (Vestige, VstEffect) take the same path as before; a static configuration with
  matching counts behaves as before. Only the mismatched static case, previously undefined behaviour, changes.
- Registration: the header is already in tests/fork-sources.txt; the test file got a line in tests/upstream-modifications.txt.
- Local TSan does not run here; no new shared state, so no new races (the existing `RemotePluginBufferChangeGuard` still
  covers the view changes).

## Other findings

- The local-buffer siblings in include/PluginAudioPorts.h (`PluginAudioPortsBuffer` specialisations, e.g. lines 96-105 and
  174-183) have the same `assert`-only check for static counts. Their counts come from the ports model, not a remote
  client, so they are not reachable the same way; not changed here.

Delegation: Haiku ran the RED build/test, the GREEN and 4b revert/restore build/test cycle, and the header-consumer build and
test run; I read the logs' exit codes and failure lines, wrote the fix and the test, and reviewed the diff myself.
