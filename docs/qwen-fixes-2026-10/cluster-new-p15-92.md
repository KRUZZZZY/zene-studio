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

## Round 1 commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-92.r1/logs`)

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

## Round 2: the review's two findings

### 1. Start/stop sync disabled: a restart was held (regression, fixed)

Round 1 took the queued-edge path whatever the sync setting. `nextEdge()` found two changes and returned
`intermediate`, `engagedPeriod()` returned `holdForEdge()` = `Hold`, and `Song::processNextBuffer()` (`src/core/Song.cpp:496`)
skipped rendering, even though `takeChange()` sends nothing to Link when sync is off. Now `nextEdge()`
(`src/core/LinkAudioFollower.cpp:315`) takes the queued path only when `m_startStopSync` is on. With sync off, one period
consumes every noted edge and follows the transport's own state, exactly as before round 1: a restart reaches the phase lock
as `started`, and any Hold is the lock's own count-in, counted in `reading().holds`.

### 2. The bridge replayed the follower's own queued stop into the restarted song (fixed)

`AbletonLinkBridge::followStartStop()` (`src/core/AbletonLinkBridge.cpp:200-212`) used to read the queued intermediate STOP,
committed by the audio thread for a stop+restart, as a session change and call `song->stop()` on the song that had already
restarted. The fix:
- **Publish.** Before it commits a queued (intermediate) edge, the follower publishes it with `publishQueuedEdge()`
  (`src/core/LinkAudioFollower.cpp:285,332`). The ring has 4 slots of `hostUs * 2 + playing`, with an atomic count.
  The store is a release and happens BEFORE the commit. So the application thread that sees the committed state through
  Link's FIFO and client-state mutex also sees the entry. On the audio thread this is one relaxed and one release store,
  with no allocation, lock or log.
- **Match.** `LinkAudioFollower::queuedEcho(playing, startTimeUs)` (`:339`, declared `include/LinkAudioFollower.h:157`)
  matches a session start/stop state against those entries, to within 10 µs.
  - Alone, Link returns the committed time exactly. `AbletonLinkSession.cpp` `applyPlaying()` passes `at`, and `pointOf()`
    reads `timeForIsPlaying()`.
  - With peers, Link may carry it through the session's beats and ghost time and back
    (`src/3rdparty/ableton-link/link/include/ableton/link/Controller.hpp`, `mapStartStopStateFromSessionToClient`). That round
    trip rounds to whole microseconds at each step.
  - Two periods' host times are at least a period (about a millisecond) apart.
- **Ignore.** `followStartStop()` ignores a matching state (`src/core/AbletonLinkBridge.cpp:209`): the song has already left
  it, and the next period commits the song's real state. Every other session change is followed as before. The check sits
  after the existing `m_lastSessionPlaying` and `song->isPlaying()` tests, so it only ever stops the bridge from reversing a
  restarted song.

**A Link behaviour found on the way.** While Link applies an alone start that re-maps the beat grid, its application side
can show the previous start/stop state again for a moment. `Controller.hpp:355-372` (`updateSessionTiming`) rewrites the
client start/stop state from the session's before `handleClientState` stores the new one (`:443-457`). After a queued stop,
that flicker is a mapped-back copy of the queued stop itself, so `queuedEcho()` masks it as well.

### Round 2 tests (`tests/src/core/LinkTransportEdgeTest.cpp`, all in the existing file)

- `aRestartWithoutStartStopSyncIsNotHeld`: sync off, a stop and restart between two periods. The period after it may return
  Hold only as the phase lock's count-in, i.e. with `reading().holds` incremented. Round 1 returned an uncounted edge Hold.
- `theBridgeDoesNotReplayAQueuedStop`: the reviewer's sequence, with a real `AbletonLinkBridge` (its own enabled session,
  start/stop sync on) and `bridge.service()` between the two queued commits.
  1. Start, then settle and serve, so the bridge knows the session plays.
  2. Stop and restart. The period commits the queued STOP; the test waits until the application side shows it, then calls
     `service()`. The song must still be playing.
  3. The next period commits the START. The test serves it; the song is playing.
  4. A session START that no queued edge stands behind must still be followed. No peer can be formed on this host
     (multicast is not delivered; `AbletonLinkInteropTest` skips for that reason), so a period that sees the transport
     rolling with no noted edge commits a plain start. The test serves until the bridge acts, at most 1000 services (a
     count, not a clock), because of the flicker described above.
  Waits are on Link's state (`waitForSessionPlaying`, `settleTheStart`), never on a clock. `settleTheStart` commits a tempo
  after the first start and waits until the application side shows it. Link applies the audio thread's commits in order,
  so at that point the start's own update has finished, and step 2 is a real *change* for the bridge in every run. That
  is what makes the reverted run fail 10/10.
