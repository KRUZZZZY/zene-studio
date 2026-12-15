FIXED

# cluster new-p14-253: reinitializing a failed remote plugin reused an invalid connection

Round 2 - the reviewer's point was real and is fixed here: the socket-transport reset of round 1 handled
the *simulated* invalid transport, but a client that really connected and then exited kept the watcher
thread alive on a socket at EOF, so `init()` blocked in `m_watcher.wait()` and never reached the
`accept()` of the replacement connection. The watcher now finishes when its client goes, and a new
regression starts a real client, lets it exit, reinitializes the same object and requires the replacement
to answer a period. The round-1 change and its regression are kept.

## Verdict evidence

### Symptom A - the transport was reused (fixed in round 1, commit b7ef8c91f6)

- `include/RemotePluginBase.h:49-52`: `SYNC_WITH_SHM_FIFO` is defined only on a host without
  `<sys/ipc.h>`/`<semaphore.h>`; `build/lmmsconfig.h` defines both, so the socket branch is this build's.
- `invalidate()` (`include/RemotePluginBase.h:1006-1014`) sets `m_invalid`, and `write()` (`:1117`) drops
  every byte of a send while it is set; `processFinished()` (`src/core/RemotePlugin.cpp:1040-1092`) fails
  the instance and invalidates on a lost client.
- `init()`'s reuse branch (`src/core/RemotePlugin.cpp:259-281`) re-created only the shared-memory
  transport, so `m_invalid` and the dead socket survived; the accept() overwrote the fd without closing it.
- Fixed by `RemotePluginBase::replaceConnection()` (`include/RemotePluginBase.h:1018-1036`) called from
  `init()`'s accept arm (`src/core/RemotePlugin.cpp:356-376`).

### Symptom B - the watcher never finished after a real client exit (fixed in round 2)

- `src/core/RemotePlugin.cpp:132-139` (before this change: `:132-142`) - `ProcessWatcher::run()` returns
  from `exec()` when the client's `finished()` arrives (connected directly to `quit()`), moves the QProcess
  back to the main thread, and then looped `while (!m_quit && m_plugin->messagesLeft()) { msleep(200); }`.
- `include/RemotePluginBase.h:875-890` - `messagesLeft()` polls the socket for `POLLIN`. A socket whose
  peer has closed stays readable: `poll()` reports `POLLIN` because a read returns 0 (EOF). The loop
  therefore never ended, the thread never finished, and the next `init()` blocked at
  `m_watcher.wait()` (`src/core/RemotePlugin.cpp:313`) before it could start or accept the replacement.
- Measured: `test-1-red.log` and `test-4-reverse-red.log` fail on the join - the watcher is still running
  10 s after the client exited (`Totals: 2 passed, 1 failed ... 11260 ms`).
