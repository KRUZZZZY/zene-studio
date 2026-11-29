FALSE-POSITIVE

5259: "Claimed zones can silence notes that have no per-note buffer" (src/core/RackZoneFeed.cpp, finding line 100; `run()` is in include/RackZoneFeed.h:83-101)

## Why the finding does not hold

The finding says that when `run()` returns true for a claimed note that rendered nothing, "the instrument's common-path sound can be silenced". The only thing the caller does with a true result does not touch the common path:

- **What the caller silences.** `AudioBusHandle::doProcessing` calls `if (zoneFeed.run(m_playHandles, m_buffer, gain)) { m_bus.silenceAllChannels(); }` (src/core/AudioBusHandle.cpp:246-247). `m_bus` is only a view over `m_buffer` (`m_bus(&m_trackChannels, 1, 0)`, src/core/AudioBusHandle.cpp:79; include/AudioBusHandle.h:198-199), and `m_buffer` is the `scratch` span passed to `run()`. So the call zeroes the scratch block the zone feed used, and nothing else.
- **Nothing of the common path is in that block yet.** `m_bus.silenceAllChannels()` already ran at src/core/AudioBusHandle.cpp:234, before the feed. The common path is added only afterwards, by `mixPlayHandle` over the play handles' own buffers (src/core/AudioBusHandle.cpp:248-264). The silence at :247 comes before it, so it cannot remove what the loop adds.
- **A single-streamed instrument's sound is not in a note buffer.** Its notes are created with `setUsesBuffer(false)` (src/core/NotePlayHandle.cpp:127-130), and `PlayHandle::doProcessing` then calls `play()` with an empty span (src/core/PlayHandle.cpp:56-65). The instrument's own stream comes through its own play handle, which the loop at src/core/AudioBusHandle.cpp:263-264 mixes after the silence. `RackZoneFeed::addNote` returns false for such a note (`!handle->usesBuffer()`, src/core/RackZoneFeed.cpp:125) and `renderChain` then delivers nothing for it (src/core/RackZoneFeed.cpp:139, include/RackZoneFeed.h:95-97). `releaseClaimed` calls `releaseBuffer()` on a handle that has no buffer, which does nothing.
- **Stated contract.** The header says that for an instrument with no per-note buffers "its notes stay on the common path" (include/RackZoneFeed.h:61-63), and that `run()` returns true when any note was claimed, with `scratch` "for the caller to silence" (include/RackZoneFeed.h:85-86). The return value is about the scratch block, not about the common path. A note that was claimed but rendered nothing leaves the scratch block already empty, so zeroing it again changes nothing.

So the audible effect the finding describes cannot occur. Changing `run()` to return "something was routed" would change which notes `releaseClaimed` releases (src/core/RackZoneFeed.cpp:150-156) and would break the existing test `aBufferOfTheWrongSizeIsNotAddedButStillReleased` (tests/src/core/RackZoneFeedRunTest.cpp:201-218), which pins that claimed notes are released and `run()` returns true.

## Decision and scope

- No product code changed and no regression test was added: there is no behaviour to fix, so a test could not fail without a fix.
- Verification here is by reading the code at the lines above. I did not run a test that drives `AudioBusHandle::doProcessing` with a single-streamed instrument and a sample-less zone; that is unverified by execution.

## Commands run and exit codes

| Command | EXIT | Log |
| --- | --- | --- |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (all PASS, 0 changed files) | `gates-1.log` |

Delegation: none. No build or test run was needed for a read-only verdict; the one gate run was a single command.

## Other findings

- `RackZoneFeed::releaseClaimed` releases a claimed note's buffer even when `addNote` could not add it (wrong block size). The block size always equals the period size in production, so this is not reachable there, and an existing test pins it.

## Self-check

- **Regression test fails without the fix and passes with it:** not applicable. The verdict is FALSE-POSITIVE, no product code changed, and no test was added (the diff of this branch against its base is this report only).
- **Deterministic test:** not applicable, no test added.
- **Fix at the cause and complete:** not applicable, no fix. The only caller of `run()` in product code is src/core/AudioBusHandle.cpp:247; the other users are tests (tests/src/core/RackZoneFeedRunTest.cpp, tests/src/core/RackZoneRoutingTest.cpp). I found no other caller with the fff search.
- **No collateral damage:** nothing changed, so saved data and other callers load and behave as before.
- **Verdict evidence (FALSE-POSITIVE):** src/core/AudioBusHandle.cpp:79 and include/AudioBusHandle.h:198-199 (`m_bus` is a view over `m_buffer`, the scratch block), src/core/AudioBusHandle.cpp:234 (bus already silenced before the feed), :247 (the only effect of a true result is zeroing that block), :248-264 (common path mixed in afterwards); src/core/NotePlayHandle.cpp:127-130 and src/core/PlayHandle.cpp:56-65 (single-streamed notes have no per-note buffer); include/RackZoneFeed.h:61-63 and :83-86 (the contract). Not verified by execution.
