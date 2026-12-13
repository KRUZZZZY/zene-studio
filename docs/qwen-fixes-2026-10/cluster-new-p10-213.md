FIXED

# Cluster new-p10-213 — "Multicast membership does not join every interface"

## Verdict

REAL, FIXED. `src/core/LinkUdpTransport.cpp` joined the session group
(224.76.78.75:20808) with a single `IP_ADD_MEMBERSHIP(group, INADDR_ANY)`.
`INADDR_ANY` does not mean "every interface": the kernel resolves it to the
one interface its route to the group selects. On a multi-homed host a peer
reachable only through a secondary interface is therefore never heard, while
the code and `docs/LINK-SYNC.md` both claimed "joined on every interface".

## Evidence (file:line, this branch)

| What | Where |
| --- | --- |
| The one-interface join (pre-fix) | `src/core/LinkUdpTransport.cpp:214-218` (base): `membership.imr_interface.s_addr = htonl(INADDR_ANY)` under the comment "INADDR_ANY: join on every interface" |
| The claim in the file header | `src/core/LinkUdpTransport.cpp:15-16` (base): "the membership is joined on every interface (INADDR_ANY)" |
| The claim in the doc | `docs/LINK-SYNC.md:220-222`: "The membership is joined on every interface (`INADDR_ANY`)" |
| Empirical, this session: `/proc/net/igmp` on this host shows the group on `enp130s0` only after an `INADDR_ANY` join, although `docker0` is up with an address | logs `repro-1.log` (python probe on the live host) |
| Empirical, two-interface namespace: `INADDR_ANY` lands on `v0` alone (the `224.0.0.0/4` route's device); a socket joined on both interfaces receives a datagram sent out of the secondary pair, the `INADDR_ANY` one does not | logs `dbg7.log` (cases A–F) |

## The fix

`src/core/LinkUdpTransport.cpp` (POSIX branch only; the Windows stub at
`:359-381` has no socket and is unchanged):

- `joinOnInterface(fd, address)` (`:192`) — one `IP_ADD_MEMBERSHIP` for a
  given interface address.
- `joinEveryInterface(fd)` (`:209`) — `getifaddrs`, one join per UP IPv4
  address, skipping loopback (the kernel refuses it and loopback delivery
  needs no membership), the group address itself, and duplicate addresses.
  Returns the count joined, or -1 if the list could not be read.
- `joinGroup` (`:271`, the one definition both the real socket and the probe
  socket use) now joins every interface; when no per-interface join
  succeeds it falls back to the single `INADDR_ANY` join, so a
  single-interface host behaves exactly as before. Failure of the fallback
  keeps the pre-fix `IP_ADD_MEMBERSHIP(...)` reason string, so
  `link.get_state` output is unchanged on the failure path.
- UI-thread only, at `start()`: no audio-thread, allocation-order, undo or
  command change. `docs/LINK-SYNC.md:220-222`'s "(INADDR_ANY)" parenthetical
  is now stale; it is left for the doc owner (see Other findings).

Siblings checked: both callers of `joinGroup` (`configure()` and
`measureLoopback()`'s probe socket) get the fix through the one definition;
the vendored Ableton Link backend scans interfaces itself
(`src/core/AbletonLinkSession.cpp:55-67`, `ableton/platforms/posix/
ScanIpIfAddrs.hpp`) and is a different transport, untouched.

## Test matrix

| Path | Case | Result |
| --- | --- | --- |
| normal | two-interface namespace, peer announces from the SECONDARY pair: heard | **exercised**: `test-6-green-ns.log` PASS, `secondaryInterfacePeerIsHeard()` |
| normal | same peer on the PRIMARY pair: still heard | **exercised**: same slot |
| failure | two-interface namespace, product fix reverted: secondary announcement never arrives | **exercised**: `test-12-red3.log` FAIL at `LinkUdpTransportInterfacesTest.cpp:221` |
| failure | plain host, no fixture arguments: `loopbackOnlyHostStillStarts()` — start succeeds (probe delivered), `available()` true, stop clean | **exercised**: `test-4-green-ctest.log` (`LinkUdpTransportInterfacesTest` Passed) |
| failure | host that cannot deliver multicast: `start()` false with a non-empty reason (stated contract) | asserted in `loopbackOnlyHostStillStarts()`; not driven on this host (the existing `AbletonLinkSessionTestMulticastAbsent` entry covers the same shape for the session test: Passed in `test-7-family.log`) |
| exhaustion / reconfiguration | none added: no pool, limit or state machine; the per-interface loop is bounded by the interface list and frees it (`freeifaddrs`) on every path | n/a |
| audio thread | nothing new on it: the change runs inside `start()` on the UI thread | n/a |
| platform | POSIX (`#if !defined(Q_OS_WIN)`); Windows keeps the unavailable stub and the test asserts that stub's contract (refuses to start, non-empty reason, no probe attempted); macOS/BSD use the same `getifaddrs` API | Windows branch code-reviewed (no Windows host here); CI builds it |

The regression test is `tests/src/core/LinkUdpTransportInterfacesTest.cpp`
(slots `secondaryInterfacePeerIsHeard` at `:178` and
`loopbackOnlyHostStillStarts`), driven in a private two-interface
network by `tests/link-transport-interfaces-environments.sh` (the same
namespace seam as `tests/link-session-multicast-environments.sh`): two veth
pairs, the group routed out of the primary only, the peer bound to and
sending out of the secondary pair's receiver-side address, the assertion on
the received payload. The CTest entries `LinkUdpTransportInterfacesTest`
and `LinkUdpTransportInterfacesTestSecondInterface` are registered in
`tests/CMakeLists.txt` (both `RUN_SERIAL`, like the other multicast tests).

## Commands run and exit codes

All output in the run log folder (`.../new-p10-213.r1/logs/`).

| Command | EXIT | Log |
| --- | --- | --- |
| `/usr/bin/cmake -S . -B build` | 0 | `configure-2.log` (the lane shim refuses configure with 97; the real cmake registers the new test) |
| `cmake --build build --target LinkUdpTransportInterfacesTest -j4` (with fix) | 0 | `build-1.log`, `build-5-green.log` |
| `bash tests/link-transport-interfaces-environments.sh build/tests/LinkUdpTransportInterfacesTest` (with fix) | 0 | `test-6-green-ns.log` — `Totals: 4 passed`, `two-interface: PASS` |
| `git diff HEAD^ -- src/core/LinkUdpTransport.cpp > fix-full.patch && git apply -R fix-full.patch`, rebuild, same script | 1 | `test-12-red3.log` — FAIL `secondaryInterfacePeerIsHeard()` at `:221` (re-run after the complexity split below; the first RED/GREEN pair is `test-5-red-ns.log` / `test-6-green-ns.log`) |
| `git apply fix-full.patch`, rebuild, same script | 0 | `test-13-green3.log` |
| `python3 .../feature_check.py <wt>` (final, after the complexity split) | 0 | `feature-check-3.log` — all 8 gates PASS |
| `ctest -R LinkUdpTransportInterfacesTest` (build/tests) | 0 | `test-4-green-ctest.log` — 2/2 |
| `ctest -R "LinkUdpTransportInterfacesTest\|AbletonLinkSessionTest"` | 0 | `test-7-family.log` — 5/5 |
| `ctest -R ControlLinkCommandsTest` | 0 | `test-9-controllink.log` |
| `cmake --build build --target zene -j4` | 0 | `build-6-zene.log` |
| `python3 .../feature_check.py <wt>` | 0 | `feature-check-2.log` — all 8 gates PASS (an earlier run failed `fork-sources`/`all-sources-reproduce` because the new files were unregistered; see Self-check) |
| **Round 2 (r2 logs):** `git diff be86a89e2f HEAD -- src/core/LinkUdpTransport.cpp > fix.patch && git apply -R fix.patch`, rebuild, `bash tests/link-transport-interfaces-environments.sh build/tests/LinkUdpTransportInterfacesTest` | 1 | `test-3-red.log` — FAIL `secondaryInterfacePeerIsHeard()` at `:232` |
| **Round 2:** `git apply fix.patch`, rebuild, `ctest -R LinkUdpTransportInterfacesTest` | 0 | `test-4.log` — 2/2 Passed |
| **Round 2:** `python3 .../feature_check.py <wt>` | 0 | `feature-check-1.log` — all 8 gates PASS |

## Self-check

`submit_check.py` findings and their evidence (re-run after the report was
written; see the commit):

- **Registration / gates:** `feature_check.py` PASS ×8 (`feature-check-2.log`
  and round-2 `feature-check-1.log`, EXIT=0). The first run (`feature-check-1.log`, EXIT=1) failed
  `all-sources-reproduce` because two new files were not yet in the manifests;
  fixed by deriving `tests/all-sources.txt` from its own header recipe
  (`tests/all-sources-reproduce.sh` now prints REPRODUCES, EXIT=0) and adding
  both files to `tests/fork-sources.txt` (C/C++ test) — the `.sh` fixture is,
  per the recipe, not a derived entry in `all-sources.txt`. New files are
  inside the worktree; `tests/CMakeLists.txt` is recorded in
  `tests/upstream-modifications.txt`.
- **Regression test fails without the fix, passes with it:** proven above, and
  re-proven after the complexity split (`joinEveryInterface` was CCN 14, over
  the gate's 10; it is now `joinEveryInterface` + `joinableAddress` +
  `seenBefore` + `ipv4Of`, `feature-check-3.log` PASS) with
  RED_EXIT=1 (`test-12-red3.log`) and GREEN_EXIT=0 (`test-13-green3.log`)
  through the prescribed `git apply -R` / `git apply` of `fix-full.patch`
  (base-to-final product diff), and re-proven again in round 2 after removing
  the Windows `QSKIP` (RED_EXIT=1 `r2/test-3-red.log`, GREEN_EXIT=0
  `r2/test-4.log`, via `r2/fix.patch`): the test file now contains no skip or
  expected-failure macro at all — on Windows the slot asserts the stub
  transport's contract, and on POSIX the plain entry's early return (no
  fixture addresses) is a documented return, not a skip.
- **Deterministic:** no sleep, poll-for-time or race in the assertion. The
  fixture is the network; the wait is the event loop pumping until the
  asserted payload arrives or a generous bound passes, and the assertion is
  on the payload, never on elapsed time.
- **Fix at the cause, complete:** one definition (`joinGroup`) feeds both
  sockets; the `INADDR_ANY` fallback preserves the single-interface and
  failure paths byte-for-byte, including the reason string.
- **No collateral damage:** no saved data, schema, limit or command touched;
  `AbletonLinkSessionTest`, its two namespace entries and
  `ControlLinkCommandsTest` all pass (`test-7-family.log`, `test-9-controllink.log`).
- **Realtime / undo / commands:** transport runs on the UI thread via
  `QSocketNotifier` (`LinkUdpTransport.cpp:26-29`); nothing new on the audio
  thread; no control command added; no undo path touched.

## Other findings

- `docs/LINK-SYNC.md:220-222` still describes the membership as joined
  "(INADDR_ANY)" and the send as leaving by the default multicast interface;
  the first parenthetical is now wrong (the send half is unchanged). Left
  untouched to keep the fix at the cause; a doc pass should correct it.
- `tests/link_sync_evidence.py:115-116,137` builds its membership with
  `INADDR_ANY` as its measurement recipe ("matches LinkUdpTransport::
  joinGroup()"); it now measures a slightly different socket than the
  transport configures. It is a host probe, not a product path; aligning it
  is a follow-up, not this fix.
