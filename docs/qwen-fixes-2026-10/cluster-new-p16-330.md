FIXED

# cluster new-p16-330: a queued collaboration snapshot can replace the project after disconnect

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-330`, branch
`bugs/qwen-new-p16-330`. The code was read and tested at the branch's pre-fix HEAD `34b5e30a24` (also the job's
merge base `050/m0-train-56`); the fix is in the commit that carries this report.

## Verdict: REAL

The finding points at `src/core/CollabClient.cpp:195`. At HEAD `34b5e30a24` the receive path had four holes, all of
the shape "a frame is applied although the session that carried it is gone":

| where (pre-fix) | what it did |
| --- | --- |
| `src/core/CollabClient.cpp:195-202` `onClosed()` | set `State::Failed`, but left `m_backlog`, `m_backlogBytes` and the running `m_drain` timer alone |
| `src/core/CollabClient.cpp:204-217` `onMessage()` | appended the frame to the backlog and drained it without looking at `m_state` |
| `src/core/CollabClient.cpp:219-229` `drainBacklog()` | dispatched every queued entry whenever `loopLevel() <= 1`, whatever the state |
| `src/core/CollabClient.cpp:249-272` `onSnapshot()` | called the snapshot sink, which replaces the local project, with no state check |
| `src/core/CollabClient.cpp:317-325` `onBye()` | the same hole as `onClosed()`: peers cleared, backlog and timer kept |

The state those functions read lives in `include/CollabClient.h:141-143` (`m_backlog`, `m_backlogBytes`, `m_drain`).
`leave()` already cleared the backlog (`src/core/CollabClient.cpp:164-166`) but did not stop the timer.

The reproduction the finding describes is a nested event loop: `drainBacklog()` only dispatches while
`QThread::currentThread()->loopLevel() <= 1`, so a frame that arrives while a handler or modal dialog runs a deeper
loop stays in `m_backlog` and `m_drain` (50 ms, single shot) is started. If the host then closes the link (or says
goodbye) before that loop ends, `onClosed()`/`onBye()` marked the session failed but the queued snapshot was still
dispatched afterwards and `onSnapshot()` handed it to the sink, replacing the project that is local again.

## The fix

One product file: `src/core/CollabClient.cpp`. The client's receive side now only applies what a joined session sent,
and every way out of a session drops what it queued.

- `src/core/CollabClient.cpp:214` `onMessage()` returns unless `m_state == State::Joined`: a frame the transport
  delivered after a close belongs to no session and reaches neither the snapshot nor the command sink.
- `src/core/CollabClient.cpp:201-203` `onClosed()` clears `m_backlog`/`m_backlogBytes` and stops `m_drain`.
- `src/core/CollabClient.cpp:334-337` `onBye()` does the same: the host ended the session.
- `src/core/CollabClient.cpp:167` `leave()` stops the timer beside the backlog it already cleared.
- `src/core/CollabClient.cpp:232` `drainBacklog()` returns unless joined, its loop re-checks the state after every
  dispatch (`:234`), and it only restarts the timer while the session is still joined (`:240`), so a dispatch that
  closes the session ends the drain instead of applying the entries behind it.

Both other ways the state leaves `Joined` are covered: `onClosed()`, `onBye()` and `leave()` are the only ones
(`setState(State::Failed, ...)` also runs at `:134` and `:181`, but only while `State::Connecting`, where the backlog
is empty because `onMessage` is only connected to `CollabLink::received` in `onEncrypted` (`:190`)). No header changed, no sequence validation, no `CollabLink`, no
`CollabSession`, no TLS test: the friend seam that already exists (`include/CollabClient.h:54`,
`friend struct CollabClientTestAccess`) was extended in the test instead of adding a second friend, so
`include/CollabClient.h` is byte-identical to the base.

## Regression test

`tests/src/core/CollabTransportTest.cpp` (already the transport test file for this area), three transport-free slots
that never touch a socket, key or timer:

| test | drives | asserts |
| --- | --- | --- |
| `CollabTransportTest::lifecycleCloseDropsQueuedSnapshot` (`:409`) | joined state, a queued snapshot applied by an explicit drain (positive control), another queued, then `onClosed()` | the drain timer is stopped, the backlog and its byte count are empty, a later `drainBacklog()` applies nothing, `hasSnapshot()` is false |
| `CollabTransportTest::lifecycleByeDropsQueuedSnapshot` (`:430`) | the same, then `onBye()` | the same, plus the goodbye notice |
| `CollabTransportTest::lifecycleClosedSessionRejectsLateMessage` (`:448`) | a frame through `onMessage()` while joined (applied), then `onClosed()`, then another frame | nothing is queued or applied after the close, the state stays `Failed` |

The seam is `CollabClientTestAccess` in `tests/src/core/CollabTransportTest.cpp:78-145`:
`pretendJoined`, `queueFrame`, `deliverFrame`, `closeSession`, `byeSession`, `drain`, `draining`, `backlogSize`,
`backlogBytes`. Nothing is timed: `queueFrame` appends the frame and starts the timer exactly as `onMessage()` does,
the test calls `drainBacklog()` itself, and `QTimer::isActive()` is read without an event loop, so the outcome cannot
depend on wall-clock time or a race.

`tests/src/core/CollabTransportTestParts1.h:29-33`: the fixture's `init()` resets `m_got` and returns before the
TLS-PSK probe for slots whose name starts with `lifecycle`, so the three cases run on a host without TLS-PSK as well.
The pre-existing `QSKIP` in `init()` is untouched and still guards only the transport cases.

Registration: `tests/upstream-modifications.txt` gains one reason line for
`tests/src/core/CollabTransportTest.cpp`. `src/core/CollabClient.cpp` and `tests/src/core/CollabTransportTest*.h`
are fork sources and already listed in `tests/fork-sources.txt`.

## Commands, with the exit codes they printed

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-330.r7/logs`.

