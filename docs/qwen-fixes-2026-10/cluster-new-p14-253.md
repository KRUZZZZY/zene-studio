FIXED

# cluster new-p14-253: reinitializing a failed remote plugin reused an invalid connection

The finding names two symptoms. The second one - a replacement shared-memory client is never told the audio
block's key - was already fixed on this branch by cluster new-p17-143. The first one - the socket transport's
invalid flag and the socket of the dead client survive reinitialization - was still present, and the socket
transport is the one this build compiles and runs. That half is fixed here.

## Verdict evidence

Socket half (REAL before this change):

- `include/RemotePluginBase.h:49-52`: `SYNC_WITH_SHM_FIFO` is defined only when the host lacks
  `<sys/ipc.h>`/`<semaphore.h>`. `build/lmmsconfig.h` defines both `LMMS_HAVE_SYS_IPC_H` and
  `LMMS_HAVE_SEMAPHORE_H`, and the compile command of `src/core/RemotePlugin.cpp` carries no
  `-DSYNC_WITH_SHM_FIFO`, so the socket branch is what this build uses.
- `include/RemotePluginBase.h:1006-1014` `invalidate()` sets `m_invalid` (socket branch). `isInvalid()`
  (`:819`) is what `read()` (`:1090`) and `write()` (`:1117`) test, and `write()` returns without writing a
  single byte while it is true.
- `src/core/RemotePlugin.cpp:1085` and `:1090`: `processFinished()` sets `m_failed = true` and calls
  `invalidate()` for a client that went away. `:303-304` (client executable not found) and `:703` (a
  connection that cannot be read) do the same.
- `src/core/RemotePlugin.cpp:259-281`: `init()`'s reuse branch, keyed on `m_failed`, cleared `m_failed` and
  the host's per-connection bookkeeping, but re-created only the shared-memory transport (inside
  `#ifdef SYNC_WITH_SHM_FIFO`). `m_invalid` and the old socket survived, and the `accept()` at `:364`
  overwrote the fd without closing it.
- Consequence, measured: after a failed instance was initialized again, `init()` sent `IdSyncKey` into a
  transport that dropped it and reported the instance healthy (`failed()` false), so the replacement client
  was never spoken to and never answered a period. `test-1-red.log` / `test-12-final-red.log` below.

Shared-memory half (ALREADY-FIXED by cluster new-p17-143):

- `src/core/RemotePlugin.cpp:396-403` (`init()`): the key of the existing shared audio block is sent on
  every connection, next to `IdSyncKey`, before `waitForInitDone()` activates the ports. Regression:
  `clientConnectingToAnExistingBlockIsToldItsKey()` at `tests/src/core/RemotePluginAudioPortsTest.cpp:1724`;
  report `docs/qwen-fixes-2026-10/cluster-new-p17-143.md`. Nothing in this change touches that path.

## Fix

- `include/RemotePluginBase.h:1018-1036`: new protected socket-transport method
  `replaceConnection( int _previousSocket )`. It closes the replaced socket (unless it is `-1` or the socket
  just accepted), clears `m_invalid`, and drops the old connection's partly written frame
  (`m_txTailOffset`/`m_txTailSize`) and the peeked frame length (`m_peekedFrameBytes`) so the new client
  cannot receive a fragment of the old connection's bytes.
- `src/core/RemotePlugin.cpp:356-376`: `init()`'s `accept()` arm calls it. The `accept()` comes first and the
  old fd is closed after it, so the new connection cannot be handed the old number - the new-p17-143
  regression above closes its own socket-pair end after `init()` and would close the live connection
  otherwise.

