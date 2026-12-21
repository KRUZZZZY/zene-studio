FALSE-POSITIVE

# Cluster new-p9-360: "Ping responder state can race with packet handling"

## Verdict

FALSE-POSITIVE. In the shipped wiring there is no concurrent access to
`PingResponder`'s `(mSessionId, mGhostXForm)` pair: every `updateNodeState`
reaches it on the single Link IoContext thread, and every ping `reply()` is a
socket handler on that same thread. The class alone is not thread-safe, but
its Io-thread-only precondition is the design contract for the whole Link
discovery/measurement layer, not a shipped race. No product change is made.

## Evidence (file:line, HEAD `f014192e80`)

The pair and its uses (`src/3rdparty/ableton-link/link/include/ableton/link/PingResponder.hpp`):

- `:59-62` `updateNodeState()` writes `mpImpl->mSessionId` and
  `mpImpl->mGhostXForm` with no lock/atomic.
- `:135-136` `reply()` reads them (`SessionMembership{mSessionId}`,
  `GHostTime{mGhostXForm.hostToGhost(mClock.micros())}`); members are plain
  at `:150-151`. So the class in isolation is not thread-safe — the finding
  is accurate about the header, wrong about the shipped program.

Single Io thread (`.../ableton/platforms/asio/Context.hpp`):

- `:81-99` the production `Context` spawns exactly one thread ("Link Main")
  running `service.run()`.
- `:237-241` `async()` is `::asio::post(*mpService, ...)`, so socket
  handlers, timers and posted continuations cannot run concurrently.
- `.../ableton/platforms/asio/Socket.hpp:62-66,86-92`: `async_receive_from`
  completion (which invokes the handler) is queued on that same
  `io_context`, i.e. on the one worker thread.

The only read path (`reply()`):

- `.../ableton/link/MeasurementService.hpp:119-132` `operator()(from, ...)`
  forwards the packet to `mPingResponder(from, ...)` first (`:124`), then
  iterates `mMeasurementMap`, then re-listens. It is installed as the socket
  handler at `:134` (`mSocket.receive(...)`), so it runs on the Io thread.
- `PingResponder` has exactly one instance: `MeasurementService.hpp:142`
  (`PingResponder<Clock, IoType&>`), constructed at `:106-110`. No other
  `PingResponder` exists in the vendored tree (fff grep: only the definition,
  the `MeasurementService` member, `MANIFEST.tsv`, and Carla's separate
  unbuilt copy under `plugins/CarlaBase/`).

The only write path (`updateNodeState`):

- `MeasurementService.hpp:60-63` -> `:114-117` -> `mPingResponder.updateNodeState(...)`
  is the sole forwarding write.
- `.../ableton/link/Gateway.hpp:79-84` `updateNodeState(pair)` calls it and
  `mPeerGateway.updateState(...)`; `Gateway` is owned by
  `.../ableton/discovery/PeerGateways.hpp:82-89`, whose `updateNodeState`
  writes `mpScannerCallback->mState` (`:84`) and iterates `mGateways`
  (`:85-88`) — the same unsynchronized, Io-confined pattern (sibling checked,
  same contract).
