FIXED

# Cluster new-p15-92: transport edges between two Link periods collapse into one

new-p15-92: FIXED

## Verdict: REAL

The edge counter showed that edges had happened, but nothing recorded *which* states they passed through. The old
`LinkAudioFollower::engagedPeriod()` set `edged = edges != m_seenEdges || rolling != m_wasRolling` and passed only the
final `rolling` to `takeChange()`. `takeChange()` set `change.playing = rolling ? 1 : 0`. In this tree that code is at
`src/core/LinkAudioFollower.cpp:283-296` before the fix, and the finding's line 178 points at the same function.
`applyPlaying()` (`src/core/AbletonLinkSession.cpp`, "Committed only when it CHANGES the session") then drops a
"playing" that the session already holds. A stop followed by a start before the next period therefore commits nothing,
and Link peers see neither edge.

This is not a corner case. `Song::startSongPlayback()` (`src/core/Song.cpp:1078-1112`) calls `stop()` and then starts
again whenever Play is pressed while the song plays. `playPattern()` and `playMidiClip()` do the same. Each of these
emits `playbackStateChanged` twice from one main-thread call. Whether peers see the restart depends only on whether an
audio period happens to fall between the two emits. The header's own contract (`include/LinkAudioFollower.h`,
`noteTransportEdge`: "a stop and a start inside ONE period look like no change at all there; this count makes every edge
visible") was not met.

## Fix

- `include/LinkAudioFollower.h:135-136,200`: the edge counter is replaced by a lock-free edge log,
  `std::atomic<std::uint64_t> m_transportLog`. The high 32 bits hold the edge count. In the low 32 bits, bit
  `count % 32` holds the state that edge left the transport in.
  - `noteTransportEdge()` keeps its signature, so the bridge's connection `src/core/AbletonLinkBridge.cpp:127` and
    `LinkPhaseLockTest` are unchanged. It records the state that `Song::processNextBuffer()` passes as `rolling`:
    `isPlaying()` (playing and not exporting) and `playMode() == Song`.
  - A new overload, `noteTransportEdge(bool)`, takes the state directly.
  - The producer is a CAS loop (`src/core/LinkAudioFollower.cpp:193`), so it stays correct even if two threads note
    edges.
- `src/core/LinkAudioFollower.cpp:61` `scanEdges()` and `:298` `nextEdge()`, on the audio thread: Link takes one
  start/stop state per commit, so the queued edges go out one *change* per period, in order. When a change is followed
  by another queued change (stop then start), this period commits the first change and leaves the rest queued. That
  case also covers one change that differs from the state the song is in now. Edges that do not change the state are
  passed over, as before. When no further change is queued, the behaviour is exactly the old one: commit the
  transport's state if anything was noted or `rolling` changed.
- `src/core/LinkAudioFollower.cpp:288,325` `holdForEdge()`: in the period that announces a state the transport has
  already left, the phase lock is reset. A song that is playing again returns `Hold`: it renders nothing and stays where
  it restarted, just as it would have stood still through a stopped period. The next period commits the start and locks
  from there with `started=true`, the same sequence as when the two edges fall in separate periods. A song that is not
  rolling releases the rate as before.
- Realtime: the audio-thread path is one atomic acquire load, a loop over at most 32 bits, and plain member writes. It
  does not allocate, lock, wait or log. `LinkPhaseLockTest::theFollowerPeriodDoesNotAllocate` still passes (see the
  family run below).

## Regression test

`tests/src/core/LinkTransportEdgeTest.cpp:68` `restartBetweenPeriodsReachesTheSession` is a new executable, built only
with `LMMS_HAVE_ABLETON_LINK` (`tests/CMakeLists.txt`). It runs `RUN_SERIAL`, like the other tests that enable a Link
session. The test:
1. Enables a real session (`:78`), attaches the follower and plays a joining period.
2. Calls `playSong()` and runs a period. The session is now playing.
3. Calls `stop()` then `playSong()`, noting both edges, then runs a period. The session must now be **stopped**.
4. Runs one more period. The session must be **playing** again.

It is not placed in `AbletonLinkSessionTest` because that executable segfaults on this host before reaching new slots
(see Other findings).

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-92.r1/logs`)

| step | command | EXIT | log |
|---|---|---|---|
| RED build | `cmake --build build --target LinkTransportEdgeTest -j4` | 0 | 04-build-red.log |
| RED | `cd build/tests && ctest -R LinkTransportEdgeTest --output-on-failure` | 8 | 05-test-red.log (`'!stoppedBetween' returned FALSE`) |
| GREEN build | `cmake --build build --target zene LinkTransportEdgeTest LinkPhaseLockTest -j4` | 0 | 30-build-green.log |
| GREEN ×40 | `ctest -R LinkTransportEdgeTest --repeat until-fail:40 --output-on-failure` | 0 | 31-test-green-repeat40.log (40/40 passed) |
| family | `ctest -R 'LinkPhaseLockTest\|LinkAudioStreamTest\|LinkAudioCodecTest\|LinkTransportEdgeTest' --output-on-failure` | 0 | 32-test-family.log (4/4) |
| 4b revert | `git diff -- include/LinkAudioFollower.h src/core/LinkAudioFollower.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | — |
| 4b build | `cmake --build build --target zene LinkTransportEdgeTest -j4` | 0 | 33-build-revert.log |
| 4b RED | `ctest -R LinkTransportEdgeTest --output-on-failure` | 8 | 34-test-revert.log (`'!stoppedBetween' returned FALSE`) |
| 4b reapply | `git apply logs/fix.patch` | 0 | — |
| 4b build | `cmake --build build --target zene LinkTransportEdgeTest -j4` | 0 | 35-build-reapply.log |
| 4b GREEN | `ctest -R LinkTransportEdgeTest --output-on-failure` | 0 | 36-test-reapply.log |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | 38-feature-check.log (all 8 rows PASS) |