Callers and siblings checked: `init()` has two callers, `plugins/VstBase/VstPlugin.cpp:195` and
`plugins/ZynAddSubFx/ZynAddSubFx.cpp:83`; both start from the same connection point and get the fix. The
shared-memory sibling keeps its own `reset( new shmFifo(), new shmFifo() )` in the reuse branch
(`src/core/RemotePlugin.cpp:260-263`); the destructor and `~RemotePluginBase` are unchanged. `#endif` at
`src/core/RemotePlugin.cpp:376` now carries the `// SYNC_WITH_SHM_FIFO` comment the namespace check asks for
on a touched block end.

Realtime: only `init()` (main thread, `m_commMutex` held) and a header method it calls change.
`process()`, `processPeriod()` and `updateAudioBuffer()` are untouched; the reset allocates nothing, takes
no new lock, waits for nothing and logs nothing, and the audio thread skips the period while `init()` holds
`m_commMutex`.

## Test

`tests/src/core/RemotePluginAudioPortsTest.cpp:1792` `reinitializedInstanceSpeaksToItsReplacementClient()`,
with helpers `writeReplacementPeer()` (`:1848`) and `failAnInstanceWithAPreviousConnection()` (`:1861`), all
inside the file's existing `#ifndef SYNC_WITH_SHM_FIFO` region (the transport this bug is about).

The test drives the failure the way a client that goes away does - the QProcess `finished()` signal the
host's `processFinished()` slot is connected to directly, no sleep and no clock read - and then:
`init()` a peer that connects, require that the transport is no longer invalid, that the replaced socket is
closed (`fcntl(previousClient[0], F_GETFD)` fails, deterministic because the old fd is still open at
`accept()` time), and that one period completes. The peer logs each message before it answers the next one,
so the completed period proves every message the host sent before it arrived; without the fix the peer is
sent nothing and the period cannot complete.

Test matrix: normal path (a first connection sends exactly what it sent before - `init()` with no previous
socket leaves `m_invalid` false and closes nothing); failure (previous client lost - the new test);
reconfiguration (replacement client inherits the old connection's state - the new test); exhaustion (no
queue or limit is involved, and none is added); audio thread (unchanged, see above); supported platforms
(the socket branch is compiled on hosts with `<sys/ipc.h>`; the shared-memory branch, taken by mingw64 and
the shm probes, compiles the method out - `RemotePluginAudioPortsShmCompileCheck`,
`RemotePluginShmFifoCompileCheck` and `RemotePluginShmFifoNoSysIpcProbe` were rebuilt, EXIT=0).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-253.r1/logs`.

RED, test only (no product change), built:

    cmake --build build --target RemotePluginAudioPortsTest -j4 > logs/build-1.log 2>&1   EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializedInstanceSpeaksToItsReplacementClient > logs/test-1-red.log 2>&1        EXIT=1
      FAIL! '!plugin.isInvalid()' returned FALSE. (the reinitialized instance still holds the invalid
      connection the previous client left behind)  Loc: RemotePluginAudioPortsTest.cpp(1814)
      Totals: 2 passed, 1 failed, 0 skipped

GREEN, with the fix:

    cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginClientE2ETest \
        RemotePluginShmFifoTest -j4 > logs/build-3.log 2>&1                                 EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializedInstanceSpeaksToItsReplacementClient > logs/test-2-green.log 2>&1       EXIT=0
      Totals: 3 passed, 0 failed, 0 skipped

4b, proof that the test catches the bug (final product diff):

    git diff -- src/core/RemotePlugin.cpp include/RemotePluginBase.h > logs/fix.patch        EXIT=0
    git apply -R logs/fix.patch                                                            EXIT=0
    cmake --build build --target RemotePluginAudioPortsTest -j4 \
        > logs/build-7-final-reverse-red.log 2>&1                                          EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializedInstanceSpeaksToItsReplacementClient > logs/test-12-final-red.log 2>&1 EXIT=1
      FAIL! '!plugin.isInvalid()' returned FALSE.  Totals: 2 passed, 1 failed, 0 skipped
    git apply logs/fix.patch                                                               EXIT=0
    cmake --build build --target RemotePluginAudioPortsTest zene -j4 \
        > logs/build-8-final-green.log 2>&1                                                EXIT=0
    cd build/tests && ./RemotePluginAudioPortsTest \
        reinitializedInstanceSpeaksToItsReplacementClient > logs/test-13-final-green.log 2>&1 EXIT=0
      Totals: 3 passed, 0 failed, 0 skipped

(The same round before the `#endif` comment was added: `build-4-reverse-red.log` EXIT=0,
`test-9-reverse-red.log` EXIT=1, `build-5-reapply-green.log` EXIT=0, `test-10-reapply-green.log` EXIT=0.)

