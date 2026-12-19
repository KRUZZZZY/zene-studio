FALSE-POSITIVE

# Cluster new-p15-147 — Removed peer gateways keep receiving forever

The finding claims that `PeerGateway::listen()` (`PeerGateway.hpp:82` in
the patrol's numbering) gives the asynchronous receive handler shared
ownership of `Impl`, so erasing the gateway from `PeerGateways` does not
release it or stop its socket, and a packet arriving afterwards can
still report peers and re-arm the loop.

On this branch that ownership does not exist: every handler in the
chain is a `SafeAsyncHandler`, which holds only a `weak_ptr`. Erasing
the gateway drops the last strong owner, the pending handler's `lock()`
fails, and the delivery is dropped — the gateway cannot report a peer
or re-arm. This round pins that contract with new slots in the existing
guiless suite and proves the pins catch the reported defect shape by a
temporary mutation. No product code is changed.

## Verdict evidence

Chain, from the gateway outward:

- `src/3rdparty/ableton-link/link/include/ableton/discovery/PeerGateway.hpp:91`
  — `listen()` calls
  `mMessenger->receive(util::makeAsyncSafe(this->shared_from_this()))`.
  `makeAsyncSafe` wraps in `SafeAsyncHandler`, whose member is
  `std::weak_ptr<Delegate> mpDelegate`
  (`src/3rdparty/ableton-link/link/include/ableton/util/SafeAsyncHandler.hpp:55`);
  `operator()` does `mpDelegate.lock()` and drops the message when the
  lock fails (`SafeAsyncHandler.hpp:48-52`). The strong reference from
  `shared_from_this()` is only the temporary used to build the weak
  pointer; it is released when `listen()` returns.
- `src/3rdparty/ableton-link/link/include/ableton/discovery/UdpMessenger.hpp:145-148`
  — `receive()` stores that handler in `mPeerStateHandler` /
  `mByeByeHandler` (move-assigned lambdas capturing the handler by
  value, `:171-177`); the stored copy is still weak.
- `UdpMessenger.hpp:267-271` — the socket listen is the same idiom:
  `mInterface->receive(util::makeAsyncSafe(this->shared_from_this()), tag)`.
- `src/3rdparty/ableton-link/link/include/ableton/platforms/asio/Socket.hpp:58-66`
  — `receive()` stores the handler in the socket `Impl` and registers
  `util::makeAsyncSafe(mpImpl)` with `async_receive_from`; again weak.
  When the last strong owner of the socket `Impl` goes away, the
  pending `async_receive_from` completion's `lock()` fails and the
  handler is never invoked (`Socket.hpp:86-93`).
- `src/3rdparty/ableton-link/link/include/ableton/platforms/esp32/Context.hpp:115-116`
  — the ESP32 port uses the same `asio::Socket`, so the same weak
  contract holds there; its service runner is a function-local static
  (`:231-235`), not a per-gateway owner.
- `src/3rdparty/ableton-link/link/include/ableton/discovery/PeerGateways.hpp:43`
  — `GatewayMap` is `std::map<IpAddress, Gateway>` **by value**: the
  map entry is the sole strong owner of the gateway (through
  `GatewayPtr`, `Controller.hpp:783`, held in the map at
  `PeerGateways.hpp:154`). Erasure at `:95` (repair), `:145` (stale
  addresses), and `clear()` at `:71` (disable) therefore releases the
  gateway. There is no other strong holder: `InterfaceScanner`'s timer
  handler captures `this` (raw) and `AsioTimer::async_wait` wraps it in
  `makeAsyncSafe` (`AsioTimer.hpp:99-104`); `mPruneTimer`'s handler
  likewise wraps through the timer; the observer's `mpImpl` is
  `Peers`' impl, not the gateway's (`Peers.hpp:171`).
- Destruction then unwinds the whole chain: `GatewayObserver`'s
  destructor calls `gatewayClosed` so peers seen only through the dead
  gateway leave the session (`Peers.hpp:139-146`, `:290-296`), and
  `~Socket::Impl` shuts down and closes the UDP sockets
  (`Socket.hpp:77-84`).

Intended contract, stated in the code itself:
`SafeAsyncHandler.hpp:29-35` — "A utility handler for passing to async
functions that may call the handler past the lifetime of the wrapped
delegate object... avoiding this problem." Removal-by-erasure relying
on weak expiry is the designed lifetime mechanism, not an oversight.

## The regression pin this round adds

`tests/src/core/AbletonLinkContextStopTest.cpp` — three new slots in the
already-registered guiless suite (no new target: see "Why an existing
suite" below):

- `liveGatewayReportsPeerAndRearms()` — negative control: while owned,
  a delivered peer state reaches the observer (`sawPeer`), a bye-bye
  reaches it (`peerLeft`), and each delivery re-arms (`receiveCount`
  1→2→3).
- `removedGatewayDoesNotReportOrRearm()` — destroy the `PeerGateway`,
  then deliver: observer untouched, `receiveCount` stays 1.
- `erasedFromMapDoesNotReportOrRearm()` — move the gateway into a
  `std::map` (the `PeerGateways` shape), erase the entry, deliver:
  same assertions.

Fakes: `FakeMessenger` records every `receive()` and delivers on
demand; `FakeTimer` never fires; `FakeIoContext` only hands out that
timer and Link's `NullLog`; `FakeObserver` counts callbacks. Delivery
is a direct call — no network, no wall clock, no thread, no sleep.

### Why an existing suite and not a new file

A new test target cannot enter this lane's build tree: configuring is
refused by the lane guard (`cmake -S . -B build` →
`bunny-guard: configuring is the parent's job`, EXIT=97,
`logs/configure-1.log`), and the unconfigured target fails with
`No rule to make target` (`logs/build-1.log`, EXIT=2). The host suite
`AbletonLinkContextStopTest` is already registered
(`tests/CMakeLists.txt:2115`, link at `:9862`), already links
`ableton_link` (so it sees the gateway headers), opens no socket, and
grew from 227 to 436 lines — under the 500-line file-length ratchet
(gate: "no new item in your files").

## RED/GREEN proof (mutation)

The reported defect shape is a strong handler. Temporarily changing
`SafeAsyncHandler::mpDelegate` from `weak_ptr` to `shared_ptr`
(`logs/mutation.patch`) reproduces exactly the finding's symptom:

| run | command | log | EXIT |
| --- | --- | --- | --- |
| HEAD (weak) | `ctest -R '^AbletonLinkContextStopTest$' --output-on-failure -V` | `test-1-green-head.log` | 0 (10 passed, 0 failed) |
| mutated (strong) | same | `test-2-red.log` | **8** (8 passed, 2 failed: `removedGateway…` and `erasedFromMap…` — `Actual (fixture.observer->sawPeer): 1`, expected 0) |
| restored (weak) | same | `test-3-green-restored.log` | 0 (10 passed, 0 failed) |

The live-gateway control passes under both, so the pin is not vacuous:
it fails precisely when removal fails to stop reporting/re-arming, and
passes on the branch as shipped. The mutation was reverted with
`git apply -R logs/mutation.patch`; `git diff --stat` afterwards lists
only the test file.

## Test matrix

| path | case | what it asserts |
| --- | --- | --- |
| normal | `liveGatewayReportsPeerAndRearms()` (new) | owned gateway: peer state and bye-bye reach the observer, receive re-arms each time |
| removal (the finding) | `removedGatewayDoesNotReportOrRearm()` (new) | after destruction, pending deliveries are dropped: no observer call, no re-arm |
| reconfiguration | `erasedFromMapDoesNotReportOrRearm()` (new) | map erasure (stale-address / repair / disable paths) stops the gateway identically |
| existing context paths | the suite's five pre-existing slots | `Context::stop()` from worker/another thread, destructor join, exception survival, moved-from no-op — all still pass |
| failure / exhaustion | n/a by contract | no pool, ring or limit is involved; the gateway's only resources are the two UDP sockets, closed by `~Socket::Impl` |
| audio thread | n/a | no product change; the gateway runs on Link's io thread, never the audio thread |
| platforms | linux x86_64 here; windows/macOS/ESP32 by shared header | all platforms instantiate the same `PeerGateway`/`UdpMessenger`/`SafeAsyncHandler` templates; ESP32's `Context` uses the same `asio::Socket` (`esp32/Context.hpp:115-116`) |

## Siblings and callers checked

- `Measurement` and `PingResponder` use the same `makeAsyncSafe`
  receive idiom (`Measurement.hpp:115-118`, `PingResponder.hpp:109-112`
  in the Carla copy; the vendored tree's equivalents reached through
  `Gateway.hpp`). They live inside `link::Gateway` alongside the peer
  gateway, so the same map erasure releases them — the mutation proof
  above covers the shared handler type, not just `PeerGateway`.
- `UdpMessenger`'s own socket listens (`UdpMessenger.hpp:267-271`) and
  its broadcast timer (`:221-228`, raw `this` through `AsioTimer`'s
  weak wrap) follow the same rule: expiry, not cancellation, stops them.
- No caller was changed: `PeerGateways::enable` (`:69-74`),
  `repairGateway` (`:93-102`) and the scanner callback (`:142-146`)
  already just erase/clear; the fix the finding asks for ("shutdown
  that cancels the receive and prevents rearming") is what weak expiry
  already does, with `~UdpMessenger` sending bye-bye on the way out
  (`UdpMessenger.hpp:118-131`).
- No control command, schema or reversibility row is added
  (`ControlCommandsSnapshot` canary untouched); no `src/gui` file
  changed, so no screenshot applies.

## Commands and exit codes (this session)

All builds ran from the worktree root; all ctest runs from
`build/tests`. Logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p15-147.r1/logs`.

| # | command | log | EXIT |
| --- | --- | --- | --- |
| 0 | `cmake --build build --target AbletonLinkPeerGatewayRemovalTest -j4` (abandoned new-target attempt) | `build-1.log` | 2 (`No rule to make target`) |
| 0b | `cmake -S . -B build` | `configure-1.log` | 97 (lane guard) |
| 1 | `cmake --build build --target AbletonLinkContextStopTest -j4` | `build-7.log` | 0 |
| 2 | `ctest -R '^AbletonLinkContextStopTest$' --output-on-failure -V` | `test-1-green-head.log` | 0 (10 passed) |
| 3 | `cmake --build build --target AbletonLinkContextStopTest -j4` (strong-handler mutation applied) | `build-8-red.log` | 0 |
| 4 | `ctest -R '^AbletonLinkContextStopTest$' --output-on-failure -V` | `test-2-red.log` | **8** (2 failed, see above) |
| 5 | `git apply -R logs/mutation.patch` | — | 0 (diff then lists only the test file) |
| 6 | `cmake --build build --target AbletonLinkContextStopTest -j4` | `build-9-green-restored.log` | 0 |
| 7 | `ctest -R '^AbletonLinkContextStopTest$' --output-on-failure -V` | `test-3-green-restored.log` | 0 (10 passed) |
| 8 | `cmake --build build --target AbletonLinkSessionTest AbletonLinkInteropTest AbletonLinkAllocatorTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest zene -j4` | `build-10-family.log` | 0 |
| 9 | `ctest -R '^(AbletonLinkContextStopTest\|AbletonLinkSessionTest\|AbletonLinkInteropTest\|AbletonLinkAllocatorTest\|AbletonLinkEsp32RunnerTest\|AbletonLinkWorkDispatcherTest)$'` | `test-4-family.log` | 0 (6 of 6) |
| 10 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`) |

Note on procedure 4b: there is no product diff to revert — the verdict
is that the reported ownership does not exist on this branch. The
mutation above is the equivalent proof: it installs the reported
defect (strong ownership in the receive handler) and the new slots
fail; removing it makes them pass.

## Gates

`feature_check.py` printed `RESULT: PASS`, exit 0 (`gates-1.log`):
`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures` all exit 0;
`complexity` and `file-length` both "no new item in your files".

## Self-check

- **Decision with evidence: FALSE-POSITIVE.** The finding's premise —
  shared ownership of `Impl` by the pending handler — is contradicted
  by `SafeAsyncHandler.hpp:55` (`std::weak_ptr`) and `lock()`-or-drop
  at `:48-52`, with the same idiom at `PeerGateway.hpp:91`,
  `UdpMessenger.hpp:267-271` and `Socket.hpp:58-66`. The map that owns
  gateways is by value (`PeerGateways.hpp:43`), so erasure is the
  release the finding asks for.
- **Deterministic regression pin.** The three new slots drive fakes
  with direct-call delivery: no clock, sleep, thread or network.
  They pass on HEAD (`test-1-green-head.log`, EXIT=0), fail under the
  reported-defect mutation (`test-2-red.log`, EXIT=8), and pass again
  after revert (`test-3-green-restored.log`, EXIT=0). The live-gateway
  control passes in all three runs, so the failure is specific to
  removal.
- **Cause and completeness.** No product change was needed; every
  strong-holder candidate was checked (map by value, scanner callback
  `shared_ptr` holds the callback not the gateways, timer handlers go
  through the same weak wrap, observer holds `Peers::Impl`, ESP32
  reuses the same socket). The mutation covers the shared handler
  type, so the sibling receive loops (`Measurement`, `PingResponder`,
  `UdpMessenger`'s socket listens) are pinned by the same run.
- **No collateral damage.** `git diff --stat` after the revert lists
  only `tests/src/core/AbletonLinkContextStopTest.cpp`. No saved data,
  project format, limit or command surface is touched; the family run
  (6 of 6, including a full `zene` build) is unaffected.
- **Realtime / undo / commands.** Nothing on the audio thread changed
  (no product diff at all); no control command added; undo untouched.
- **GUI.** No `src/gui` file changed; no screenshot applies.
- **Registration.** No new file: the pin lives in an already-registered
  suite (`tests/fork-sources.txt` / `all-sources.txt` already list it;
  the abandoned new-file attempt was reverted before any registration
  took effect, and the gates pass on the final state).

## Other findings

- The finding's "when" also names gateways disabled while a receive is
  pending. `PeerGateways::enable(false)` clears the map synchronously
  on the caller's thread (`PeerGateways.hpp:69-74`) rather than posting
  to the io thread as the Carla copy does; destruction off the io
  thread is safe for these shared/weak types, and the sockets close in
  `~Socket::Impl` — but a delivery already in flight on the io thread
  at that moment can still complete once before expiry. That is the
  designed weak-handler semantics, not the reported forever-loop.
- `InterfaceScanner::scan()`'s timer handler captures raw `this`
  (`InterfaceScanner.hpp:76-83`); it is safe only because `AsioTimer`
  drops handlers after cancellation/destruction. A future timer type
  without that guarantee would reintroduce the class of bug this
  finding describes — worth a comment at the `makeTimer` seam if the
  timer implementation ever changes.
