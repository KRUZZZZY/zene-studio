FIXED

# cluster new-p16-173-port - a malformed version-zero packet can trigger PCP fallback

## Verdict: REAL

At branch base `1175fb927`, `decodePcpReply` (`src/core/PortMappingCodec.cpp:246-253` before the fix) read:

```cpp
if (bytes.size() >= 4 && bytes.at(0) == 0)
{
	reply.pmpOnly = get16(bytes, 2) == 1;  // a NAT-PMP gateway answering "unsupported version"
	return reply;
}
```

Any datagram of 4+ bytes starting with version 0 whose bytes 2-3 were `00 01` set `pmpOnly`, with no
check on the opcode byte and no check that the packet held the rest of a NAT-PMP response header.
The sole caller, `PmpMapper::handlePcp` (`src/core/PortMappingPmp.cpp:223-227`), acts on that flag
immediately and irreversibly for the attempt:

```cpp
if (reply.pmpOnly) { m_pcpFailure = ...; advance(Step::PmpAddress); return; }
```

So a truncated packet (`00810001`), a request-shaped packet (opcode 1, response bit clear), or a
different NAT-PMP opcode (address response `0x80`, TCP-map response `0x82`, TCP-map request `0x02`,
`0xff`) all ended the PCP attempt and fell back to NAT-PMP, instead of being ignored while the PCP
retries ran. The sender filter in `PmpMapper::onReadyRead` (`src/core/PortMappingPmp.cpp:209-210`,
gateway address and configured service port only) does not save this: the packet only has to come
from the gateway endpoint, malformed or not.