Family and probes:

    cd build/tests && ctest -R RemotePlugin -E RemotePluginShmFifoQtUsageCheck \
        --output-on-failure > logs/test-14-family-final2.log 2>&1                           EXIT=0
      100% tests passed out of 5  (RemotePluginAudioPortsTest, RemotePluginClientE2ETest,
      RemotePluginShmFifoTest, RemotePluginShmFifoAppleMacroProbeCompile, RemotePluginShmUnusedHelperCheck)
    cmake --build build --target RemotePluginAudioPortsShmCompileCheck \
        RemotePluginShmFifoCompileCheck RemotePluginShmFifoNoSysIpcProbe -j4 \
        > logs/build-6-shm-probes.log 2>&1                                                 EXIT=0

    python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
        /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-253 \
        > logs/gate-2.log 2>&1                                                             EXIT=0
      PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
      no-tautology / doc-figures / complexity / file-length - RESULT: PASS

## Self-check

1. "The regression test FAILS with your product change reverted and PASSES with it (exit codes)." -
   `git diff -- src/core/RemotePlugin.cpp include/RemotePluginBase.h > logs/fix.patch` EXIT=0,
   `git apply -R logs/fix.patch` EXIT=0, build EXIT=0 (`build-7-final-reverse-red.log`), test EXIT=1
   (`test-12-final-red.log`: `FAIL! '!plugin.isInvalid()' returned FALSE`); `git apply logs/fix.patch`
   EXIT=0, build EXIT=0 (`build-8-final-green.log`), test EXIT=0 (`test-13-final-green.log`: `Totals: 3
   passed, 0 failed`). The first round, before the `#endif` comment: RED EXIT=1 (`test-1-red.log`), GREEN
   EXIT=0 (`test-2-green.log`), reverse RED EXIT=1 (`test-9-reverse-red.log`), re-applied GREEN EXIT=0
   (`test-10-reapply-green.log`).
