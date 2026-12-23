FIXED

# cluster new-p12-211: the handshake pump cannot make progress on partial socket frames

This is the port onto train-79. The product change is layered onto train-79's code rather than replacing it:
train-79's chunked `RemotePluginBase::readString()` (`include/RemotePluginBase.h:870-905`) and its
`directReceive...` / `staticCount...` regressions in `RemotePluginAudioPortsTest.cpp` are preserved unchanged.
The five pump regressions and their helpers live in the registered companion header
`tests/src/core/RemotePluginHandshakePumpTestParts.h`; `RemotePluginAudioPortsTest.cpp` only declares the five
slots and includes that header after the class body (`:2035-2043`, `:2115`). The ledger entries are appended
after train-79's existing tail in `tests/upstream-modifications.txt` (`:6796-6800`).

## Verdict: REAL, fixed

Before a shared audio block exists, `RemotePlugin::pumpBeforeBuffer()` is the only reader of the handshake while
no main-thread wait runs. At the fork base it read a message only when the whole frame was already in the socket:

- `src/core/RemotePlugin.cpp:943-982` `pumpBeforeBuffer()`: previously the loop started with
  `if (!completeMessageWaiting()) { break; }` and then `receiveFrameBefore(now, m)`.
- `include/RemotePluginBase.h:989-994` `completeMessageWaiting()` is `peekNextMessage() == Framing::Complete`.
- `include/RemotePluginBase.h:946-1014` `peekNextMessage()` uses `::recv(..., MSG_PEEK | MSG_DONTWAIT)` and
  consumes nothing: a frame that is not whole can never become whole by peeking.
- The client writes with blocking `::write()` (`include/RemotePluginBase.h:1140-1160`) through
  `sendMessage()` (`src/common/RemotePluginBase.cpp:302-359`). A frame larger than the socket buffer blocks the
  client inside that write until the host reads it. With the pump declining every partial frame, host and client
  waited for each other for good.

## Fix (layered onto train-79)

- `include/RemotePluginBase.h:772-778` + `src/common/RemotePluginBase.cpp:733-763`: `receiveStartedFrameIfAny()`
  is the pump's receive. A complete message is taken without waiting; a started frame is finished within
  `StartedFrameTimeout` using the progress bound and validation `receiveWithin()` uses; when no byte has arrived
  nothing is waited for. The FIFO branch keeps its old non-blocking `receiveFrameBefore(now, out)`.
- `include/RemotePluginBase.h:941-949,1004,1009` + `src/common/RemotePluginBase.cpp:450-492,570-595`: `Framing::Oversized`
  is its own answer for a frame larger than the 1 MiB peek window. `readArgumentWithin()` streams each argument
  in 64 KiB pieces through the preallocated frame scratch and appends only what arrived, bounded by
  `MaxStartedFrameBytes` (32 MiB, `include/RemotePluginBase.h:807`). `receiveStartedFrame()` streams both
  `Incomplete` and `Oversized`; `receiveWithin()` and `receiveStartedFrameIfAny()` take the Oversized branch; the
  bounded audio receive (`src/common/RemotePluginBase.cpp:666-728`, `:706`) still refuses it because its buffer is fixed.
- `include/RemotePluginBase.h:790-800` + `src/common/RemotePluginBase.cpp:474-490`: `abandonStartedFrame()` now
  invalidates **and** calls `shutDownConnection()` (`::shutdown(m_socket, SHUT_RDWR)`), so a peer blocked in
  `write()` is woken instead of waiting for a read that will never come.
- `src/core/RemotePlugin.cpp:959-974`: `pumpBeforeBuffer()` uses `receiveStartedFrameIfAny()`; a `Lost` result
  sets `m_connectionLost`/`m_deferredWork`, so `applyDeferredClientRequests()` (`:720-736`) fails the plugin and
  logs the handshake failure. The 64-messages-per-tick bound and `m_explicitWaitDepth` stand-down are unchanged.
- No control command, model, save format or undo change; nothing added on the audio thread. The audio-thread
  bounded receive still gives up on a frame it cannot peek whole.

## Round 4: SIGPIPE on a disconnected socket write

The reviewer's focused CTest exposed a second existing product defect: the handshake fix still used the inherited
socket `write()` path (`include/RemotePluginBase.h:1177-1203`). That path called `::write(m_socket, ...)` at the
old line 1173 without `MSG_NOSIGNAL`/`SO_NOSIGPIPE`. Writing to a client socket after the client exited (for
example `reinitializationSurvivesTheExitOfTheRealFirstClient` at `RemotePluginAudioPortsTest.cpp:2001`) therefore
raised SIGPIPE and terminated the host process by default.

