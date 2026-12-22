FIXED

# Cluster 5710-port - Send undo actions address channels by mutable index

## Verdict
REAL. The create-or-adjust send steps were already converted to persistent
channel ids (`recordMixerRouteStep` / `recordMixerSidechainStep`,
`src/core/ControlMixerSupport.cpp:354,384`, resolving via `liveRouteEnds` at
`src/core/ControlMixerSupport.cpp:280`), but the two route-REMOVE undo steps
in `src/core/ControlCommandsMixerRoutes.cpp` still captured the mutable
mixer positions (`mix_ch_t fromIndex/toIndex`) and replayed them verbatim:
`removeSidechainSend` (was `:280-283`) and `removeRegularSend` (was
`:334-347`). After a channel reorder/removal between the remove command and
its undo, the step recreated/deleted a route between DIFFERENT channels -
and with an out-of-range position it indexed `m_mixerChannels` unchecked
(`src/core/Mixer.cpp:1917-1918,1953-1954`). Channel moves are not journalled
(`Mixer::moveChannelLeft`, `src/core/Mixer.cpp:1611`), so a GUI reorder
between the two leaves exactly this stale step on top.

## Fix
`src/core/ControlCommandsMixerRoutes.cpp`: both remove steps now capture the
endpoints' persistent `ch-<n>` ids (`channelIdOf`) and resolve them to live
channels (`resolveMixerChannel`) when the step runs, doing nothing when an
endpoint is gone - the same pattern as `liveRouteEnds` and the
already-converted siblings (`setSendPan`, `setSendEnabled`,
`restoreEdges`). No command added or changed; undo stays one step.

## Regression tests (`tests/src/core/MixerListenTest.cpp`)
`aRouteRemoveUndoFollowsItsChannelsThroughARenumbering` and
`aSidechainRemoveUndoFollowsItsChannelsThroughARenumbering`: create a send
(0.37, pre-fader tap for sidechain), remove it, delete channel 2 straight on
the mixer (the endpoints renumber 1,3 -> 1,2), place a DIFFERENT send (0.61)
at the recorded positions (1,3), then `control.undo`. The removed send must
come back between its own channels and the 0.61 send must be untouched.
`clearProject()` empties the journal (`src/core/Song.cpp:2129`), so the
remove step is the only step and one undo runs it - deterministic, no
timing. (The cases live in `MixerListenTest`, which already hosts the
sibling reorder cases `aSendPanUndoFollowsItsChannelsThroughAReorder` /
`feedbackDisableUndoFollowsItsEndpointsAfterAReorder`; `MixingRoutingTest`
is at the file-length ratchet, which is why they were not added there.)

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5710-port.r2/logs)
Builds from the worktree root; ctest from `build/tests`. All exit codes
unpiped, recorded with each command.

| Step | Command | Exit | Log |
|---|---|---:|---|
| RED (test only) | `cmake --build build --target MixerListenTest -j4` | 0 | build-15.log |
| RED run | `ctest -R '^MixerListenTest$' --output-on-failure` | **8** | test-15.log is GREEN; RED is test-16.log (see 4b) |
| GREEN build | `cmake --build build --target MixerListenTest -j4` | 0 | build-13.log / build-17.log |
| GREEN run | `ctest -R '^MixerListenTest$' --output-on-failure` | 0 | test-15.log |
| 4b revert | `git diff -- src/core/ControlCommandsMixerRoutes.cpp > fix.patch && git apply -R fix.patch` | 0 / 0 | fix.patch (73 lines) |
| 4b RED build+run | `cmake --build build --target MixerListenTest -j4`; `ctest -R '^MixerListenTest$'` | 0 / **8** | build-16.log; test-16.log - both new cases FAIL (`restoredOk`), 15 passed |
| 4b restore | `git apply fix.patch`; rebuild | 0 / 0 | build-17.log |
| 4b GREEN run (family) | `ctest -R '^(MixerListenTest\|MixingRoutingTest\|MixerToolsTest\|PdcMixerTest)$'` | 0 | test-17.log |
| Full binary | `cmake --build build --target zene -j4` | 0 | build-18.log |
| Gates | `python3 .../feature_check.py <worktree>` | 0 | gates-2.log - RESULT: PASS (8 rows) |

Note on the first RED/GREEN pair: the same test text first ran in
`MixingRoutingTest` (test-1.log EXIT=8, test-2.log EXIT=0, 4b
test-3.log EXIT=8 / test-4.log EXIT=0), then moved to `MixerListenTest`
because the file-length gate flagged `MixingRoutingTest.cpp` at 539 code
lines - a NEW regression the gate refuses. The moved form was re-proven
above (build-16/test-16 RED, test-15/test-17 GREEN). The transient
failures/crashes during the move (test-7..14) were test-fixture defects
(stale journal position, double-delete in cleanup, index 3 out of range
with only 3 channels), each fixed in the test setup; none touched product
code.

## Self-check
- Fails without the fix, passes with it: 4b on the final test form -
  `git apply -R fix.patch` (EXIT=0), build-16.log EXIT=0, test-16.log
  ctest EXIT=8 (both new cases FAIL on `restoredOk`); `git apply fix.patch`
  (EXIT=0), build-17.log EXIT=0, test-15.log/test-17.log ctest EXIT=0.
- Deterministic: synchronous registry calls with fixed amounts (0.37/0.61),
  a synchronous `Mixer::deleteChannel(2)`, no sleeps, timers or threads;
  nothing renders audio.
- Cause and completeness: the two captured-position steps were the last
  send-undo steps of this family; every sibling was checked and already
  resolves persistent ids at replay - `recordMixerRouteStep` /
  `recordMixerSidechainStep` (`src/core/ControlMixerSupport.cpp:354,384`),
  send-enable (`src/core/ControlCommandsMixerTools.cpp:139-141`), send-pan
  (`src/core/ControlCommandsMixerListen.cpp:113-116`), feedback-disable
  (`src/core/ControlCommandsFeedback.cpp:185-201`). The immediate (non-undo)
  create/delete calls inside the two fixed handlers still use the live
  indices resolved at call time, which is correct.
- Collateral: no project/save format change; no new limits - a removed
  endpoint makes the step a no-op, matching `liveRouteEnds` semantics; undo
  remains one step; nothing on the audio thread changed (the closures run
  through the control registry on the UI thread); no control command added,
  so the ControlCommandsSnapshot canary is untouched.
- Realtime: nothing new allocates/locks/logs per period.

## Other findings
- `handleBusCreate`'s undo deletes `numChannels()-1` instead of the created
  bus by id (`src/core/ControlCommandsBus.cpp:112-119`) - the same
  stale-position family, but a channel-delete step, not a send step; out of
  scope here, listed for a follow-up.
- `Mixer::deleteChannelSend(mix_ch_t, mix_ch_t)` /
  `deleteSidechainSend(mix_ch_t, mix_ch_t)` index `m_mixerChannels`
  unchecked (`src/core/Mixer.cpp:1917-1918,1953-1954`); `findMixerRoute`
  was hardened for the same shape in new-p21-93, these two were not. The
  fixed steps now only pass live-resolved indices, so this job does not
  exercise them out of range.
