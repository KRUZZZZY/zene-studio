FIXED

# cluster new-p14-228 - PCP renewals use a new nonce and leave the old mapping to expire

## Decision

REAL, and fixed. A PCP mapping's identity on the wire is the client address, the nonce, the protocol and the
internal port; `PmpMapper::map()` regenerated the nonce on every call, and `PortMapping::renew()` calls the same
`map()` entry point as a fresh start. So every renewal created a second PCP mapping instead of extending the
first, and `unmap()` could only ever delete the newest one - the original stayed on the gateway until its lease
expired.

## Evidence (base 050/m0-train-76, before the fix)

- `src/core/PortMappingPmp.cpp:124-125` - `map()` regenerated the nonce unconditionally:
  `m_nonce = QByteArray(PcpNonceBytes, Qt::Uninitialized); QRandomGenerator::system()->fillRange(...)`, with no
  check for an open mapping.
- `src/core/PortMapping.cpp:201-208` - `renew()` calls `m_pmp->map(m_internal, m_result.externalPort, PmpLifetimeS)`,
  the same entry point as `start()`, with no refresh flag.
- `src/core/PortMapping.cpp:192-196` - `succeed()` arms the renewal timer at half the granted lease, so `renew()`
  is the steady-state path, not an edge case.
- `src/core/PortMappingCodec.cpp:225-241` - `encodePcpMapRequest()` puts the nonce at bytes 24-35 of the PCP MAP
  request; `:243-261` - `decodePcpReply()` only accepts a reply whose nonce matches (`bytes.mid(24, 12) != nonce`),
  so the nonce is the mapping's identity in both directions.
- `src/core/PortMappingPmp.cpp:139-141` (base `118-123`) - `unmap()` deletes with the single `m_nonce` member, so
  after a renewal only the newest mapping could be deleted.

## Fix

- `src/core/PortMappingPmp.cpp:83-91` - `map()` decides `refresh` from the state before it is cleared: the last
  attempt succeeded with PCP and the internal port is unchanged. `PortMapping::renew()` is the only caller that
  maps the same internal port again after a success; `start()` calls `stop()` first (`PortMapping.cpp:117`),
  which clears the result, so a distinct mapping and a restart of a pending attempt still get a fresh nonce.
- `src/core/PortMappingPmp.cpp:131-135` - the nonce is generated only when not refreshing.
- `src/core/PortMappingPmp.cpp:206-217` - `abandonPcp()`: when a refresh's PCP step is refused, unanswered or
  grants nothing, the old PCP mapping is expired with a lifetime-0 PCP MAP carrying the preserved nonce before
  the NAT-PMP fallback, because the NAT-PMP result has no nonce to delete it with. All four PCP-abandon sites
  (`onTimeout()`, `pmpOnly`, error result, missing mapping) go through it.
- `src/core/PortMappingPmp.cpp:167-170` - `unmap()` clears the nonce and the refresh flag after the delete, so
  the next distinct start generates a fresh one.
- The socket replacement in `map()` (lines 96-124) is untouched: with a preserved nonce, the fresh endpoint is
  what disregards stale replies from the previous attempt.
- `include/PortMapping.h:94` (`abandonPcp` declaration) and `:111` (`m_refreshingPcp` member).

## Regression tests

Declared in `tests/src/core/PortMappingCodecTest.cpp` (slots `pcpRenewalKeepsTheMappingNonce`,
`pcpRenewalFallingBackExpiresTheOldMapping`) and defined in `tests/src/core/PortMappingGrantTest.h` together with
the helpers `loopbackEndpoints()`/`discardQueuedGatewayDatagrams()`. The definitions were moved to the split
header because the .cpp is at the 500-code-line per-file ratchet - the same reason that header already exists
(its top comment was updated to say it holds these cases too).

- `pcpRenewalKeepsTheMappingNonce`: real PCP gateway on 127.0.0.1, `start(41740)`, then the renewal timer is
  stopped and `renew()` is called directly. Asserts the renewal's PCP MAP request carries the first request's
  nonce, that the lifetime-0 delete from `stop()` carries it too, and that a fresh `start()` after the stop uses
  a different nonce (guards over-preservation).
- `pcpRenewalFallingBackExpiresTheOldMapping`: PCP succeeds, then the gateway stops speaking PCP; the renewal
  must send the lifetime-0 PCP delete with the preserved nonce before NAT-PMP's address/map requests, and the
  final result is `nat-pmp`.