- The round-1 slot `restartBetweenPeriodsReachesTheSession` is kept unchanged. Only the `period()` helper now returns the
  `LinkPeriod` and takes the session it reads Link's clock from.

### Round 2 commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-92.r2/logs`)

The product files are `include/LinkAudioFollower.h`, `src/core/LinkAudioFollower.cpp` and `src/core/AbletonLinkBridge.cpp`.

| step | command | EXIT | log |
|---|---|---|---|
| build | `cmake --build build --target zene LinkTransportEdgeTest LinkPhaseLockTest -j4` | 0 | 30-build-green.log |
| GREEN | `cd build/tests && ctest -R LinkTransportEdgeTest -V` | 0 | 31-test-green.log (5 passed, 0 failed) |
| GREEN ×40 | `ctest -R LinkTransportEdgeTest --repeat until-fail:40 --output-on-failure` | 0 | 32-test-green-repeat40.log (40 runs) |
| 4b revert | `git diff -- include/LinkAudioFollower.h src/core/LinkAudioFollower.cpp src/core/AbletonLinkBridge.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b build | `cmake --build build --target zene LinkTransportEdgeTest -j4` | 0 | 33-build-revert.log |
| 4b RED | `ctest -R LinkTransportEdgeTest -V` | 8 | 34-test-revert.log (3 passed, 2 failed, quoted below) |
| 4b RED ×10 | `ctest -R LinkTransportEdgeTest --repeat until-pass:10 --output-on-failure` | 8 | 35-test-revert-repeat10.log (10 runs, all failed) |
| 4b reapply | `git apply logs/fix.patch` | 0 | — |
| 4b build | `cmake --build build --target zene LinkTransportEdgeTest LinkPhaseLockTest -j4` | 0 | 36-build-reapply.log |
| 4b GREEN | `ctest -R LinkTransportEdgeTest -V` | 0 | 37-test-reapply.log (5 passed, 0 failed) |
| family | `ctest -R 'LinkPhaseLockTest\|LinkAudioStreamTest\|LinkAudioCodecTest\|LinkTransportEdgeTest\|AbletonLinkInteropTest' --output-on-failure` | 0 | 39-test-family.log (5/5) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | 40-feature-check.log (all 8 rows PASS) |

The two failures in the RED run (34-test-revert.log):
- `FAIL! aRestartWithoutStartStopSyncIsNotHeld() 'verdict != LinkPeriod::Hold || after.holds > before.holds' returned FALSE`
- `FAIL! theBridgeDoesNotReplayAQueuedStop() 'outcome.playingAfterEcho' returned FALSE. (the bridge played this instance's own queued stop back into the restarted song)`

Earlier round-2 attempts are kept in the log folder: 10-29 are runs of the test before the two fixes to it described
above. With the fix applied, the first draft of the step-4 stand-in, a plain stop, failed
(`'outcome.followedStop' returned FALSE`, 11-test-green.log): from back-to-back test periods its host time could fall
inside the first tolerance of 1 ms. That led to the 10 µs tolerance and to the start stand-in. The draft with the start
stand-in then failed intermittently (22-test-green-repeat.log, `'outcome.followedStart' returned FALSE`) because of the
Link flicker, which led to the bounded serve loop and `settleTheStart`.

## Self-check

- **The regression tests fail without the fix and pass with it.**
  - Round 2: with this round's product change reverted (`git apply -R fix.patch`), the run gives EXIT 8, with the two new
    slots failing (34-test-revert.log). It failed 10 of 10 runs (35-test-revert-repeat10.log, EXIT 8). Re-applied, it gives
    EXIT 0 with 5/5 slots passing (37-test-reapply.log), and EXIT 0 over 40 repeats (32-test-green-repeat40.log).
  - Round 1: the original slot `restartBetweenPeriodsReachesTheSession` failed against the base code with EXIT 8
    (`r1/logs/34-test-revert.log`) and passed with EXIT 0 (`r1/logs/36-test-reapply.log`). It still passes in 37-test-reapply.log.
- **The tests are deterministic.**
  - No sleeps and no timeouts.
  - The test thread plays the audio thread, so periods run exactly when the test calls them.
  - The tests wait on Link's own state, not on time: `waitForSessionPlaying` waits for the application-side playing state,
    and `settleTheStart` waits for a tempo committed after the start to show.
  - `period()` waits only for Link's microsecond clock to tick past the call. Link keeps a start/stop commit only when its
    timestamp is strictly later (`Controller.hpp:85-92`).
  - The serve loop in step 4 is bounded by a count (1000 services), not a clock.
- **The fix is at the cause and complete.**
  - The queued-edge path is gated by start/stop sync in its single source, `nextEdge()`. `takeChange()` already sent
    nothing without sync.
  - Echoes are published only where intermediate commits are made (`engagedPeriod`, `:285`).
  - The only consumer of a session start/stop change is `AbletonLinkBridge::followStartStop()`; `service()` is its only
    caller, and it is the one place that turns a session state into `song->playSong()` or `song->stop()`. The tempo path
    (`followSessionTempo`) is untouched.
  - `setStartStopSync()` on the bridge already resets `m_lastSessionPlaying`, and the follower reads the sync flag every
    period, so turning sync on or off between periods takes effect at the next period.
  - Without Link, the follower compiles against `AbletonLinkSessionStub.cpp`. The new API takes plain values, and
    `LinkPhaseLockTest` builds and passes (39-test-family.log).
- **No collateral damage.**
  - Nothing is saved or loaded, so projects load as before.
  - No limit is added for other callers to exceed. The 4-slot ring only bounds how many queued edges the bridge can still
    recognise. Four restarts within one 25 ms bridge service interval are not reachable by hand.
  - With sync off, behaviour is the pre-round-1 behaviour.
  - A session change that is not one of this follower's queued edges is followed as before (step 4 of the bridge test).
    `AbletonLinkInteropTest` passes, but its peer cases skip on this host for lack of multicast.
  - No control command was added (no ControlCommandsSnapshot change).
  - Realtime: the audio thread gains two atomic stores per queued edge.
  - Concurrency: the release/acquire pair on `m_queuedEchoCount`, ordered before the commit, is argued above. TSan does not
    run on this box.
- **ALREADY-FIXED / FALSE-POSITIVE.** Not applicable: the verdict is FIXED.

## Delegation

- Round 1:
  - Sonnet wrote the first regression slot and moved it into its own executable.
  - Haiku ran every build and test (r1 logs 10-36).
  - DeepSeek ran a gate check.
- Round 2:
  - Sonnet (1 start) wrote the two new slots and their helpers from my design. Its build stopped on my product typo: a local
    named `slots`, which collides with Qt's macro. I fixed that myself.
  - Haiku (4 starts) ran every build, test, repeat, 4b revert/reapply, family run and gate run (r2 logs 10-40).
  - I wrote the product changes (sync gate, echo ring, bridge check) and both test fixes for Link's behaviour (the start
    stand-in with the bounded serve loop, and `settleTheStart`). Each was smaller than a request would have been.

## Other findings

- `tests/src/core/AbletonLinkSessionTest.cpp`: when multicast is not delivered, `joinBoth()` calls `QSKIP` inside a helper.
  That returns only from the helper, so `twoParticipantsFormOneSession` goes on to dereference a null session and the
  executable segfaults. This happens with and without this fix (r1 logs 24 and 27).
- Ableton Link's application-side start/stop flicker while an alone start re-maps the grid (`Controller.hpp:355-372`
  against `:443-457`, described above). A bridge service that samples it could see the old state for a moment. At the
  25 ms service interval, two samples cannot land inside a window that lasts microseconds, and after a queued stop
  `queuedEcho()` masks it. Not changed here.
- `ControlLinkCommandsTest` was "Not Run" in round 1 because its binary was not in this build tree.