2. "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
   uses)." - No sleep, no clock read, no thread started by the test. Seams: the test class is already a
   friend of both classes under `LMMS_TESTING`, so it sets `plugin.m_socket` to one end of a `::socketpair`
   (the seam `TestRemotePluginBase` uses) and drives the failure by emitting `m_process.finished(0,
   NormalExit)` inside `CachedRunningState<RemotePlugin>::finishProcess()`, which the host's
   `processFinished()` slot is connected to directly - the same code path a client that goes away takes,
   without a process. The peer writes each received id to its log (`buffering=1`) before it answers the next
   message, so the completed period is a happens-before edge, not a timeout: in the fixed run the period is
   answered, in the red run nothing is sent so the existing bounded period wait returns at its deadline
   (the file's established pattern, cf. `abandonedWaitLeavesSilenceAndReportsFailure`). Values are fixed:
   2 in / 2 out, the engine's frames per period.
3. "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent." - Cause: nothing reset the socket transport when a connection was replaced; every send on
   the invalid transport is discarded (`write()`), and the old fd was dropped on the floor. The reset sits
   in the one place a connection is created (`RemotePlugin::init()`'s `accept()` arm), so a first
   connection (previous fd `-1`, flag already false, empty tail) behaves exactly as before, and a
   replacement gets a clean transport. Callers of `init()`: `plugins/VstBase/VstPlugin.cpp:195`,
   `plugins/ZynAddSubFx/ZynAddSubFx.cpp:83` - both go through it. Siblings: the shared-memory transport
   keeps its own `reset( new shmFifo(), new shmFifo() )` in `init()`'s reuse branch
   (`src/core/RemotePlugin.cpp:260-263`), and the audio-buffer key send (`:396-403`, new-p17-143) is
   unchanged and still runs after the reset, so a reinitialized instance now gets both a fresh transport and
   its existing block's key. `m_invalid` stays `std::atomic<bool>` (`remoteConnectionInvalidFlagIsAtomic`).
4. "No collateral damage: old projects and saved data load as before, and any limit or check you added does
   not hit other callers that legitimately exceed it." - No save/load path is touched, no limit and no check
   is added; the change only affects a connection that replaces another. The full family passes
   (`test-14-family-final2.log` EXIT=0), including `clientConnectingToAnExistingBlockIsToldItsKey`, which
   closes its own socket-pair end after `init()` - which is exactly why the replaced fd is closed *after*
   the `accept()` and cannot be the number the new connection got. The `#endif` comment added in
   `src/core/RemotePlugin.cpp` is required by the namespace gate on the touched block end.
5. "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
   shows it." - The ALREADY-FIXED half is the shared-memory key send: `src/core/RemotePlugin.cpp:396-403`
   plus its regression `tests/src/core/RemotePluginAudioPortsTest.cpp:1724` and
   `docs/qwen-fixes-2026-10/cluster-new-p17-143.md`. The half fixed here is not ALREADY-FIXED: the red runs
   above fail on the current branch.

- Registration: no new file, so `tests/fork-sources.txt` is unchanged; both inherited files changed here are
  already listed in `tests/upstream-modifications.txt` (`include/RemotePluginBase.h` and
  `src/core/RemotePlugin.cpp`), and the test file is listed there too. `feature_check.py` reports
  `fork-sources`, `all-sources-reproduce` and `no-upstream-regression` PASS.
- No test was weakened: no `QSKIP`/`QEXPECT_FAIL` was added (the file's pre-existing `QSKIP`s in other
  functions are untouched; this test asserts `python3` is present instead of skipping), and no existing
  assertion changed.
- Undo and commands: nothing added to `ControlCommandsSnapshot`; no control command was added.
- Unverified: no real two-process client restart was driven (the failure is injected at the QProcess
  `finished()` signal), and the change was not built for Windows/macOS here; the method is compiled out on
  the shared-memory branch, which the `RemotePluginAudioPortsShmCompileCheck`,
  `RemotePluginShmFifoCompileCheck` and `RemotePluginShmFifoNoSysIpcProbe` builds confirm (EXIT=0).


## Other findings

- `RemotePluginShmFifoQtUsageCheck` cannot pass in this sandbox: it configures a synthetic CMake project
  whose compiler probe is a `make` invocation, and the bunny build guard queues that nested build behind the
  shared pool and never grants it a slot. The test hangs until its 180 s timeout
  (`logs/test-5-qtusage-ctest.log` EXIT=8, `Total Test time (real) = 180.15 sec`); a stand-alone run shows
  the guard itself as the child that never finishes (`/usr/bin/python3 .../build_guard.py -- /usr/bin/make
  -f Makefile cmTC_d2996/fast` under `/usr/bin/cmake -S .../fifo-qt-usage-*/qt-linked`). It is unrelated to
  this change: the script only reads `compile_commands.json` and configures its own project, and it times
  out the same way with the product fix reverted.
- `RemotePlugin::init()` calls `m_watcher.wait()` after `m_process` has already been moved back into the
  watcher thread by a previous `init()`; a second `init()` on an instance whose client is still alive is not
  driven by any test here. Left alone (outside this bug).
- `~RemotePlugin()` does not close `m_socket`; the accepted connection is closed only when another
  connection replaces it (with this fix) or by process exit. Pre-existing, outside this bug.