Fix at the cause in `include/RemotePluginBase.h`:

- `:1069-1078` adds `prepareSocketForWrites()`, which sets `SO_NOSIGPIPE` on BSD/macOS platforms that have no
  per-send `MSG_NOSIGNAL`.
- `:1091` calls it once when a connection is accepted/replaced (`replaceConnection()`), so the non-blocking
  `sendFrameNonBlocking()` / `writeTailLocked()` paths already carrying `MSG_NOSIGNAL` also have the socket option
  on BSD/macOS.
- `:1177-1203` makes `write()` use `::send(m_socket, buf, remaining, flags)` with `MSG_NOSIGNAL` where defined
  (and calls `prepareSocketForWrites()` before sending), while keeping `-1`/`0` handling that invalidates the
  connection on a lost peer. Nothing changes on the audio thread; no control/model/save/undo change.

Regression: `RemotePluginAudioPortsTest::disconnectedSocketWriteDoesNotRaiseSigPipe`
(`tests/src/core/RemotePluginHandshakePumpTestParts.h:339`): a socketpair peer is closed, a temporary SIGPIPE
handler records delivery without killing the test process, and `TestRemotePluginBase::sendMessage()` writes to the
disconnected socket. It asserts no SIGPIPE was delivered and that the connection was invalidated.

## Test matrix

| path | expectation | regression |
|---|---|---|
| normal | a whole message already in the socket is taken with no wait bound asked | `deferredPumpTakesACompleteMessageWithoutWaiting` (companion header `:303`) |
| partial frame | a started frame is finished and the channel counts are applied | `deferredPumpFinishesAStartedFrame` (`:122`) |
| exhaustion / deadline | rest never arrives: gives up at the started-frame bound, connection lost and plugin failed, no hang | `deferredPumpGivesUpOnAStartedFrameThatStalls` (`:174`) |
| large frame | a frame larger than the peek window is streamed and the following `IdInitDone` stays in sync | `deferredPumpFinishesAFrameLargerThanThePeekWindow` (`:208`) |
| blocked writer | full peer buffer / no room: abandonment ends the socket (peer sees POLLERR/POLLHUP) and plugin fails | `deferredPumpWakesABlockedWriterAndFailsTheHandshake` (`:261`) |
| disconnected socket | writing to a closed peer raises no SIGPIPE and still marks the transport invalid | `disconnectedSocketWriteDoesNotRaiseSigPipe` (`:339`) |
| audio thread | nothing added; bounded receive still refuses Oversized | existing `RemotePluginAudioPortsTest` cases + `RemotePluginShmFifoTest` / compile checks |
| platforms | socket path under `#ifndef SYNC_WITH_SHM_FIFO`; FIFO branch still defined | `RemotePluginAudioPortsShmCompileCheck`, `RemotePluginShmFifoCompileCheck` |

Seam: the virtual `RemotePluginBase::waitForMessageReadable(int)`; `TestPumpRemotePlugin` overrides it, records
the bound asked for and answers as the test's writer. Frames are written to a `socketpair`; the peer end is made
non-blocking for the large/blocked cases (`offerBytes`, `makeNonBlocking`) and release is read from the peer's own
`poll` flags (`peerSawConnectionEnd`). No sleeps, wall-clock waits or threads are added.

## Commands and exit codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-211-port.r3/logs`)

Initial RED against unmodified train-79 product:

    cmake --build build --target RemotePluginAudioPortsTest -j4 > .../logs/build-red-2.log 2>&1; echo EXIT=$?
    EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest deferredPumpFinishesAStartedFrame \
        deferredPumpGivesUpOnAStartedFrameThatStalls deferredPumpFinishesAFrameLargerThanThePeekWindow \
        deferredPumpWakesABlockedWriterAndFailsTheHandshake deferredPumpTakesACompleteMessageWithoutWaiting \
        > .../logs/red-1.log 2>&1; echo EXIT=$?
    EXIT=4    # 4 failed, control deferredPumpTakesACompleteMessageWithoutWaiting passed

GREEN with the product fix:

    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginShmFifoTest \
        RemotePluginAudioPortsShmCompileCheck RemotePluginShmFifoCompileCheck RemotePluginClientE2ETest -j4 \
        > .../logs/build-green-1.log 2>&1; echo EXIT=$?
    EXIT=0
    (same five-test run) > .../logs/green-1.log 2>&1; echo EXIT=$?
    EXIT=0    # 7 passed, 0 failed

