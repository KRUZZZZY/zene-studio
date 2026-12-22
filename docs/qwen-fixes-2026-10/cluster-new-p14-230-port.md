FIXED

# Cluster new-p14-230-port: Port: Short PCP error replies are treated as no response

## Verdict evidence

`decodePcpReply()` in `src/core/PortMappingCodec.cpp:243` required
`bytes.size() >= PcpHeaderBytes + PcpMapBytes` (60 bytes) before reading anything,
so a header-only refusal (24 bytes) decoded as `valid=false` and `PortMappingPmp.cpp:220`
returned without touching the mapper, which then spent its retries and fell back
with `m_pcpFailure = "no PCP answer"` (`PortMappingPmp.cpp:187`) instead of the
router's stated refusal. RFC 6887 §7.2 marks opcode-specific data optional in
the common response header, and §8.2 builds error responses by copying the
request, so a gateway may legally send the 24-byte header alone; the
`pinc-portmap` crate documents the same form ("an error response without opcode
data, is exactly HEADER_LEN"), and miniupnpd sends back the request length,
which is the 24-byte header for a malformed/short error path.

The sibling had the identical shape: `decodePmpPayload()` at
`src/core/PortMappingCodec.cpp:109` rejected every NAT-PMP reply shorter than
12/16 bytes, including an 8-byte header-only refusal, even though the result
code sits in the common header it had already read. Both decoders now accept a
non-zero result code at header length, while a short success stays invalid
(it names no address, port or lifetime, and `handlePmp`/`handlePcp` would
otherwise take `missingMappingReason`'s defaults as a granted mapping).
A sub-header response stays invalid on both.

Fix: `src/core/PortMappingCodec.cpp:109` (`decodePmpPayload` returns early on
`result != 0`) and `src/core/PortMappingCodec.cpp:246` (`decodePcpReply` reads
the result/lifetime/epoch from the 24-byte header, requires the full 60 bytes
plus nonce only for a success). No caller change was needed: `handlePcp` already
maps `reply.result != 0` to `pcpResultText(...)` and an immediate fallback, and
`handlePmp` already maps it to `pmpResultText(...)`.

## Regression test

`tests/src/core/PortMappingGrantTest.h` gains `pcpShortErrorDecode()` (header-only
PCP refusal valid with result 2; header-only PCP success invalid; 23-byte invalid;
8-byte NAT-PMP refusals valid, short NAT-PMP successes invalid) and
`pcpShortErrorFallsBackToNatPmp()` (fake gateway answers PCP with the 24-byte
refusal, mapper falls back to NAT-PMP with exactly 3 requests). Declared in
`tests/src/core/PortMappingCodecTest.cpp`, driven by the existing fake gateway.

Deterministic: fixed byte strings, no sleeps, races or wall-clock timing.
Audio thread: none — these are UDP codec functions run in the GUI thread's
event loop; nothing allocates, locks or logs per period, and no control
command was added. Old projects/saved data: unaffected (wire decode only).

## Commands and EXIT codes

Run from the worktree unless noted; logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-230-port.r2/logs`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Baseline build | `cmake --build build --target PortMappingCodecTest -j4` | build-1.log | 0 |
| Baseline test | `ctest -R PortMappingCodecTest --output-on-failure` (from build/tests) | test-baseline.log | 0 |
| RED build | `cmake --build build --target PortMappingCodecTest -j4` | build-red.log | 0 |
| RED test | `ctest -R PortMappingCodecTest --output-on-failure` | test-red.log | 8 (3 FAIL: `natPmpEncodeDecode`, `pcpShortErrorDecode`, `pcpShortErrorFallsBackToNatPmp`) |
| GREEN build | `cmake --build build --target PortMappingCodecTest -j4` | build-green2.log | 0 |
| GREEN test | `ctest -R PortMappingCodecTest --output-on-failure` | test-green2.log | 0 |
| zene build | `cmake --build build --target zene -j4` | build-zene-final.log | 0 |
| 4b reversed build | `cmake --build build --target PortMappingCodecTest -j4` after `git apply -R .../fix2.patch` | build-4b2-reversed.log | 0 |
| 4b reversed test | `ctest -R PortMappingCodecTest --output-on-failure` | test-4b2-reversed.log | 8 |
| 4b restored build | `cmake --build build --target PortMappingCodecTest -j4` after `git apply .../fix2.patch` | build-4b2-restored.log | 0 |
| 4b restored test | `ctest -R PortMappingCodecTest --output-on-failure` | test-4b2-restored.log | 0 |
| CCN split build | `cmake --build build --target PortMappingCodecTest -j4` | build-ccn.log | 0 |
| CCN split test | `ctest -R PortMappingCodecTest --output-on-failure` | test-ccn.log | 0 |
| 4b final reversed build | `cmake --build build --target PortMappingCodecTest -j4` after `git apply -R .../fix-all.patch` | build-4b3-reversed.log | 0 |
| 4b final reversed test | `ctest -R PortMappingCodecTest --output-on-failure` | test-4b3-reversed.log | 8 |
| 4b final restored build | `cmake --build build --target PortMappingCodecTest -j4` after `git apply .../fix-all.patch` | build-4b3-restored.log | 0 |
| 4b final restored test | `ctest -R PortMappingCodecTest --output-on-failure` | test-4b3-restored.log | 0 |
| zene rebuild | `cmake --build build --target zene -j4` | build-zene-ccn.log | 0 |
| feature_check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | feature-check-ccn.log | 0 (all PASS) |

The first `feature_check.py` run exited 1 on file-length alone
(`PortMappingCodecTest.cpp` at 514); the two new slot bodies were moved into the
registered companion header `PortMappingGrantTest.h`, after which the gate
passed with no new item. RED/GREEN/4b were re-proven after that move
(build-5-split.log, test-5-split.log, build-4b2-*.log, test-4b2-*.log).

## Self-check

- RED without the fix: `test-red.log`, `test-4b2-reversed.log` and
  `test-4b3-reversed.log`, EXIT=8, with
  `pcpShortErrorDecode() 'refused.valid' returned FALSE` and the fallback test's
  request-count mismatch. Final proof reverses the whole product diff against
  the base (`fix-all.patch`), not just the last commit.
- GREEN with the fix: `test-green2.log`, `test-5-split.log`,
  `test-4b2-restored.log`, `test-ccn.log` and `test-4b3-restored.log`,
  EXIT=0, 1/1 ctest (PortMappingCodecTest) passed.
- Deterministic: the seam is the pure codec functions plus the fake UDP gateway
  on 127.0.0.1 already used by this suite; every input is a fixed byte string
  (`hex(...)`, `be32(...)`) and the fallback check counts requests, with no
  sleeps, injected timestamps or retries on wall-clock time.
- Complexity: an intermediate `decodePcpReply` reached CCN 11 and the submit
  check failed on it; the MAP-field/nonce tail was extracted into
  `decodePcpMapFields` (`src/core/PortMappingCodec.cpp:129`), after which
  `feature_check.py` passes with no new complexity item (feature-check-ccn.log).
- Sibling checked: NAT-PMP `decodePmpPayload` is the same pattern and is fixed
  in the same commit; UPnP SOAP error handling is unrelated (HTTP body, not a
  fixed-size header).
- No collateral: full 60-byte PCP successes and 12/16-byte NAT-PMP successes
  decode exactly as before (all pre-existing PortMappingCodecTest slots pass);
  short successes remain rejected; nonce check still guards every full reply.
- Realtime/undo/commands: not applicable — pure parser change, no new control
  command, no audio-thread code touched.
- Registration: no new product file; `PortMappingGrantTest.h` is already
  registered; `feature_check.py` PASS on all eight gates (feature-check-ccn.log).
- ALREADY-FIXED/FALSE-POSITIVE: not applicable (verdict is FIXED); the evidence
  above is the pre-fix code at `src/core/PortMappingCodec.cpp:243` and the
  fallback at `src/core/PortMappingPmp.cpp:220`.

## Other findings

None.