- The loop comes from upstream LMMS (PR #4371, "process all remaining messages after the process has
  quit"), whose intent was to let the main thread drain the client's last messages before the instance is
  invalidated. In this fork that drain cannot happen any more: the exit is handled as `finished()` is
  emitted (`processFinished()`, `:1040-1092`), which fails the instance and, on the socket transport,
  invalidates it - `write()`/`read()` then refuse, so the loop drained nothing and only kept the thread
  alive. It is removed; the death notice and `invalidate()` at `:140-144` stay (the shared-memory branch
  needs them: `processFinished()` does not invalidate there).

### Symptom C - the shared-memory audio-buffer key (ALREADY-FIXED on this branch)

- `src/core/RemotePlugin.cpp:396-403`: `init()` sends `IdChangeSharedMemoryKey` with the existing block's
  key on every connection, next to `IdSyncKey`, before `waitForInitDone()` activates the ports. Added by
  cluster new-p17-143 (`docs/qwen-fixes-2026-10/cluster-new-p17-143.md`), regression
  `clientConnectingToAnExistingBlockIsToldItsKey()` at `tests/src/core/RemotePluginAudioPortsTest.cpp:1732`.
  Nothing in this change touches that path; the test still passes.

## Fix (round 2)

`src/core/RemotePlugin.cpp:132-144` - the post-`exec()` wait on `messagesLeft()` is gone; the watcher
reports the death it did not ask for (`if (!m_quit) { ... invalidate(); }`) and returns, so
`m_watcher.wait()` in `init()` completes and the replacement connection is started and accepted. No other
change: `messagesLeft()` itself, the shared-memory path, the round-1 transport reset and
`processFinished()` are untouched.

Callers and siblings checked: `init()` joins at `:313` and restarts the watcher at `:332`; the destructor
stops it at `:222-223` (`m_quit` ends `exec()` as before, and the removed loop was already skipped for it);
`messagesLeft()` keeps its other callers (`include/RemotePluginBase.h:978`, `src/common/RemotePluginBase.cpp:729`).
Realtime: nothing on the audio thread changed - the watcher runs on its own thread, and the removal
deletes a 200 ms spin, no lock or allocation is added.

## Test

`tests/src/core/RemotePluginAudioPortsTest.cpp:1850` `reinitializationSurvivesTheExitOfTheRealFirstClient()`
(socket transport, inside the file's existing `#ifndef SYNC_WITH_SHM_FIFO` region), with a new peer mode
`"exit-after-sync"` (`:186` doc, `:249` script): the client connects, logs the host's `IdSyncKey` and exits
on its own. The test then joins the watcher (`QThread::wait(QDeadlineTimer{10000})` - a join, not a sleep:
the pass path ends when the thread finishes, the deadline only bounds the failure of a thread that never
does), requires the sync key in the client's log (the join cannot return before that write, so there is no
race), reinitializes the same object with a second real client (`"reply"`), requires `!isInvalid()` and a
completed period, and requires the replacement to have logged `IdSyncKey`.

Retained coverage, run in the same command (`test-2-green.log`): `reinitializedInstanceSpeaksToItsReplacementClient()`
(`:1799`, the transport/invalid-state regression of round 1) and
`clientConnectingToAnExistingBlockIsToldItsKey()` (`:1732`, the shared-buffer key regression).

Test matrix: normal path (a first connection and a healthy client - the existing tests); failure (client
exits - this regression and `clientThatGoesAwayBetweenPeriodsIsReportedFailed`); exhaustion (no queue or
limit involved, none added); reconfiguration (`init()` on the same object twice - this regression);
audio thread (unchanged); platform (socket branch of hosts with `<sys/ipc.h>`; the shared-memory branch
compiles the region out, and `RemotePluginShmFifoTest` / the shm probes were rebuilt).

## Commands and exit codes

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-253.r2/logs`.

RED, test only (the product change reverted), built and run:

    cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-1-red.log 2>&1   EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializationSurvivesTheExitOfTheRealFirstClient > logs/test-1-red.log 2>&1         EXIT=1
      FAIL! 'plugin.m_watcher.wait(QDeadlineTimer{10000})' returned FALSE. (the watcher thread is still
      watching the first client after it exited)  Totals: 2 passed, 1 failed ... 11543 ms

GREEN, with the fix:

    cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-2-green.log 2>&1  EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializationSurvivesTheExitOfTheRealFirstClient \
        reinitializedInstanceSpeaksToItsReplacementClient \
        clientConnectingToAnExistingBlockIsToldItsKey > logs/test-2-green.log 2>&1                EXIT=0
      Totals: 5 passed, 0 failed, 0 skipped (1841 ms)

    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginClientE2ETest \
        RemotePluginShmFifoTest -j4 > logs/build-3-targets.log 2>&1                             EXIT=0
    cd build/tests && ctest -R RemotePlugin -E RemotePluginShmFifoQtUsageCheck \
        --output-on-failure > logs/test-3-family.log 2>&1                                        EXIT=0
      100% tests passed out of 5

4b, proof that the new test catches the bug (this round's product diff):

    git diff -- src/core/RemotePlugin.cpp > logs/fix.patch                                      EXIT=0
    git apply -R logs/fix.patch                                                                  EXIT=0
    cmake --build build --target RemotePluginAudioPortsTest -j4 \
        > logs/build-4-reverse-red.log 2>&1                                                     EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializationSurvivesTheExitOfTheRealFirstClient > logs/test-4-reverse-red.log 2>&1   EXIT=1
      FAIL! 'plugin.m_watcher.wait(QDeadlineTimer{10000})' returned FALSE.  Totals: 2 passed, 1 failed
    git apply logs/fix.patch                                                                     EXIT=0
    cmake --build build --target RemotePluginAudioPortsTest zene -j4 \
        > logs/build-5-reapply-green.log 2>&1                                                    EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializationSurvivesTheExitOfTheRealFirstClient > logs/test-5-reapply-green.log 2>&1 EXIT=0
      Totals: 3 passed, 0 failed, 0 skipped (1285 ms)
    cd build/tests && ctest -R RemotePlugin -E RemotePluginShmFifoQtUsageCheck \
        --output-on-failure > logs/test-6-family-final.log 2>&1                                  EXIT=0
      100% tests passed out of 5

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
        /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-253 \
        > logs/gate-1.log 2>&1                                                                   EXIT=0
      PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
      no-tautology / doc-figures / complexity / file-length - RESULT: PASS

Round 1 (kept): `test-1-red.log`/`test-12-final-red.log` EXIT=1, `test-2-green.log`/`test-13-final-green.log`
EXIT=0 in `.../new-p14-253.r1/logs`, with the product diff reverted and re-applied (`fix.patch`, EXIT=0
each way).

## Self-check

1. "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." - This
   round: `git apply -R logs/fix.patch` EXIT=0, build EXIT=0 (`build-4-reverse-red.log`), run EXIT=1
   (`test-4-reverse-red.log`, the watcher join); `git apply logs/fix.patch` EXIT=0, build EXIT=0
   (`build-5-reapply-green.log`), run EXIT=0 (`test-5-reapply-green.log`). Round 1:
   `...r1/logs/test-12-final-red.log` EXIT=1, `test-13-final-green.log` EXIT=0.
2. "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)." - No sleep and no clock read in the test. The client's exit is a real process exit, driven by
   the peer mode `"exit-after-sync"` (it leaves once the host's sync key arrived). The synchronisation is
   the thread join `QThread::wait(QDeadlineTimer{10000})`: on the pass path it returns as soon as the
   watcher finishes (1.3 s for the whole test), and the deadline only bounds the failure. The log read
   happens after that join, and the peer writes the key (line-buffered) before it exits, so the join is
   the happens-before edge - no polling, no sleep, no "give it a moment".
3. "The fix is at the cause and complete: every caller and sibling of what you changed was checked and
   stays consistent." - Cause: the watcher's post-`exec()` loop waited on a socket readability that never
   clears at EOF. Removing it is the whole change; `init()`'s join (`:313`) and restart (`:332`), the
   destructor's stop/join (`:222-223`), the shared-memory path (`messagesLeft()` on the FIFO drains) and
   `messagesLeft()`'s other callers are unchanged. The round-1 transport reset stays as the fix for the
   invalid-connection half, and the shared-memory key send (`:396-403`, new-p17-143) is untouched.
4. "No collateral damage: old projects and saved data load as before, and any limit or check you added does
   not hit other callers that legitimately exceed it." - No save/load path, no limit and no check is
   touched. The family passes (`test-3-family.log`, `test-6-family-final.log`, EXIT=0), including every
   test in the file that starts, kills or abandons a client. Behaviour outside the exit path does not
   change: a deliberate shutdown still exits `exec()` through `m_quit`.
5. "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it." - The shared-memory key half is ALREADY-FIXED: `src/core/RemotePlugin.cpp:396-403`, test
   `clientConnectingToAnExistingBlockIsToldItsKey()` at `tests/src/core/RemotePluginAudioPortsTest.cpp:1732`,
   report `docs/qwen-fixes-2026-10/cluster-new-p17-143.md`. The two other symptoms are REAL and fixed here.

Reviewer points, item by item:
- "Reinitializing after a connected client exits can hang while waiting for the old watcher" - fixed:
  `src/core/RemotePlugin.cpp:132-144`; the new regression drives it with a real client (`test-1-red.log`
  fails, `test-5-reapply-green.log` passes).
- "the regression ... fabricates the old connection without starting the watcher" - the new regression
  starts two real clients; the fabricated-connection test is kept for the transport state, not as the
  proof of this point.
- "retain the existing invalid-state and shared-buffer key coverage" - both run in `test-2-green.log`
  (`Totals: 5 passed, 0 failed`) and in the family run.
- Registration: no new file; both inherited files changed are already listed in
  `tests/upstream-modifications.txt`; `feature_check.py` reports fork-sources, all-sources-reproduce and
  no-upstream-regression PASS.
- No test was weakened: no `QSKIP`/`QEXPECT_FAIL` added (the peer's `python3` is required with
  `QVERIFY2`, not skipped), no existing assertion changed; no control command added.
- Unverified: no TSan run (it does not run on this box); no Windows/macOS build here - the shared-memory
  branch compiles the region out and its targets were rebuilt (`build-3-targets.log`).

## Other findings

- `RemotePluginShmFifoQtUsageCheck` cannot pass in this sandbox: its synthetic CMake project's compiler
  probe is a `make` invocation that the bunny build guard queues behind the shared pool and never grants a
  slot, so the test hangs to its 180 s timeout (round 1: `...r1/logs/test-5-qtusage-ctest.log` EXIT=8).
  Unrelated to this change; the five other `RemotePlugin` tests pass.
- `init()` on an instance whose client is still *alive* still blocks in `m_watcher.wait()` until that
  client exits: the watcher only ends with the client. No caller does this today (both callers initialize
  a fresh or a failed instance); left alone as outside this bug.
- `~RemotePlugin()` does not close `m_socket`; the accepted connection is closed when another replaces it
  (round 1) or by process exit. Pre-existing.
- Unix socket paths must fit `sun_path` (108 bytes): a long `TMPDIR` makes the socket tests fail to bind
  (the reviewer hit this in round 1). Not a product defect; run ctest with a short `TMPDIR`.
