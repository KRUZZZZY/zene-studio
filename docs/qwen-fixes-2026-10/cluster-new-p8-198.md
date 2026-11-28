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

## Not done

No red run (fix reverted) was performed: the verdict is ALREADY-FIXED, so no new fix or new
test was written. The existing tests' red behaviour was not re-proved this session.

## Other findings

None.

Delegation: Haiku built `RemotePluginAudioPortsTest` and ran ctest and the direct binary
(exit codes verified by me from the logs; I reran ctest myself, test-3.log).
