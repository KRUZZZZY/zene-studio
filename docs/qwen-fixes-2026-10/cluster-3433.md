ALREADY-FIXED

# Cluster 3433: VST MIDI bursts can overrun fixed event arrays

## Verdict and evidence

The overrun is closed on this branch by `ca5b95981d fix(vst-client): cap the per-period MIDI queue and sort it without allocating (cluster 3433, 3434)`. `git merge-base --is-ancestor ca5b95981d HEAD` returned 0, so the commit is an ancestor of HEAD (`23cd3568d9`).

Current code in `plugins/VstBase/RemoteVstPlugin.cpp`:
- `:43` `MIDI_EVENT_BUFFER_COUNT 1024`. `:466-467` are per-instance `m_eventsBuffer` / `m_midiScratch`, sized with it.
- `:514` the queue is `reserve()`d to the cap in the constructor.
- `:1164` `processMidiEvent()` appends through `vst::appendBounded( m_midiEvents, vme, MIDI_EVENT_BUFFER_COUNT, m_droppedMidiEvents )`. This is the only producer of `m_midiEvents`. A full queue drops the newest event and counts it (`plugins/VstBase/VstMidiEventBatch.h:71-80`).
- `:1058` `process()` clamps again: `count = std::min(m_midiEvents.size(), MIDI_EVENT_BUFFER_COUNT)`. `:1062` sets `numEvents = count` and `:1064-1068` loops to `count`, so no write goes past either array.

The finding's `vme` / `events->events` write-past-end cannot happen: the queue is capped at 1024 on entry, and the copy-out loop is capped at 1024 again.

## Regression test (existing)

`tests/src/core/VstMidiEventBatchTest.cpp:149` `queueCapsAndCountsDrops`: pushes 12 events into a capacity-8 queue. It checks that the size is 8, 4 are dropped, the newest are the ones dropped, and no allocation happens. It was added with the fix commit. Its red/green was not re-proven this session because there is no product change to revert.

## Commands (this session)

- `cmake --build build --target VstMidiEventBatchTest -j4 > .../logs/build-1.log 2>&1` -> EXIT=0 (run by Haiku)
- `cd build/tests && ctest -R VstMidiEventBatch --output-on-failure > .../logs/test-1.log 2>&1` -> EXIT=0, `VstMidiEventBatchTest` Passed, 1/1 (run by Haiku)
- `cd build/tests && ctest -R VstMidiEventBatch > .../logs/test-2.log 2>&1` -> EXIT=0 (rerun by me, to capture the exit code)

## Self-check

- Red/green with the product change reverted: not applicable. No product change was made, so there is nothing to revert; the verdict is ALREADY-FIXED. The existing test `queueCapsAndCountsDrops` passes on current HEAD (EXIT=0 above). Its red run against the pre-fix code was not re-done this session.
- Determinism: the test uses a fixed capacity of 8 and 12 injected `Event{i,i}` values, and the allocation probe counts allocations. There are no clocks, sleeps or threads.
- Fix at the cause and complete: `processMidiEvent` (`RemoteVstPlugin.cpp:1164`) is the only place that appends to `m_midiEvents`, and `process()` (`:1058`) is the only reader. Both are capped by `MIDI_EVENT_BUFFER_COUNT`.
- Collateral damage: no change this session. The cap drops only events past 1024 in one period, which is the size of the arrays the VST host call reads.
- ALREADY-FIXED evidence: `plugins/VstBase/RemoteVstPlugin.cpp:1058,1062-1068,1164` and `plugins/VstBase/VstMidiEventBatch.h:71-80`.
- Gates: `feature_check.py` could not run. Its baseline step does `git -C .../gate-baselines/tree checkout --detach 23cd3568d9`, and bunny-guard refused it ("not allowed in a Bunny lane"); the script then crashed with CalledProcessError, EXIT=1 (log `gates-1.log`). `submit_check.py` reports this as `FAIL gates`. I did not work around it. This session changed only the report, so it adds nothing for the gates to flag.

Delegation: Haiku built `VstMidiEventBatchTest` and ran the ctest family; I verified its logs.

## Other findings

None.