4b reverse-apply proof:

    git diff -- include/RemotePluginBase.h src/common/RemotePluginBase.cpp src/core/RemotePlugin.cpp \
        > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo APPLY_REVERSE_EXIT=$?
    APPLY_REVERSE_EXIT=0
    cmake --build build --target zene RemotePluginAudioPortsTest -j4 > .../logs/build-reverted-1.log 2>&1; echo EXIT=$?
    EXIT=0
    (same five-test run with product reverted) > .../logs/red-reverted-1.log 2>&1; echo EXIT=$?
    EXIT=4    # same four failures: supplied FALSE, isInvalid FALSE, sent 0 vs 1052680, isInvalid FALSE
    git apply .../logs/fix.patch; echo APPLY_EXIT=$?
    APPLY_EXIT=0
    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginShmFifoTest \
        RemotePluginAudioPortsShmCompileCheck RemotePluginShmFifoCompileCheck RemotePluginClientE2ETest -j4 \
        > .../logs/build-restored-1.log 2>&1; echo EXIT=$?
    EXIT=0
    (same five-test run restored) > .../logs/green-restored-1.log 2>&1; echo EXIT=$?
    EXIT=0    # 7 passed, 0 failed

ctest family from `build/tests`:

    ctest -R RemotePlugin --output-on-failure -j1 > .../logs/test-family-1.log 2>&1; echo EXIT=$?
    EXIT=8    # RemotePluginShmFifoQtUsageCheck timed out at 180s (this environment's make shim makes its temp cmake configure hang; unrelated to the change)
    CMAKE_GENERATOR=Ninja ctest -R RemotePlugin --output-on-failure -j1 > .../logs/test-family-3.log 2>&1; echo EXIT=$?
    EXIT=0    # 6/6 passed: RemotePluginAudioPortsTest 32.19s, RemotePluginClientE2ETest 11.38s, RemotePluginShmFifoTest, RemotePluginShmFifoAppleMacroProbeCompile, RemotePluginShmUnusedHelperCheck, RemotePluginShmFifoQtUsageCheck

Round 4 SIGPIPE regression and focused CTest verification:

    cmake --build build --target zene RemotePluginAudioPortsTest -j4 > .../logs/build-red-1.log 2>&1; echo EXIT=$?
    EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest disconnectedSocketWriteDoesNotRaiseSigPipe \
        > .../logs/red-sigpipe-1.log 2>&1; echo EXIT=$?
    EXIT=1    # g_sigPipeRaised == 0 failed: writing to a disconnected socket raised SIGPIPE

    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginShmFifoTest \
        RemotePluginAudioPortsShmCompileCheck RemotePluginShmFifoCompileCheck RemotePluginClientE2ETest -j4 \
        > .../logs/build-green-1.log 2>&1; echo EXIT=$?
    EXIT=0
    ./RemotePluginAudioPortsTest disconnectedSocketWriteDoesNotRaiseSigPipe \
        deferredPumpFinishesAStartedFrame deferredPumpGivesUpOnAStartedFrameThatStalls \
        deferredPumpFinishesAFrameLargerThanThePeekWindow deferredPumpWakesABlockedWriterAndFailsTheHandshake \
        deferredPumpTakesACompleteMessageWithoutWaiting > .../logs/green-1.log 2>&1; echo EXIT=$?
    EXIT=0    # 8 passed, 0 failed

4b reverse-apply proof for the SIGPIPE product change:

    git diff -- include/RemotePluginBase.h > .../logs/fix.patch \
        && git apply -R .../logs/fix.patch; echo APPLY_REVERSE_EXIT=$?
    APPLY_REVERSE_EXIT=0
    cmake --build build --target zene RemotePluginAudioPortsTest -j4 > .../logs/build-reverted-1.log 2>&1; echo EXIT=$?
    EXIT=0
    ./RemotePluginAudioPortsTest disconnectedSocketWriteDoesNotRaiseSigPipe \
        > .../logs/red-reverted-1.log 2>&1; echo EXIT=$?
    EXIT=1    # same SIGPIPE failure with product change reversed
    git apply .../logs/fix.patch; echo APPLY_EXIT=$?
    APPLY_EXIT=0
    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginShmFifoTest \
        RemotePluginAudioPortsShmCompileCheck RemotePluginShmFifoCompileCheck RemotePluginClientE2ETest -j4 \
        > .../logs/build-restored-1.log 2>&1; echo EXIT=$?
    EXIT=0
    ./RemotePluginAudioPortsTest disconnectedSocketWriteDoesNotRaiseSigPipe \
        deferredPumpFinishesAStartedFrame deferredPumpGivesUpOnAStartedFrameThatStalls \
        deferredPumpFinishesAFrameLargerThanThePeekWindow deferredPumpWakesABlockedWriterAndFailsTheHandshake \
        deferredPumpTakesACompleteMessageWithoutWaiting > .../logs/green-restored-1.log 2>&1; echo EXIT=$?
    EXIT=0

