ALREADY-FIXED

new-p8-198: ALREADY-FIXED

# Cluster new-p8-198: "Remote channel counts are cast without range checks"

## Verdict

The finding is real as described for the code before commit `2fe70d7460`
("fix(remote-plugin): unvalidated client channel counts could wrap and size the shared
block"), but that commit is an ancestor of this branch (`git merge-base --is-ancestor
2fe70d7460 HEAD` gave exit 0) and already fixes it, with a regression test. No product
code was changed in this session.

## Evidence (file:line, read this session)

- `src/core/RemotePlugin.cpp:1183-1204`: the `IdChangeInputOutputCount` handler reads both
  counts as signed `int` and, before any cast, refuses either one outside
  `0..MaxChannelsPerAudioBuffer` (`outOfRange` lambda, `:1185-1186`). A refusal changes
  neither the counts nor the shared block, and marks the instance failed (`:1202`), so
  `process()` renders silence.
- `src/core/RemotePlugin.cpp:1216-1217`: the only immediate `static_cast<ch_cnt_t>` runs
  after that check.
- `src/core/RemotePlugin.cpp:1205-1214` and `:727-735`: the audio-thread path stores the
  already-validated ints and casts them on the main thread
  (`applyDeferredClientRequests()`), so the deferred path cannot see an unvalidated value.
- The refusal is realtime-safe: the audio-thread branch only stores atomics
  (`m_refusedInCount`, `m_refusedOutCount`, `m_refusalPending`, `m_deferredWork`,
  `:1191-1194`); the log is emitted later by `reportRefusedChannelCounts()` (called at
  `:719`).
- Siblings: `IdChangeInputCount` / `IdChangeOutputCount` are refused outright
  (`src/core/RemotePlugin.cpp:1144-1172`), and the VST client side has its own bounds check
  (`plugins/VstBase/VstChannelCount.h:41-44`). Saved-project loading is bounded too
  (`src/core/AudioPortsModel.cpp:359-360`).
- Regression tests already present:
  `tests/src/core/RemotePluginAudioPortsTest.cpp:826` `outOfRangeChannelCountMessagesAreRefused`
  (-1, -8, 100000 as input or output count are refused; counts and buffer pointers unchanged)
  and `:882` `refusedOutOfRangeChannelCountFailsTheHostInstance` (refusal fails the instance
  and output is silence). Both were added by `2fe70d7460` / later cluster work, and
  neither uses timing or sleeps.

## Commands (copied from my logs, logs folder `.../new-p8-198.r1/logs`)

- `git merge-base --is-ancestor 2fe70d7460 HEAD` -> EXIT 0 (ancestor=0)
- `cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-1.log 2>&1` -> EXIT=0
- `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure > logs/test-1.log 2>&1` -> EXIT=0 (1/1 passed)
- `cd build/tests && ./RemotePluginAudioPortsTest outOfRangeChannelCountMessagesAreRefused refusedOutOfRangeChannelCountFailsTheHostInstance > logs/test-2.log 2>&1` -> EXIT=0
  (4 passed, 0 failed, 0 skipped; both functions PASS)
- `cd build/tests && ctest -R RemotePluginAudioPortsTest --output-on-failure > logs/test-3.log 2>&1` -> EXIT=0 (rerun by me, 1/1 passed)

## Red/green proof of the existing tests

`git apply -R` of the original fix patch no longer applies (the file moved on: "patch
does not apply", exit 1), so I disabled the check by hand and then restored it:
`sed -i` turned the `outOfRange` lambda body into `return false && (...)`
(`logs/revert-check.patch`), rebuilt, and ran the two tests.

- Check disabled: `cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-red.log` EXIT=0;
  `./RemotePluginAudioPortsTest outOfRangeChannelCountMessagesAreRefused refusedOutOfRangeChannelCountFailsTheHostInstance > logs/test-red.log` **RED_EXIT=2**:
  `in().channelCount()` was 65528 instead of 2 (`RemotePluginAudioPortsTest.cpp:851`), and
  `plugin.failed()` was FALSE (`:911`). This is exactly the wrapped `-8` -> 65528 of the finding.
- `git checkout -- src/core/RemotePlugin.cpp` (tree clean), rebuild (logs/build-green.log) EXIT=0, same run:
  **GREEN_EXIT=0**, 4 passed, 0 failed, 0 skipped (logs/test-green.log).

## Other findings

None.

Delegation: Haiku built `RemotePluginAudioPortsTest` and ran ctest and the direct binary
(exit codes verified by me from the logs; I reran ctest myself, test-3.log).

## Self-check

- Test fails with the product change reverted and passes with it: yes, RED_EXIT=2 vs GREEN_EXIT=0
  (section above; the fix pre-exists on the branch, so I reverted it by hand and restored it).
- Deterministic: both tests call `RemotePlugin::processMessage(...)` directly with injected
  `addInt(-1/-8/100000)` values on a `TestRemotePluginAudioPorts` stand-in. The failed-instance one
  steers the running state through the `CachedRunningState` friend seam. No client process, sleep or
  timing is involved.
- Fix at the cause and complete: the check sits at the wire boundary, before the cast
  (`RemotePlugin.cpp:1183-1204`). The deferred path (`:1205-1214`, `:727-735`) only receives
  validated values; the retired single-count ids are refused (`:1144-1172`); the VST client has
  `VstChannelCount.h:41-44`; project load is bounded at `AudioPortsModel.cpp:359-360`.
- No collateral damage: the bound is `MaxChannelsPerAudioBuffer`, the same ceiling the buffer
  (`AudioBuffer.cpp:227`) and the project loader already enforce, so no legitimate caller exceeds it.
  Saved data is untouched, since this is a live wire-message check.
- ALREADY-FIXED evidence: `src/core/RemotePlugin.cpp:1183-1217`, commit `2fe70d7460` is an ancestor
  of HEAD (exit 0), tests at `tests/src/core/RemotePluginAudioPortsTest.cpp:826` and `:882`.