- `.../ableton/discovery/Service.hpp:60` forwards to `mGateways`.
- `.../ableton/link/Controller.hpp:330-337` `updateDiscovery()` ->
  `mDiscovery.updateNodeState(...)` is the sole entry to the chain. Its five
  `updateDiscoveryCallback()` sites (`:390, 409, 466, 507, 536`) all funnel
  through `SessionController.hpp:86` (`updateDiscoveryCallback() {
  this->updateDiscovery(); }`) and are Io-confined:
  - `:390` `handleTimelineFromSession` <- `SessionTimelineCallback`
    (`Controller.hpp:542-550`) <- `Peers::sawPeerOnGateway`
    (`Peers.hpp:197,245-248`) <- `sawPeer` (`Peers.hpp:149-155`) <-
    `PeerGateway::onPeerState` (`discovery/PeerGateway.hpp:106,123`), a
    `UdpMessenger` receive handler on the Io thread.
  - `:409` `handleStartStopStateFromSession` <- `SessionStartStopStateCallback`
    (`Controller.hpp:639-647`) <- `Peers.hpp:254-257`, same Io-thread path.
  - `:466` `handleClientState` <- posted by `setClientState` via
    `mIo->async([this, newClientState] { handleClientState(...); })`
    (`Controller.hpp:225`), and by `handleRtClientState` (`:472-492`) which
    is only invoked from `RtClientStateSetter` (`:595-599`), itself reached
    via the `LockFreeCallbackDispatcher` posting `updateRtStatesCallback()`
    through `mIo->async` (`:558-567,563-564`). The audio thread only pushes
    into the `TripleBuffer`s (`:576-593`); it never calls `updateNodeState`.
  - `:507` `joinSession` <- `JoinSessionCallback` (`Controller.hpp:734-742`)
    <- `SessionController::joinSessionCallback` (`SessionController.hpp:78`)
    <- measurement completion posted with `mIo->async(...)` in
    `Measurement.hpp:242-249` (`finish()`) / `:256-264` (`fail()`), i.e. back
    onto the same Io thread. (`Sessions` measures peers on the Io thread and
    completes through that post; `MeasurePeer` (`Controller.hpp:700-732`)
    only forwards to `Gateway::measurePeer` on the Io thread.)
  - `:536` `resetState` <- `updateEnabled` (`Controller.hpp:601-613`, reached
    from `updateRtStatesCallback` posted via `mIo->async` above) and peer-count
    reset posted at `Controller.hpp:689` (`mController.mIo->async([this] {
    mController.resetState(); })`).

Conclusion: writer and reader are serialized by the single-worker
`io_context`. There is no thread pair that can execute `updateNodeState`
(`PingResponder.hpp:61-62`) concurrently with `reply()` (`:135-136`) in this
tree. The finding's "when" condition ("if a session-state update and an
incoming ping run on different threads") never occurs in the shipped wiring.

## Why no RED/GREEN and no hardening

- A regression test that fails without a fix needs concurrent access. The
  only way to create it is to call `updateNodeState` and `operator()` from
  two threads directly, bypassing the IoContext serialization that is the
  contract. That would test a precondition the class never promises
  (PingResponder stores no IoContext — the `io` ctor arg at
  `PingResponder.hpp:82-91` is used only for the log channel — and the whole
  discovery layer shares the same Io-thread contract: `PeerGateways.hpp:82-89,145,154`,
  `Gateway.hpp:79-84`, `Peers.hpp:197-265`). Procedure step 2/4b does not
  apply: this is a not-real verdict, so step 4b is skipped with the evidence
  above (same handling as `cluster-new-p18-28.md` / `cluster-new-p18-11.md`).
- Adding a mutex to `PingResponder` alone would not make it safe to call
  from another thread (the socket, `mMeasurementMap`, `mPeers`, `mGateways`
  would still race), and would diverge from the byte-identical vendoring
  declared at `src/3rdparty/ableton-link/README.lmms:58-60,94-95` and
  `tests/upstream-modifications.txt:2088`. The existing local-modification
  pattern (ESP32/asio/Windows, `README.lmms:66-93`) is for concrete defects,
  not for documenting this contract. If hardening is ever wanted, the
  smallest consistent change would be documenting the Io-thread precondition
  on the class (and the same note on `PeerGateways`/`Gateway`/`Peers`); it is
  proposed as follow-up below, not made here because "change only the buggy
  behaviour" and there is no buggy behaviour to change.

## Commands run and exit codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-360.r1/logs`

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target AbletonLinkInteropTest AbletonLinkContextStopTest AbletonLinkSessionTest -j4` | 0 | `build-1.log` |
| 2 | `cd build/tests && ctest -R AbletonLinkInteropTest --output-on-failure` | 0 | `test-1.log` (1/1 passed, 20.55s) |
| 3 | `cd build/tests && ctest -R AbletonLink --output-on-failure` (before building the rest) | 8 | `test-2.log` (5 `Not Run`: executables not yet built) |
| 4 | `cmake --build build --target AbletonLinkAllocatorTest AbletonLinkFdSetAdapterTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkWindowsInterfaceScanTest -j4` | 0 | `build-2.log` |
| 5 | `cd build/tests && ctest -R AbletonLink --output-on-failure` | 0 | `test-3.log` (10/10 passed, 21.44s) |
| 6 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | see below | `gates-1.log` |
| 7 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p9-360` | see Self-check | `submit-1.log` |