Focused reinitialization/handshake verification:

    cd build/tests && for i in $(seq 1 10); do ./RemotePluginAudioPortsTest \
        reinitializedInstanceSpeaksToItsReplacementClient \
        reinitializationSurvivesTheExitOfTheRealFirstClient clientConnectingToAnExistingBlockIsToldItsKey \
        disconnectedSocketWriteDoesNotRaiseSigPipe >> .../logs/focused-reinit-10x.log 2>&1; \
        echo ITER_$i=$?; done
    ITER_1..ITER_10: each EXIT=0
    ctest -R '^RemotePluginAudioPortsTest$' --output-on-failure > .../logs/focused-ctest-1.log 2>&1; echo EXIT=$?
    EXIT=0
    ctest -R '^RemotePluginAudioPortsTest$' --output-on-failure > .../logs/focused-ctest-2.log 2>&1; echo EXIT=$?
    EXIT=0
    CMAKE_GENERATOR=Ninja ctest -R RemotePlugin --output-on-failure -j1 > .../logs/test-family-1.log 2>&1; echo EXIT=$?
    EXIT=0    # 6/6 passed

Gates:

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
        /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-211-port \
        > .../logs/gates-1.log 2>&1; echo EXIT=$?
    EXIT=0    # 8/8 PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length)

## Self-check

- **Regression FAILS with the product change reverted and PASSES with it.** Reverted: `fix.patch`
  reverse-applied (APPLY_REVERSE_EXIT=0), rebuilt (EXIT=0), ran five cases: EXIT=4 (`red-reverted-1.log`).
  Restored: `git apply` (APPLY_EXIT=0), rebuilt (EXIT=0), ran five cases: EXIT=0, 7 passed (`green-restored-1.log`).
- **Deterministic, no wall-clock timing/sleeps/races.** Uses the virtual `waitForMessageReadable(int)` seam over
  a `socketpair`; hooks answer with the host's own poll, supplied bytes, or "no room"; bounds are asserted
  (`<= StartedFrameTimeout`), never waited out. The blocked-writer release is the peer socket's own POLLERR/POLLHUP.
- **Fix at the cause and complete; callers/siblings checked.** `receiveStartedFrame()` callers `receiveWithin()`
  and `receiveStartedFrameIfAny()` both take the Oversized branch; `receiveFrameBefore()` (bounded audio receive)
  still gives up on Oversized; both transports define `receiveStartedFrameIfAny()`; socket-only extensions are
  under `#ifndef SYNC_WITH_SHM_FIFO` and compile-checked. Train-79's chunked `readString()` and its
  `directReceive...`/`staticCount...` tests are intact and passed in `RemotePluginAudioPortsTest`.
- **No collateral damage.** A whole message still follows `receiveMessage()`; FIFO messages keep their old
  non-blocking receive. `MaxStartedFrameBytes` (32 MiB) only bounds started-frame streaming and is strictly more
  permissive than the old 1 MiB peek limit for all frames the main thread reads; whole frames were and remain
  handled by `receiveMessage()`. No save format, setting or undo state changed. The audio thread was not touched:
  no allocation, lock, wait, I/O or signal added there; its bounded receive still refuses unpeekable frames.
- **Round 4 SIGPIPE regression.** RED: `red-sigpipe-1.log` EXIT=1 (`g_sigPipeRaised == 0` failed with SIGPIPE
  delivered); after the product change GREEN: `green-1.log` EXIT=0 (8 passed). 4b reverted with `fix.patch`:
  `red-reverted-1.log` EXIT=1; restored: `green-restored-1.log` EXIT=0. The test installs a temporary SIGPIPE
  handler so the red run fails deterministically instead of terminating the test process.
- **Verdict evidence.** REAL at the fork base, with `src/core/RemotePlugin.cpp:943-982`,
  `include/RemotePluginBase.h:946-1014`, `:1140-1160` and the SIGPIPE path `include/RemotePluginBase.h:1177-1203`
  cited above; not an ALREADY-FIXED or FALSE-POSITIVE case.

## Other findings

- The audio-thread sibling remains out of scope: a client message larger than the socket buffer sent *during* a
  period can still block the client's `write()` while `collectProcessingReplies()` only peeks and times out each
  period. Fixing it needs a resumable, allocation-free partial-frame reader across periods on the audio thread.
