FIXED

# cluster new-p15-174: the handshake timer can consume the reply awaited by initialization

## Verdict: REAL
- `RemotePluginBase::waitForMessage()` busy-waits on the main thread: when `!messagesLeft()` it calls `QCoreApplication::processEvents()` and loops (`src/common/RemotePluginBase.cpp:729-735`). It leaves only when it reads the awaited id itself (`:739`) or the peer is invalid.
- `RemotePlugin::waitForMessage()` (`include/RemotePlugin.h:270`) holds `m_commMutex`, a `QRecursiveMutex` (`include/RemotePlugin.h`, `m_commMutex`), across that wait. The same-thread timer tick `applyDeferredClientRequests()` (`src/core/RemotePlugin.cpp:697-699`) therefore re-enters `pumpBeforeBuffer()` without blocking.
- `pumpBeforeBuffer()` calls `processMessage()` on `IdInitDone` (`src/core/RemotePlugin.cpp:~930-940`), which sets `m_initDoneSeen` (`:1118`). The wait is already blocked inside `RemotePluginBase::waitForMessage`; the `m_initDoneSeen ||` shortcut in `waitForInitDone()` (`:412`) is only evaluated before the wait starts. Nothing is left to read, so the wait spins.
- The same hole applies to every reply a main-thread wait is blocked on (for example `IdInformationUpdated`), not just `IdInitDone`.

## Fix
- `include/RemotePlugin.h`: `RemotePlugin::waitForMessage()` counts its running waits in `m_explicitWaitDepth` (new member, guarded by `m_commMutex`).
- `src/core/RemotePlugin.cpp` `pumpBeforeBuffer()`: returns without reading while `m_explicitWaitDepth > 0`. The wait reads every message itself, so nothing is lost; the pump resumes after the wait.
- Audio thread: not touched. `process()` only try-locks `m_commMutex` and never calls the pump. No new allocation, lock or log on it. No control command added.
- Registered in `tests/upstream-modifications.txt` (both product files).

## Regression test
`tests/src/core/RemotePluginAudioPortsTest.cpp`, slot `deferredPumpDoesNotTakeTheReplyAnInitWaitIsBlockedOn`. It drives `RemotePlugin` over a socketpair. Event 1 is queued before the wait: it writes the client's `IdInitDone`, then calls the timer's pump. Event 2 shuts down the peer, which is the only way the buggy wait ends (failed). No sleeps or wall clock.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-174.r1/logs)
- GREEN build `cmake --build build --target zene RemotePluginAudioPortsTest RemotePluginClientE2ETest -j4 > build-1.log` EXIT=0
- GREEN `cd build/tests && ctest -R RemotePluginAudioPorts --output-on-failure > test-1.log` EXIT=0; `ctest -R RemotePluginClientE2E > test-2.log` EXIT=0; the new slot alone (`test-1-slot.log`) EXIT=0
- RED (4b) `git diff -- include/RemotePlugin.h src/core/RemotePlugin.cpp > fix.patch && git apply -R fix.patch` EXIT=0; rebuild (`build-2.log`) EXIT=0; `timeout 300 ctest -R RemotePluginAudioPorts > test-3.log` EXIT=8: `'!plugin.failed()' returned FALSE. (the wait ended failed: the deferred pump took IdInitDone ...)` at RemotePluginAudioPortsTest.cpp:1294 (33 passed, 1 failed)
- Re-apply `git apply fix.patch` EXIT=0; rebuild (`build-3.log`) EXIT=0; `ctest -R RemotePluginAudioPorts > test-4.log` EXIT=0

## Gates
`python3 .../feature_check.py <worktree>` could not run: EXIT=1. Its baseline step runs `git -C .../gate-baselines/tree checkout -q --detach <sha>`, which the bunny-guard refuses ("is not allowed in a Bunny lane"). See `gates.log`. I did not work around this. The complexity and file-length gates are UNVERIFIED by me. The new code is a counter and an early return; `pumpBeforeBuffer` gains one branch.

## Notes
- No local TSan. Race reasoning: `m_explicitWaitDepth` is only touched under the recursive `m_commMutex`; the pump takes the same lock before reading it.

## Other findings
- None.

Delegation: Haiku ran the green build/test, the red (reverse-patch) build/test, the restore, and the final status. I reviewed `git status`/`diff --stat` and the RED/GREEN log tails.

## Self-check
- RED/GREEN: with the product change reverted the new slot fails (ctest EXIT=8, `test-3.log`, RemotePluginAudioPortsTest.cpp:1294); with it ctest EXIT=0 (`test-4.log`).
- Deterministic: no sleeps or timing. Both events are queued with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` before the wait starts and run in order in the wait's first `processEvents` pass. The socketpair's EOF is the seam that ends the buggy wait. The ordering rests on Qt delivering posted events in FIFO order.
- Cause and siblings: the cause is the pump reading while a wait is active. The guard is in the single `RemotePlugin::waitForMessage()` override, which every caller reaches (`waitForInitDone` in `src/core/RemotePlugin.cpp:402`, `VstPlugin.cpp:219,327`, `ZynAddSubFx.cpp:626`). `waitForReplyWithin` does not spin the event loop, so it is not affected. The pump is the only timer path that reads messages (`applyDeferredClientRequests`, `src/core/RemotePlugin.cpp:697-699`).
- Collateral: no save format, protocol or limit changed. The pump only skips ticks during a wait, and ticks outside a wait behave as before. RemotePluginClientE2ETest still passes (`test-2.log`, EXIT=0).
- Gates: `feature_check.py` could not run here (the bunny-guard refuses its baseline `git checkout`; see `gates.log`), so the gate row stays FAIL for that environmental reason. I did not work around it.