## Test matrix

- Normal path: PCP map, renewal, delete, fresh start - `pcpRenewalKeepsTheMappingNonce`.
- Failure path: PCP renewal refused, fallback to NAT-PMP and the old mapping expired -
  `pcpRenewalFallingBackExpiresTheOldMapping`.
- Exhaustion: retries inside one attempt already reuse `m_nonce` (`sendCurrent()`); the tests pin the retry
  schedule to 60 s so no retry can interleave.
- Reconfiguration: fresh start after stop gets a new nonce; a pending restart never has an `ok` result, so it
  keeps getting a fresh nonce (existing `restartMapIgnoresStaleReply`,
  `staleAnswerAfterStopAndRestartCannotPoisonTheNewAttempt` and `pmpIgnoresLatePcpReplyAfterUnmap` still pass).
- Audio thread: not applicable - `PortMappingPmp` is control/network code; no audio-path file or function was
  touched.
- Platform: pure Qt Network code, no platform-specific path; no Qt-6-only API added.

## Commands and exit codes (this session)

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-228.r1/logs`.

- Build `zene` with the header change: `cmake --build build --target zene -j4` -> EXIT=0 (`build-10-zene.log`).
- RED (product change reverted, final test code):
  `git diff -- src/core/PortMappingPmp.cpp include/PortMapping.h > logs/fix.patch && git apply -R logs/fix.patch`
  -> EXIT=0;
  `cmake --build build --target PortMappingCodecTest -j4` -> EXIT=0 (`build-11-red-final.log`);
  `ctest -R '^PortMappingCodecTest$' --output-on-failure` (from `build/tests`) -> EXIT=8
  (`test-9-red-final.log`; both new tests fail: renewal nonce differs, and the fallback has 4 requests instead
  of 5).
- GREEN (fix restored): `git apply logs/fix.patch` -> EXIT=0;
  `cmake --build build --target PortMappingCodecTest -j4` -> EXIT=0 (`build-12-green-final.log`);
  `ctest -R '^PortMappingCodecTest$' --output-on-failure` (from `build/tests`) -> EXIT=0
  (`test-10-green-final.log`).
- Sibling family: `ctest -R 'PortMapping|Collab|UpnpMapper' --output-on-failure` (from `build/tests`) -> EXIT=0,
  7/7 passed (`test-11-siblings-final.log`).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` -> EXIT=0
  (`feature-check-2.log`; all eight rows PASS).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: build EXIT=0,
   `ctest -R '^PortMappingCodecTest$'` EXIT=8 (`test-9-red-final.log`). Restored: build EXIT=0, same ctest
   EXIT=0 (`test-10-green-final.log`). The patch was applied and reversed with `git apply` (EXIT=0 both ways) and
   contains only `src/core/PortMappingPmp.cpp` and `include/PortMapping.h`, no test hunks.
2. **The test is deterministic.** No sleep or wall-clock wait: the renewal timer is stopped and `renew()` is
   called directly; the fake gateway is a real UDP socket on 127.0.0.1 reached through the `TestEndpoints` seam;
   retries are pinned to 60 s so they cannot fire; replies are produced synchronously by the fake gateway from
   the request bytes; `QTRY_COMPARE_WITH_TIMEOUT` only pumps events. The only randomness is the 96-bit nonce,
   so "nonces differ" would need a 2^-96 collision to pass falsely.
3. **The fix is at the cause and complete.** Callers of `PmpMapper::map()`: `PortMapping::start()` (stops first,
   so no result is preserved) and `PortMapping::renew()` (the refresh). Siblings checked: `unmap()` (delete then
   invalidate), the pending-restart path (no `ok` result, fresh nonce), the socket replacement (kept as the
   stale-reply defence), the PCP-to-NAT-PMP fallback (old mapping expired, not orphaned), and the UPnP path
   (uses no nonce, unchanged).
4. **No collateral damage.** The nonce is not serialized (`MappingResult::toJson()` has no nonce field,
   `PortMappingPmp.cpp:56-63`), so saved project/result data is unchanged; no save/load format was touched and no
   new limit was added. The refresh key only preserves when the last result was an `ok` PCP mapping for the same
   internal port, so no other caller changes behaviour.
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED.

## Other findings

- The delete datagrams are best effort, as `unmap()` already documents: if the PCP delete is lost (or the
  renewal cannot even rebind its socket), the old mapping still expires with its lease. This is the existing
  contract, not something this fix changes.