Notes:

- Command 3's EXIT=8 is not a test failure: the five `Not Run` tests had no
  executable yet. After command 4 built them, command 5 shows the full
  family green at HEAD (no product change): `AbletonLinkSessionTest`,
  `AbletonLinkAllocatorTest`, `AbletonLinkFdSetAdapterTest`,
  `AbletonLinkInteropTest`, `AbletonLinkEsp32RunnerTest`,
  `AbletonLinkWorkDispatcherTest`, `AbletonLinkContextStopTest`,
  `AbletonLinkWindowsInterfaceScanTest`,
  `AbletonLinkSessionTestMulticastAbsent`,
  `AbletonLinkSessionTestMulticastPresent` — 10/10 passed.
  `AbletonLinkInteropTest` builds a real `ableton::Link` peer
  (`tests/src/core/AbletonLinkInteropTest.cpp:202-203`) and exercises
  ping/pong measurement and session joins end-to-end, which is the closest
  in-tree coverage of `PingResponder` (no direct unit test exists; upstream
  tests were not vendored).

## Self-check

- **Regression test FAILS without / PASSES with the product change:** not
  applicable. Verdict is FALSE-POSITIVE and no product file changed, so there
  is nothing to revert (procedure step 4b skipped, with the evidence above).
  The existing family passes unmodified (command 5, EXIT=0).
- **Deterministic (no timing/sleeps/races):** not applicable, no test added.
- **Fix at the cause, callers and siblings checked:** not applicable, no fix.
  The full caller chain was walked and every path is Io-confined (evidence
  above). Siblings sharing the contract were checked and are consistent:
  `PeerGateways.hpp:82-89` (writes `mState`, iterates `mGateways`; scanner
  callback mutates the same map at `:145,154` on the Io thread),
  `Gateway.hpp:79-84`, `Peers.hpp:197-265`, `discovery/Service.hpp:60`.
  `MeasurementService.hpp:119-132` calls `mPingResponder` before iterating
  `mMeasurementMap` in the same handler, so ordering on the Io thread keeps
  the pair consistent.
- **No collateral damage:** no product file changed; wire format, saved
  projects and behaviour are unchanged. No limit or check added.
- **FALSE-POSITIVE evidence (code/contract):**
  `PingResponder.hpp:59-62,135-136,150-151` (the unguarded pair);
  `MeasurementService.hpp:114-117,119-134,142` (sole write/read, single
  instance, socket handler); `Gateway.hpp:79-84`;
  `discovery/PeerGateways.hpp:82-89`; `discovery/Service.hpp:60`;
  `Controller.hpp:225,330-337,390,409,466,507,536,563-564,595-599,689`;
  `SessionController.hpp:78,86`; `Peers.hpp:149-155,197,245-257`;
  `discovery/PeerGateway.hpp:91,94-98,106,123`;
  `Measurement.hpp:242-249,256-264`; `platforms/asio/Context.hpp:81-99,237-241`;
  `platforms/asio/Socket.hpp:62-66,86-92`.
- **Realtime / undo / commands:** no product code changed. Nothing new runs
  on the audio thread (the RT path only pushes to TripleBuffers at
  `Controller.hpp:576-593`). No command added or changed, so the
  `ControlCommandsSnapshot` canary is unaffected. No undo step.
- **Qt 5.15 / MSVC / macOS portability:** no code added.
- **Gates:** `feature_check.py` result in `gates-1.log` (see Commands table);
  `submit_check.py` result in `submit-1.log` — any FAIL/ASK items are
  answered here with the evidence above.

## Other findings

- The Io-thread-only precondition of `PingResponder` (and of
  `PeerGateways`, `Gateway`, `Peers`) is implicit, not documented on the
  class. A future caller that invokes `updateNodeState` off the Io thread
  would create the race the finding describes. Proposed follow-up (not made
  here, to keep the vendored tree byte-identical for a not-real verdict): a
  one-line contract comment on `PingResponder` stating "must only be called
  from the IoContext thread", mirrored where the siblings are documented.
- `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/link/PingResponder.hpp`
  is Carla's separate vendored copy, not built by any Zene target; left alone.
- TSan was not run (does not run on this box, per the brief); the verdict
  rests on the happens-before serialization of the single `io_context`
  worker, cited above.