Build and RED (the test file only, before the product change):

```
cmake --build build --target CollabTransportTest -j4 > .../logs/10-build-red.log 2>&1        # EXIT=0
./CollabTransportTest lifecycleCloseDropsQueuedSnapshot lifecycleByeDropsQueuedSnapshot \
    lifecycleClosedSessionRejectsLateMessage > .../logs/11-test-red.log 2>&1                  # EXIT=3
```

The first RED run (`11-test-red.log`) failed for a fixture reason as well: `init()` returned before `m_got` was
reset, so the three slots shared their sink log. `m_got = Received()` was moved above the bypass
(`CollabTransportTestParts1.h:29`), and the RED proof below was taken again with the corrected test.

Step 4b, the proof that the test catches the bug (product hunks only):

```
git diff -- src/core/CollabClient.cpp > .../logs/fix.patch                                     # DIFF_EXIT=0 (66 lines)
git apply -R .../logs/fix.patch                                                                # REVERT_EXIT=0
cmake --build build --target CollabTransportTest -j4 > .../logs/14-build-unfixed.log 2>&1       # BUILD_EXIT=0
cd build/tests && ./CollabTransportTest lifecycleCloseDropsQueuedSnapshot \
    lifecycleByeDropsQueuedSnapshot lifecycleClosedSessionRejectsLateMessage \
    > .../logs/15-test-red.log 2>&1                                                            # TEST_EXIT=3
git apply .../logs/fix.patch                                                                   # APPLY_EXIT=0
cmake --build build --target zene CollabTransportTest -j4 > .../logs/16-build-green.log 2>&1    # BUILD_EXIT=0
cd build/tests && ./CollabTransportTest lifecycleCloseDropsQueuedSnapshot \
    lifecycleByeDropsQueuedSnapshot lifecycleClosedSessionRejectsLateMessage \
    > .../logs/17-test-green-lifecycle.log 2>&1                                                # TEST_EXIT=0
```

`15-test-red.log` (no fix) - all three fail on the bug, not on a fixture:

```
FAIL!  : CollabTransportTest::lifecycleCloseDropsQueuedSnapshot() '!CollabClientTestAccess::draining(client)' returned FALSE. ()
   Loc: [../../tests/src/core/CollabTransportTest.cpp(422)]
FAIL!  : CollabTransportTest::lifecycleByeDropsQueuedSnapshot() '!CollabClientTestAccess::draining(client)' returned FALSE. ()
   Loc: [../../tests/src/core/CollabTransportTest.cpp(440)]
FAIL!  : CollabTransportTest::lifecycleClosedSessionRejectsLateMessage() Compared values are not the same
   Actual   (m_got.snapshots.size()): 2
   Expected (1)                     : 1
   Loc: [../../tests/src/core/CollabTransportTest.cpp(462)]
Totals: 2 passed, 3 failed, 0 skipped, 0 blacklisted, 1ms
```

`17-test-green-lifecycle.log` (with the fix):

```
PASS   : CollabTransportTest::lifecycleCloseDropsQueuedSnapshot()
PASS   : CollabTransportTest::lifecycleByeDropsQueuedSnapshot()
PASS   : CollabTransportTest::lifecycleClosedSessionRejectsLateMessage()
Totals: 5 passed, 0 failed, 0 skipped, 0 blacklisted, 1ms
```

