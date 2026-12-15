FIXED

# cluster new-p14-229 — a zero-lease reply is reported as a successful mapping

Finding: `src/core/PortMappingPmp.cpp:180-185, 193-203` (Luna's patrol; the line numbers have moved since — the
handlers are `handlePcp`/`handlePmp`). Both PCP and NAT-PMP handlers took a result-code-0 answer with lifetime 0 as a
success and reported the port as open.

## Verdict: REAL

Evidence in the code as it was on this branch (`8e48d6bd35`, before the fix):

- `src/core/PortMappingPmp.cpp:221-228` (`handlePcp`): `if (reply.result != 0) { ...fall back to NAT-PMP... }`, then,
  for **any** lifetime, `m_result.lifetime = reply.lifetime;` and `finish(true, "the router opened TCP port %1 (PCP)")`.
- `src/core/PortMappingPmp.cpp:236-248` (`handlePmp`): the same for NAT-PMP (`finish(true, ... (NAT-PMP))`).
- `src/core/PortMappingCodec.cpp:120` and `:252`: the decoders hand the raw granted lifetime through, so a zero
  lifetime reaches the handlers unchanged.
- `include/PortMapping.h:58`: `quint32 lifetime = 0;  //!< seconds; 0 = permanent (UPnP only)`. The contract says a
  zero lifetime is the UPnP permanent lease and nothing else; PCP/NAT-PMP never mean "permanent" by it.