`ctest -R Link -j4` (24-test-link-all.log, run before the final test change) also fails two tests. Both fail the same
way with the fix reverted, so neither is caused by this change:
- `AbletonLinkSessionTest` segfaults. With the fix reverted the log is 27-revert-AbletonLinkSessionTest.log, EXIT 8.
- `ControlLinkCommandsTest` reports "Not Run": its python driver's binary was not built here. With the fix reverted the
  log is 27-revert-ControlLinkCommandsTest.log, EXIT 8.

## Self-check

- **The test fails without the fix and passes with it.** With the product change reverted (`git apply -R` of
  `fix.patch`) the test gives EXIT 8, failing on `'!stoppedBetween' returned FALSE` (34-test-revert.log). Re-applied,
  it gives EXIT 0 (36-test-reapply.log). The first RED run also gave EXIT 8 (05-test-red.log).
- **The test is deterministic.** It has no sleeps and no timeouts, and runs on one thread: the test thread acts as the
  audio thread, and the edges are noted by direct `noteTransportEdge()` calls between periods. Two properties of Link
  were made explicit:
  1. The session is enabled. Only an enabled Link serves this thread's own commits back to its next capture: when it
     is disabled, `makeRtTimestamp()` returns 0 (`src/3rdparty/ableton-link/link/include/ableton/link/Controller.hpp`,
     `clientStateRtSafe`/`makeRtTimestamp`), and the capture reads the application state, which another Link thread
     updates later. That was a real race in an earlier draft.
  2. Link keeps a start/stop commit only when its microsecond timestamp is strictly later than the previous one
     (`Controller.hpp:85-92`, `selectPreferredStartStopState`). The helper `period()` (`LinkTransportEdgeTest.cpp:49`)
     therefore waits until the Link clock has moved past the moment it was called before running the period. That wait
     always ends within one microsecond tick, and it is ordering, not timing. Real periods are milliseconds apart. An
     earlier draft without this wait failed 1 run in 4 (22-test-green-repeat.log). With it, 40/40 runs pass
     (31-test-green-repeat40.log).
- **The fix is at the cause and complete.**
  - Producer: the only product producer is the `playbackStateChanged` connection at `src/core/AbletonLinkBridge.cpp:127`.
    It is unchanged, and its parameterless call now records the state. Song's emitters are `src/core/Song.cpp` lines
    1111 (start), 1163 (pattern), 1188 (MIDI clip), 1243 (pause toggle) and 1341 (stop). Each emits after its state is
    set, so the recorded state is the one the audio thread will see.
  - Consumer: the only consumer is `engagedPeriod()`. The joining path uses `edgeCount()` of the same log
    (`LinkAudioFollower.cpp`, the `!m_wasEngaged` block), and `disengaged()` does not read edges. The pattern and
    MIDI-clip play modes record `false`, which is the same predicate `Song::processNextBuffer()` uses for `rolling`, so
    a pattern restart does not announce a spurious start.
  - Test call site: the only other caller is `LinkPhaseLockTest.cpp:264`. That test is unchanged and passes.
  - Siblings: the session's `applyPlaying()` dedup is left as it is. It is still right that a start this engine made
    *because* the session started is not echoed back.
- **No collateral damage.**
  - Nothing is saved or loaded: the log is runtime-only follower state, so projects load exactly as before.
  - No limit or check is added for callers to hit. The 32-edge window only bounds how far back the audio thread can
    read. More than 32 edges between two periods is not reachable from a UI. If it ever happens, the older edges are
    treated as past, which is the old collapsing behaviour.
  - No control command was added. Behaviour with one edge per period, or with no edges, is unchanged.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED.

## Delegation

- Sonnet (2 starts): wrote the regression slot from my design, then moved it into its own executable and registered it
  (logs 01-05).
- Haiku (3 starts): ran every build, test, family run and 4b revert/reapply sequence (logs 10-36), plus the first
  feature_check run (37-feature-check.log, EXIT 1). Both of its FAIL rows were the manifest recipe not yet deriving the
  untracked new test file; they passed once the file was staged.
- DeepSeek (1 call): ran the final feature_check. Its sandbox could not write the log folder, so I copied its log into
  38-feature-check.log.
- I diagnosed the bug, designed and wrote the product fix, found both Link-related test artifacts and made the two test
  edits for them (`session.enable`, `period()`), and wrote this report. I wrote the product fix myself because its
  lock-free edge-log design had to be exact; the specification would have been as long as the code.

## Other findings

- `tests/src/core/AbletonLinkSessionTest.cpp`: when multicast is not delivered, `joinBoth()` calls `QSKIP` inside a
  helper. That returns only from the helper, so `twoParticipantsFormOneSession` goes on to call `m_a->numPeers()` on a
  null session and the executable segfaults (24-test-link-all.log, 27-revert-AbletonLinkSessionTest.log). It happens
  with and without this fix. It is not fixed here.
- `ControlLinkCommandsTest` is listed by `ctest -R Link` but its executable was not in this build tree ("Not Run").