A legitimate NAT-PMP-only gateway's "unsupported version" answer is an 8-byte NAT-PMP response
header (version, opcode, 16-bit result code 1, 32-bit epoch; RFC 6886 section 3.5). Its opcode byte
is `0` in the RFC's unsupported-version diagram, or `128 + request opcode` = `0x81` for a PCP MAP
request in gateways such as miniupnpd (`resp[1] = 128 + req[1]`, result 1, 8-byte reply; the bytes
this repo's fake gateways have always sent, e.g. `tests/src/core/PortMappingCodecTest.cpp:205`).
External references used: RFC 6886 (https://www.rfc-editor.org/info/rfc6886/, section 3.5) and the
miniupnpd `natpmp.c` source (https://github.com/miniupnp/miniupnp/blob/master/miniupnpd/natpmp.c).

Siblings checked, and left alone on purpose:

- `decodePmpReply` (`src/core/PortMappingCodec.cpp:208-218`) already requires 8+ bytes, version 0 and
  the response bit, and per-opcode payload minimums; `handlePmp`
  (`src/core/PortMappingPmp.cpp:238-256`) additionally requires the exact expected opcode (128 or
  130) before acting. No change needed there.
- The PCP-shaped path (same function, now `src/core/PortMappingCodec.cpp:261-263`) already requires
  60+ bytes, version 2, opcode `0x81` and a matching 12-byte nonce. Untouched.
- `decodePcpReply` has exactly one product caller (`handlePcp`, above) and was found by searching
  `decodePcpReply`/`pmpOnly` across the tree; there is no second path into the fallback.

## The fix

`src/core/PortMappingCodec.cpp:249-260`: a version-zero packet now sets `pmpOnly` only when it is
the full unsupported-version answer - at least 8 bytes (the whole response header, as
`decodePmpReply` requires), result code 1, and an opcode byte of `0` (RFC 6886) or `0x81`
(128 + PCP MAP opcode, miniupnpd). Anything else returns an invalid, non-`pmpOnly` reply, which
`handlePcp` ignores; the attempt then uses its normal retry schedule, and `PmpMapper::onTimeout`
(`src/core/PortMappingPmp.cpp:188-200`) still falls back to NAT-PMP when the PCP retries exhaust.
So a stricter-than-real gateway is at worst delayed to that timeout fallback, never locked out.
No header change, no saved-data or project change, no control command, nothing on an audio path.

## Test matrix (prerequisites confirmed before editing)

The regression target `PortMappingCodecTest` exists (`tests/CMakeLists.txt` ctest registration,
`tests/src/core/PortMappingCodecTest.cpp` in `tests/fork-sources.txt`); baseline build and run
before any change: build-1.log EXIT=0, test-1-baseline.log EXIT=0.

| Path | Case | Covered by |
| --- | --- | --- |
| normal | legitimate unsupported-version answers, both opcode forms (`0081...` and `00...`, 8 bytes) | `malformedVersionZeroPacketDoesNotTriggerPmpFallback` (new, first two assertions); pre-existing `pcpEncodeDecode:205` and `natPmpAgainstFakeGateway` |
| normal | PCP MAP success with nonce | `pcpEncodeDecode`, `pcpAgainstFakeGateway` (existing, still green) |
| failure | truncated version-zero packets (4 and 7 bytes, missing epoch bytes) | `malformedVersionZeroPacketDoesNotTriggerPmpFallback` (new) |
| failure | opcode bytes `01` (request), `80`, `82`, `02`, `ff` with result 1; and result code 2 | `malformedVersionZeroPacketDoesNotTriggerPmpFallback` (new) |
| exhaustion | malformed packet ignored, PCP retries exhaust, timeout falls back to NAT-PMP | `silentGatewayFailsPlainly`, `wrongPortGatewayRepliesAreIgnored` (existing, still green); the timeout fallback itself is `src/core/PortMappingPmp.cpp:192-196` |
| reconfiguration | restart/stop/unmap paths around a PCP attempt | `restartMapIgnoresStaleReply`, `staleAnswerAfterStopAndRestartCannotPoisonTheNewAttempt`, `pmpIgnoresLatePcpReplyAfterUnmap`, `stopCancelsAPendingPortMapping` (existing, still green) |
| audio thread | not applicable: the mapper runs on the main thread from `QUdpSocket::readyRead`; nothing added touches a process/render path | design review of the changed lines |
| platform | Qt-only byte checks (`QByteArray`, `quint8` casts already used in this file); the test is inside the existing `#ifdef ZENE_HAVE_COLLAB` block, which this build defines | family build/run below |

## Commands and EXIT codes (all from this session's logs)

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-173-port.r4/logs/`
(`$LOGS` below means that folder). Every build/test command was run unpiped with output redirected
to a numbered log there; exit codes are the `$?` echoed after each run.

Baseline (before any change, base `1175fb927a071b0b3b8a48378bad2c4214607e1a`):

```
cmake --build build --target PortMappingCodecTest -j4      build-1.log        EXIT=0
cd build/tests && ctest -R PortMappingCodecTest            test-1-baseline.log  EXIT=0
```

RED - regression test added, no product change:

```
cmake --build build --target PortMappingCodecTest -j4      build-2-red.log    EXIT=0
cd build/tests && ctest -R PortMappingCodecTest            test-2-red.log     EXIT=8
  FAIL! PortMappingCodecTest::malformedVersionZeroPacketDoesNotTriggerPmpFallback()
        '!reply.pmpOnly' returned FALSE. (00810001)   at PortMappingPmpOnlyTest.h:26
  (23 passed, 1 failed in the test binary)
```

GREEN:

```
cmake --build build --target PortMappingCodecTest -j4      build-3-green.log  EXIT=0
cd build/tests && ctest -R PortMappingCodecTest            test-3-green.log   EXIT=0
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest UpnpMapperFakeRouterTest -j4
                                                           build-4-family.log EXIT=0
cd build/tests && ctest -R "PortMapping|UpnpMapper"        test-4-family.log  EXIT=0  (3/3 passed)
```

Step 4b - product patch removed and restored (`$LOGS/fix.patch`, product file only;
recorded in `$LOGS/4b.log`):

```
git diff -- src/core/PortMappingCodec.cpp > $LOGS/fix.patch                  EXIT=0
git apply -R $LOGS/fix.patch                                                 REVERSE-APPLY EXIT=0
cmake --build build --target PortMappingCodecTest -j4                        build-5-reverted.log   EXIT=0
cd build/tests && ctest -R PortMappingCodecTest                              test-5-reverted.log    TEST-REVERTED EXIT=8
cd build/tests && ./PortMappingCodecTest malformedVersionZeroPacketDoesNotTriggerPmpFallback
                                                                             SINGLE-REVERTED EXIT=1
git apply $LOGS/fix.patch                                                    REAPPLY EXIT=0
cmake --build build --target PortMappingCodecTest -j4                        build-6-reapplied.log  BUILD-REAPPLIED EXIT=0
cd build/tests && ctest -R PortMappingCodecTest                              test-6-reapplied.log   TEST-REAPPLIED EXIT=0
cd build/tests && ./PortMappingCodecTest malformedVersionZeroPacketDoesNotTriggerPmpFallback
                                                                             SINGLE-REAPPLIED EXIT=0
git diff -- src/core/PortMappingCodec.cpp | diff - $LOGS/fix.patch           PATCH-MATCH EXIT=0
```

Final rebuild and family run on the staged tree:

```
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest UpnpMapperFakeRouterTest -j4
                                                           build-7-final.log  EXIT=0
cd build/tests && ctest -R "PortMapping|UpnpMapper"        test-7-final.log   EXIT=0  (3/3 passed)
```

Gates (`feature_check.py <worktree>`, saved unpiped):

```
gates-1.log  EXIT=1  (FAIL fork-sources / all-sources-reproduce: the new companion header was not
                      yet staged, so `git ls-files` in the all-sources recipe did not derive it)
git add src/core/PortMappingCodec.cpp tests/src/core/PortMappingCodecTest.cpp \
        tests/src/core/PortMappingPmpOnlyTest.h tests/fork-sources.txt tests/all-sources.txt
gates-2.log  EXIT=0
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

## Registration

- `src/core/PortMappingCodec.cpp` was already registered; no upstream-modifications entry is needed
  for it beyond the existing registration (its change is declared by the gates above).
- `tests/src/core/PortMappingCodecTest.cpp` was already registered in `tests/fork-sources.txt` and
  `tests/all-sources.txt`; it gains only a slot declaration (`:241-242`) and one `#include`
  of the companion header (`:578`).
- `tests/src/core/PortMappingPmpOnlyTest.h` is new (the test definition lives there because
  `PortMappingCodecTest.cpp` is at the 500-code-line per-file ratchet, as with
  `PortMappingGrantTest.h`): registered in `tests/fork-sources.txt` and `tests/all-sources.txt`,
  both ending with a newline. The fork-sources gate required staging it (`git ls-files` derives
  `all-sources.txt`), which is why gates-1 failed and gates-2 passes.
- No new test executable, so `tests/CMakeLists.txt` is unchanged.

## Self-check

Answers to the submit-check ASK items:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
   Reverted: `git apply -R fix.patch` EXIT=0, rebuild EXIT=0 (`build-5-reverted.log`),
   `ctest -R PortMappingCodecTest` **EXIT=8** (`test-5-reverted.log`) and the single new slot
   **EXIT=1** (`test-5-reverted-single.log`, `!reply.pmpOnly` on `00810001`). Restored:
   `git apply fix.patch` EXIT=0, rebuild EXIT=0 (`build-6-reapplied.log`),
   `ctest` **EXIT=0** (`test-6-reapplied.log`) and the single slot **EXIT=0**
   (`test-6-reapplied-single.log`). The initial RED run (test written before the fix) also failed:
   `test-2-red.log` EXIT=8 with the same assertion.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
   values it uses)."** The new slot is a pure function test: it calls `decodePcpReply` directly on
   literal hex byte strings (`PortMappingPmpOnlyTest.h:12-29`) with a fixed nonce. No socket, no
   timer, no `QTest::qWait`/`QTRY_*`, no thread, no clock. The injected values are the malformed
   and legitimate packet hex strings themselves.
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked
   and stays consistent."** The cause is the `pmpOnly` assignment in `decodePcpReply`
   (`src/core/PortMappingCodec.cpp:249-260`); its only product caller is `handlePcp`
   (`src/core/PortMappingPmp.cpp:223-227`), which now simply ignores the malformed packet and keeps
   retrying PCP. Siblings checked: `decodePmpReply` (already 8-byte/response-bit/opcode-checked,
   `src/core/PortMappingCodec.cpp:208-218`) and the PCP-shaped/nonce path in the same function
   (`:261-263`) needed no change; the family run (`test-7-final.log`, 3/3) covers PCP success,
   NAT-PMP-only fallback, wrong-port, silent gateway, restart/stop/unmap and UPnP paths.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check
   you added does not hit other callers that legitimately exceed it."** No save/load, project,
   preset or command-surface file changed; `MappingResult` JSON and renewal behaviour are untouched.
   The tightened check gates only the fast-failover shortcut: both real unsupported-version forms
   (opcode `0x00` per RFC 6886, `0x81` per miniupnpd) still set `pmpOnly` immediately, and any
   other gateway form still reaches NAT-PMP through the existing timeout fallback
   (`src/core/PortMappingPmp.cpp:192-196`) after the PCP retry schedule - the same path the
   silent-gateway test exercises. No caller can legitimately exceed the new minimum-size/opcode
   requirement without that backstop.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
   contract that shows it."** Not applicable: the verdict is FIXED. The pre-fix code quoted above
   (`src/core/PortMappingCodec.cpp:249-253` at base) set `pmpOnly` from bytes 2-3 alone, against
   the RFC 6886 section 3.5 unsupported-version format (8-byte header) that the header comment at
   `include/PortMappingCodec.h:69-70` claims ("answered in NAT-PMP's format").

Remaining checklist:

- Realtime/undo/commands: nothing runs on the audio thread (main-thread `QUdpSocket` handler);
  no allocation/lock/log added to any process/render path; no undo step; no control command added,
  so `ControlCommandsSnapshot` is untouched. Nothing under `src/gui` changed, so no GUI harness or
  screenshot applies. No `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`, `Take*` or
  `AudioEngine*` file changed, so no state-sequence artifact applies.
- No test, gate or ratchet was weakened; no skip was added (`QSKIP`/`QEXPECT_FAIL` absent from the
  new test). New test function complexity is a single loop, well under CCN 10 (gates-2 PASS).
- Local TSan does not run on this box; the change is a pure decode of an already-received datagram
  on the caller's thread, so no new race is introduced.
- Gates: `gates-2.log` RESULT: PASS, EXIT=0; rerun after this report was added and staged,
  `gates-3.log` RESULT: PASS, EXIT=0 (6 changed files, including this report).
- Every build and test log for this cluster is in
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-173-port.r4/logs`
  (build-1..7, test-1-baseline, test-2-red, test-3-green, test-4-family, test-5/6-reverted/reapplied
  and singles, test-7-final, gates-1, gates-2, gates-3, fix.patch, 4b.log).

## Other findings

- NAT-PMP has no transaction id or nonce, so a *well-formed* unsupported-version packet from the
  gateway endpoint is indistinguishable from a spoofed one; the sender filter
  (`src/core/PortMappingPmp.cpp:209-210`) plus the canonical 8-byte/opcode shape are all the
  protocol offers here. That is inherent to falling back per RFC 6886 and is not changed by this fix.
- `decodePmpReply` accepts unknown response opcodes (e.g. `0x83`) as `valid` with no payload;
  `handlePmp`'s exact-opcode check (`src/core/PortMappingPmp.cpp:241-242`) makes that harmless.
  Noted only; no behaviour depends on it beyond the ignored packet.