- `src/core/PortMapping.cpp:192-197` (`PortMapping::succeed`): the renewal timer is armed only `if (result.lifetime > 0)`,
  so a zero-lease "success" is reported once and never renewed — exactly the failure the finding describes: the
  port is announced (`MappingResult::toJson`, `CollabSession`'s invite address at `src/core/CollabSession.cpp:91`)
  while the router has no mapping, or has just deleted it.
- Upstream contract: RFC 6886 3.3 (fetched this session from `https://www.rfc-editor.org/rfc/rfc6886.txt`): "The Port
  Mapping Lifetime is an unsigned integer in seconds. The NAT gateway MAY reduce the lifetime from what the client
  requested." A gateway that reduces it to 0 has granted no lease. PCP carries the same granted lifetime in the MAP
  response header field the code decodes (`src/core/PortMappingCodec.cpp:252`, RFC 6887 11.2).

A delete answer (the one case where lifetime 0 is the success) is not handled by these code paths at all:
`PmpMapper::unmap()` sets the step to Idle and `onReadyRead` drops every datagram while Idle.

## The fix

`src/core/PortMappingPmp.cpp` (only product file changed, +23 lines):

- New `missingMappingReason(requested, granted, externalPort)` (`:40-52`): returns why a success answer left no
  mapping — a zero granted lifetime for a request that asked for a lease, or an external port of 0 — and an empty
  string when the answer really did open the port. It returns empty when the request itself was a deletion request
  (`requestedLifetime == 0`), so the codec's documented delete form ("lifetime 0 with external port 0 deletes the
  mapping", `include/PortMappingCodec.h:61`) and `unmap()` keep working.
- `handlePcp` (`:222-223`): a rejected grant is recorded as the PCP failure and falls back to NAT-PMP, exactly as a
  PCP error result does (`:221`), so the message chain and the UPnP fallback stay as they are.
- `handlePmp` (`:243-244`): a rejected grant finishes the attempt with `NAT-PMP: <reason>` and no retry.

Callers and siblings checked and left consistent:

- `PmpMapper` has one caller, `PortMapping::onPmpFinished` (`src/core/PortMapping.cpp:161-166`): an `ok == false`
  result there already means "record the failure, try UPnP", which is what a granted-nothing answer should produce.
- `UpnpMapper` (`src/core/PortMappingUpnp.cpp:224,232-234`) keeps its own lease: it reports the lease it *asked* for,
  and 0 is its documented permanent lease (retried on error 725), so the guard is not applied there.
- `MappingResult::toJson` and `PortMapping::toJson` are unchanged; no saved data, project file or command surface
  is touched, and no header changed (only the one .cpp is rebuilt).

## Regression test

`tests/src/core/PortMappingCodecTest.cpp` gains three slots, defined in the registered companion header
`tests/src/core/PortMappingGrantTest.h` (split out because the .cpp is at the 500-code-line per-file ratchet; the
same split the branch already carries for `ExportWavDitherInterleavedTest.h`). The fake gateway gained the two
values a test injects: the granted lifetime and the granted external port (`m_grantedLifetime`,
`m_grantedExternalPort`), plus an `externalPort`/`lifetime` parameter on `runMapper()`.

| Path | Case | Test |
| --- | --- | --- |
| normal | PCP success, 7200 s lease, port 40001 | `pcpAgainstFakeGateway` (existing, still green) |
| normal | NAT-PMP success, 7200 s lease, port 40000 | `natPmpAgainstFakeGateway` (existing, still green) |
| normal | the first renewal keeps re-arming | `renewalKeepsLeaseRenewing` (existing, still green) |
| failure | PCP success with lifetime 0 | `pcpZeroLeaseIsNotAMapping` (new) |
| failure | NAT-PMP success with lifetime 0 | `natPmpZeroLeaseIsNotAMapping` (new) |
| failure | success with external port 0, both protocols | `grantedPortZeroIsNotAMapping` (new) |
| reconfiguration / deletion | a deletion request's own zero-lifetime, port-zero answer is still a success | `pcpZeroLeaseIsNotAMapping`, second half (new) |
| exhaustion | PCP refused, NAT-PMP map answered with no lease: fails once, does not retry (`m_requests.size() == 3`) | `natPmpZeroLeaseIsNotAMapping` (new) |
| audio thread | not applicable: the mapper runs on the main thread from a `QUdpSocket` readyRead; nothing added touches a process/render path | — |
| platform | Qt 5/Qt 6: only `QUdpSocket`, `QSignalSpy`, `QByteArray` (already used here); the tests are inside the existing `#ifdef ZENE_HAVE_COLLAB` block, and the non-collab branch keeps its pre-existing compile-out | — |

## Commands and EXIT codes (all from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-229.r1/logs/`.

Baseline before any change (branch `8e48d6bd35`):

```
cmake --build build --target PortMappingCodecTest PortMappingOrchestratorTest -j4      build-1.log  EXIT=0
cd build/tests && ctest -R "PortMapping" --output-on-failure                            test-1.log   EXIT=0   (2/2 passed)
```

RED — test added, no product change:

```
cmake --build build --target PortMappingCodecTest -j4                                   build-2.log  EXIT=0
cd build/tests && ctest -R "PortMappingCodecTest" --output-on-failure                   test-2-red.log EXIT=8 (20 passed, 3 failed)
  FAIL!  PortMappingCodecTest::pcpZeroLeaseIsNotAMapping() '!rejected.ok' returned FALSE.
  FAIL!  PortMappingCodecTest::natPmpZeroLeaseIsNotAMapping() '!result.ok' returned FALSE.
  FAIL!  PortMappingCodecTest::grantedPortZeroIsNotAMapping() '!natPmp.ok' returned FALSE.
```

GREEN — fix in `src/core/PortMappingPmp.cpp`:

```
cmake --build build --target PortMappingCodecTest zene -j4                              build-3.log  EXIT=0
cd build/tests && ctest -R "PortMapping" --output-on-failure                            test-3-green.log EXIT=0 (2/2 passed)
```

Step 4b — the product patch removed and restored (`git diff -- src/core/PortMappingPmp.cpp > .../fix.patch`):

```
git diff -- src/core/PortMappingPmp.cpp > <logs>/fix.patch                              4b-final.log  PATCH EXIT=0
git apply -R <logs>/fix.patch                                                          4b-final.log  REVERSE-APPLY EXIT=0
cmake --build build --target PortMappingCodecTest -j4                                  build-7-reverted.log  BUILD-REVERTED EXIT=0
cd build/tests && ctest -R "PortMappingCodecTest" --output-on-failure                   test-7-reverted.log   TEST-REVERTED EXIT=8
cd build/tests && ./PortMappingCodecTest pcpZeroLeaseIsNotAMapping                      4b-final.log  REVERTED pcpZeroLeaseIsNotAMapping EXIT=1
cd build/tests && ./PortMappingCodecTest natPmpZeroLeaseIsNotAMapping                   4b-final.log  REVERTED natPmpZeroLeaseIsNotAMapping EXIT=1
cd build/tests && ./PortMappingCodecTest grantedPortZeroIsNotAMapping                   4b-final.log  REVERTED grantedPortZeroIsNotAMapping EXIT=1
git apply <logs>/fix.patch                                                              4b-final.log  REAPPLY EXIT=0
cmake --build build --target PortMappingCodecTest -j4                                  build-8-reapplied.log BUILD-REAPPLIED EXIT=0
cd build/tests && ctest -R "PortMappingCodecTest" --output-on-failure                   test-8-reapplied.log  TEST-REAPPLIED EXIT=0
cd build/tests && ./PortMappingCodecTest pcpZeroLeaseIsNotAMapping                      4b-final.log  REAPPLIED pcpZeroLeaseIsNotAMapping EXIT=0
cd build/tests && ./PortMappingCodecTest natPmpZeroLeaseIsNotAMapping                   4b-final.log  REAPPLIED natPmpZeroLeaseIsNotAMapping EXIT=0
cd build/tests && ./PortMappingCodecTest grantedPortZeroIsNotAMapping                   4b-final.log  REAPPLIED grantedPortZeroIsNotAMapping EXIT=0
```

(`git diff -- src/core/PortMappingPmp.cpp | diff - fix.patch` after the re-apply printed nothing: `PATCH-MATCH EXIT=0`.)

The test file was then reorganised into the companion header (the file-length ratchet), so the whole 4b cycle was
run again against the final test code — the RED above is that second, final run (`test-7-reverted.log`); the first
cycle (`4b.log`, same exit codes: `TEST-REVERTED EXIT=8`, each new test `EXIT=1`, then `EXIT=0`) used the identical
assertions before the split.

Final family run and build:

```
cmake --build build --target PortMappingCodecTest -j4                                  build-6.log EXIT=0
cd build/tests && ctest -R "PortMapping" --output-on-failure                            test-6-green.log EXIT=0 (2/2)
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest -j4  build-9-final.log BUILD EXIT=0
cmake --build build --target UpnpMapperFakeRouterTest -j4                               build-10-upnp.log BUILD EXIT=0
cd build/tests && ctest -R "PortMapping|UpnpMapper" --output-on-failure                 test-11-family.log EXIT=0 (3/3 passed)
```

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>     gates-1.log EXIT=1
  (then: FAIL file-length — tests/src/core/PortMappingCodecTest.cpp 509 code lines; fixed by the companion-header split)
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>     gates-2.log EXIT=0
  PASS fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
  complexity (no new item in your files), file-length (no new item in your files) — RESULT: PASS
bash tests/file-length-gate.sh --check                                                 filelength-2.log EXIT=0
```

## Self-check

- **ASK: "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** Both cycles:
  reverted `ctest -R PortMappingCodecTest` → `EXIT=8` and each new test run alone → `EXIT=1`
  (`test-7-reverted.log`, `4b-final.log`); restored → `EXIT=0` per test and `EXIT=0` for the family
  (`test-8-reapplied.log`, `test-8-individual.log`, `4b-final.log`). The RED failure messages are quoted above.
- **ASK: "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."** The tests
  drive the existing fake gateway — a `QUdpSocket` bound on 127.0.0.1 whose port is the only network seam
  (`PmpMapper::setServer(LocalHost, m_gateway.localPort())`, `setRetrySchedule({100, 100})`) — and synchronise on
  `QSignalSpy::wait` for `PmpMapper::finished` (an event, not a sleep). What the gateway grants is injected data:
  `m_grantedLifetime` and `m_grantedExternalPort` (defaults 7200 / -1 keep every existing test's bytes identical),
  and the request path is chosen by `Gateway::Pcp` / `Gateway::PmpOnly`. No `QTest::qSleep`, no `QTRY_*` polling
  added, no thread, no timer expiry relied upon.
- **ASK: "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."** `PmpMapper` has one
  caller (`PortMapping::onPmpFinished`), which already treats `ok == false` as "report the failure, try UPnP";
  `handlePcp` falls back the same way a PCP error result does; `handlePmp` fails once without retrying. The UPnP
  sibling keeps its own lease semantics (`PortMappingUpnp.cpp:224,234`), and `PortMapping::succeed`'s renewal rule
  (`PortMapping.cpp:192`) is now never fed a zero PCP/NAT-PMP lifetime. `PortMappingOrchestratorTest` (which injects
  results straight into `PortMapping`, including the permanent UPnP lease) and `UpnpMapperFakeRouterTest` still pass
  (`test-11-family.log`, 3/3).
- **ASK: "No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it."** No save/load, project or command-surface file changed; `MappingResult::toJson`
  keeps its shape. The new check is gated on `requestedLifetime != 0`, so `PmpMapper::map(port, 0, 0)` (the codec's
  documented deletion request) and `unmap()`'s deletes stay valid — proven by the second half of
  `pcpZeroLeaseIsNotAMapping`, which asserts a deletion answer with lifetime 0 / port 0 is still `ok` over PCP.
  Every pre-existing test in the file keeps its byte-exact expectations (`pcpSuccess` now formats 7200 as
  `be32(7200)`, the same `00001c20`; `grantedPort()` returns the recorded port unless a test injects one).
- **ASK: "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it."** Not applicable: the verdict is FIXED, with the pre-fix code quoted at
  `src/core/PortMappingPmp.cpp:221-228` and `:236-248`, the contract at `include/PortMapping.h:58`, and the
  no-renewal consequence at `src/core/PortMapping.cpp:192-197`.
- **Realtime / undo / commands.** Nothing here runs on the audio thread (the mapper is a `QObject` on the main thread
  handling `QUdpSocket::readyRead`); no allocation, lock, wait or log was added to a process/render path; there is no
  undo step and no control command was added, so `ControlCommandsSnapshot` is untouched.
- **Registration.** `tests/src/core/PortMappingGrantTest.h` is new: registered in `tests/fork-sources.txt` and
  `tests/all-sources.txt` (both end with a newline), and the fork-sources / all-sources-reproduce gates pass
  (`gates-2.log`). The product file `src/core/PortMappingPmp.cpp` was already registered. No new test executable, so
  `tests/CMakeLists.txt` is unchanged.

## Other findings

- `PortMapping::succeed` (`src/core/PortMapping.cpp:192`) would still accept a zero lifetime pushed in by a caller
  other than the mapper (e.g. a future third protocol) and then never renew it. Not changed here: the UPnP permanent
  lease legitimately arrives that way (`PortMappingOrchestratorTest::aPermanentUpnpLeaseNeverRenews` asserts it), so
  a guard there would need a method-based rule; the reported defect is fixed where the reply is decoded.
- `tests/src/core/PortMappingCodecTest.cpp` sits at 487 of the 500-code-line ratchet; the next port-mapping test added to
  it will have to go into the companion header as well.