The `ctest -R` family and the gates:

```
cd build/tests && ctest -R CollabTransportTest --output-on-failure > .../logs/19-test-family-transport.log 2>&1
# CTEST_EXIT=0 - 1/1 Test #717: CollabTransportTest ... Passed 13.45 sec, 100% tests passed out of 1
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> \
    > .../logs/21-feature-check-with-report.log 2>&1                                             # EXIT=0
# the same run before the report was written is .../logs/20-feature-check.log, also EXIT=0
```

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Test matrix

- Normal path: a joined session still applies what it queued (positive control inside
  `lifecycleCloseDropsQueuedSnapshot`; the transport cases `rightKeyJoinsAndGetsTheSnapshotFirst`,
  `snapshotOnJoinAndResync`, `hostBroadcastRoundTrip` and the rest of the family pass in `19-test-family-transport.log`).
- Failure: a transport close (`onClosed`) and a host goodbye (`onBye`) drop the queue, stop the timer and reject
  later frames - the two lifecycle cases above.
- Exhaustion: `backlogOverflowDisconnectsBusyClient` (nested loop flood to the 1024-message cap) still passes; the
  cap path in `onMessage()` is unchanged and is still reached only from a joined session.
- Reconfiguration: `join()` calls `leave()` first, and `leave()` now stops the timer with the backlog it clears;
  `snapshotOnJoinAndResync` and `rightKeyJoinsAndGetsTheSnapshotFirst` (join, resync, rejoin paths) pass.
- Audio thread: `CollabClient` is a GUI-thread socket object; nothing was added to process/render code. The added
  statements are a `QList::clear()`, two counter writes and `QTimer::stop()` on the client's own timer, all from
  socket/state callbacks.
- Platform: no Qt-6-only API (`QTimer::isActive`, `QJsonDocument::toJson`, `QTest::currentTestFunction()` all exist in
  Qt 5.15), and `m_backlog.size()` is cast to `int` so the Qt 5 (`int`) and Qt 6 (`qsizetype`) signatures both compile.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** `git apply -R` of
  `logs/fix.patch` + rebuild + run gave `TEST_EXIT=3` with the three failures quoted above (`15-test-red.log`),
  re-applying it + rebuild + run gave `TEST_EXIT=0` with three passes (`17-test-green-lifecycle.log`).
- **Deterministic, no wall-clock timing.** The tests never wait: `queueFrame` is the same bookkeeping `onMessage()`
  does (append `{message, line.size()}` to `m_backlog`, add the size, `m_drain->start()`), `drain` calls
  `drainBacklog()` directly, and `draining()` reads `QTimer::isActive()` with no event loop running. Sequence numbers
  are injected (`snapshotFrame(7/8/9/11/12)`), the state is set through the friend seam, and no test sleeps or polls.
- **Fix at the cause and complete.** The cause is that the receive path applied frames without a session; the guard is
  at the entry of the queue (`onMessage`) and at the dispatch (`drainBacklog`), and the queue and timer are dropped in
  every function that leaves `Joined` (`onClosed`, `onBye`, `leave`). Callers checked: `onClosed` is connected only to
  `CollabLink::closed` (`src/core/CollabClient.cpp:191`), `onBye`/`onSnapshot`/`dispatch` are reached only through
  `drainBacklog`, `drainBacklog` only from the timer and `onMessage`, and the only `setState(State::Failed, ...)`
  outside a joined session happen while `Connecting` (`:134`, `:181`). No sibling path remains.
- **No collateral damage.** The change is inside `CollabClient`'s receive lifecycle only: no project, save or
  transport format changed, so old projects and saved data load exactly as before. No limit was added that could
  reject another caller: the 1024-message / `MaxHostLineBytes` caps in `onMessage()` are untouched and still apply to a
  joined session, and an already-joined client keeps its queue behaviour (`lifecycleCloseDropsQueuedSnapshot`'s
  positive control drains a queued snapshot through the sink while joined).
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the pre-fix holes are quoted
  with line numbers above.

## Other findings

- `tests/src/core/CollabTransportTest.cpp:30-73` includes `<QSslSocket>` three times and `<QTcpServer>` twice
  (pre-existing, harmless); not touched here.
- `src/core/CollabHost.cpp:148` clears its own request backlog and byte count in `stop()`; the host side had no
  analogue of this hole because a peer's close removes that peer's entry. Left as it is.
