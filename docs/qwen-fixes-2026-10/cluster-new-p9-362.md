FIXED

# Cluster new-p9-362: a WAN service with no control URL was accepted

## Verdict: REAL

An IGD description whose WAN connection service has no `<controlURL>` element was accepted, and its
control URL became the description URL itself — so the mapper posted its SOAP requests to `rootDesc.xml`.

The path, at the base commit `8e48d6bd35`:

- `src/core/PortMappingCodec.cpp:162-172` — `finishService()` accepted any service whose type is
  `WANIPConnection`/`WANPPPConnection` and copied `currentControl` into `scan.bestControl`, empty or not.
- `src/core/PortMappingCodec.cpp:312-316` — `parseIgdDescription()` then did
  `base.resolved(QUrl(scan.bestControl))`. With an empty relative URL `QUrl::resolved()` returns the base,
  which is `location` — the description URL. `isRouterHttpUrl()` therefore printed true (same scheme, same
  host as the description) and the service was returned as valid with `controlUrl == location`.
- `include/PortMappingCodec.h:98` — `IgdService::isValid()` only demands `controlUrl.isValid()`, and the
  description URL is a valid URL.
- `src/core/PortMappingUpnp.cpp:177-179` — `m_service = parseIgdDescription(body, location);` accepts it and
  goes on to `addMapping()`; `src/core/PortMappingUpnp.cpp:184` — `QNetworkRequest request(m_service.controlUrl)`
  puts `AddPortMapping` on the description endpoint.

Reproduced before any change: the first regression draft (a codec-level case in `PortMappingCodecTest.cpp`)
failed with `accepted control URL "http://192.168.1.1:5000/rootDesc.xml"` (`logs/test-1.log`, EXIT=8). With
the final regression the fake router records the wire effect directly: without the fix
`AddPortMapping` arrives as `POST /rootDesc.xml HTTP/1.1` (`logs/test-12.log`).

## The fix

`src/core/PortMappingCodec.cpp`: a service without a `controlURL` is not a candidate, and the resolution
site refuses to resolve an empty relative URL at all.

- `src/core/PortMappingCodec.cpp:165-167` — `finishService()` returns early when `scan.currentControl.isEmpty()`
  (the reader trims, so a whitespace-only element is empty too). The existing preference order
  (WANIPConnection first, otherwise the first usable service) is unchanged, so a device whose WANIPConnection
  is unaddressable still offers its WANPPPConnection.
- `src/core/PortMappingCodec.cpp:315` — `parseIgdDescription()` also refuses when `scan.bestControl` is empty,
  so no code path can resolve an empty relative URL into the description.

No header, no caller and no other format changed: `IgdService`, `isRouterHttpUrl()` and the SSDP/SOAP shapes
are untouched. `UpnpMapper` is the only caller of `parseIgdDescription()`.

## Regression tests

`tests/src/core/UpnpMapperFakeRouterTest.cpp` (same ctest family, same feature area) with the fixture bodies in
`tests/src/core/UpnpMapperFakeRouterTestParts1.h`:

| Test | What it pins |
| --- | --- |
| `aWanServiceWithoutControlUrlIsRefusedAndNeverTalkedTo()` (`Parts1.h:130-140`) | A description whose only WAN service has no `<controlURL>` (constant `GatewayWithoutControlUrl`, `UpnpMapperFakeRouterTest.cpp:72-81`, served under `Mode::NoControlUrl`, `:103`, `:273`) is refused with "not an internet gateway"; the description is fetched once and **no** POST is ever sent. |
| `aServiceWithoutControlUrlDoesNotShadowTheOtherWanService()` (`Parts1.h:141-147`) | With an unaddressable WANIPConnection first and a usable WANPPPConnection second (`GatewayWithIpAndPppConnection`, `:82-91`, `Mode::IpWithoutControlUrl`, `:104`, `:274`) the mapping succeeds and `AddPortMapping` goes to `POST /ctl/PPPConn HTTP/1.1`. |

Both are deterministic: no sleeps, no wall-clock assertions. The fake router answers the SSDP unicast search
and the HTTP requests it receives, and the assertions run after `UpnpMapper::finished`, so every request that
was made is already recorded. The existing `map()` helper's `QSignalSpy::wait(10000)` is the file's event-loop
seam, used by every other case in the fixture.

### Test matrix

| Path | Covered |
| --- | --- |
| Normal | `PortMappingCodecTest::ssdpAndDescription()` (recorded IGD with `<controlURL>`) and `UpnpMapperFakeRouterTest::aMappingIsMadeRenewedAndRemoved()` still pass (`logs/test-13.log`). |
| Failure | New test 1: missing, empty and blank `<controlURL>` is refused before any SOAP is sent. |
| Sibling / reconfiguration | New test 2: skipping the unaddressable preferred service selects the other WAN service instead of the description URL. |
| Exhaustion | Not applicable: `parseIgdDescription()` is a pure scan of the body it is given. The change adds no loop, retry, budget or pool, and it cannot reject a device that has a usable service. |
| Audio thread | Not on it. The codec runs on the main thread from `UpnpMapper`'s `QNetworkReply::finished`; no render, process or mixer code is touched, and the change adds no lock, log or allocation to any audio path. |
| Platforms | Only `QString`/`QUrl`/`QXmlStreamReader` API already used by the file (Qt 5 and Qt 6); no Qt-6-only call was added. |

## Verification

`LOGS` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-362.r1/logs`. Every command ran from the
worktree root unless it says `build/tests`. `EXIT` is the unpiped shell exit code, recorded in the log's last line.

| Phase | Command | EXIT |
| --- | --- | ---: |
| Baseline build | `cmake --build build --target PortMappingCodecTest -j4 > $LOGS/build-1.log 2>&1; echo EXIT=$? >> $LOGS/build-1.log` | 0 |
| Baseline test | `cd build/tests && ctest -R '^PortMappingCodecTest$' --output-on-failure > $LOGS/test-0.log 2>&1` | 0 |
| First draft RED (withdrawn, see below) | `cmake --build build --target PortMappingCodecTest -j4 > $LOGS/build-2.log` then `ctest -R '^PortMappingCodecTest$' > $LOGS/test-1.log` | 8 |
| Gate after the first draft | `python3 .../feature_check.py <worktree> > $LOGS/gate-1.log` | 1 |
| Build, fix + mapper regression | `cmake --build build --target zene UpnpMapperFakeRouterTest -j4 > $LOGS/build-6.log` | 0 |
| Test with fix | `cd build/tests && ctest -R '^UpnpMapperFakeRouterTest$' > $LOGS/test-5.log` | 0 |
| Save and reverse the product fix | `git diff -- src/core/PortMappingCodec.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch` | 0 |
| Build with the fix reversed | `cmake --build build --target zene UpnpMapperFakeRouterTest -j4 > $LOGS/build-7.log` | 0 |
| **RED, fix reversed** | `cd build/tests && ctest -R '^UpnpMapperFakeRouterTest$' --output-on-failure > $LOGS/test-6.log` | **8** |
| Re-apply the fix | `git apply $LOGS/fix.patch` | 0 |
| Rebuild | `cmake --build build --target zene UpnpMapperFakeRouterTest PortMappingCodecTest PortMappingOrchestratorTest -j4 > $LOGS/build-8.log` | 0 |
| **GREEN, fix applied** | `cd build/tests && ctest -R 'PortMapping\|UpnpMapper' --output-on-failure > $LOGS/test-7.log` | **0** |
| Single case, direct | `cd build/tests && ./UpnpMapperFakeRouterTest aWanServiceWithoutControlUrlIsRefusedAndNeverTalkedTo > $LOGS/test-8.log` | 0 |
| Gate with the first regression | `python3 .../feature_check.py <worktree> > $LOGS/gate-2.log` | 0 |
| Second regression added, fix reversed | `git apply -R $LOGS/fix.patch`; `cmake --build build --target zene UpnpMapperFakeRouterTest -j4 > $LOGS/build-9.log` | 0, 0 |
| RED, both new cases, direct | `cd build/tests && ./UpnpMapperFakeRouterTest aWanServiceWithoutControlUrlIsRefusedAndNeverTalkedTo aServiceWithoutControlUrlDoesNotShadowTheOtherWanService > $LOGS/test-9.log` | **2** |
| Re-apply and rebuild | `git apply $LOGS/fix.patch`; `cmake --build build --target zene UpnpMapperFakeRouterTest PortMappingCodecTest PortMappingOrchestratorTest -j4 > $LOGS/build-10.log` | 0, 0 |
| GREEN, both new cases, direct | `cd build/tests && ./UpnpMapperFakeRouterTest <both cases> > $LOGS/test-10.log` | 0 |
| GREEN, family | `cd build/tests && ctest -R 'PortMapping\|UpnpMapper' > $LOGS/test-11.log` | 0 |
| **RED, final tests, ctest** | `git diff -- src/core/PortMappingCodec.cpp > $LOGS/fix.patch && git apply -R $LOGS/fix.patch`; `cmake --build build --target zene UpnpMapperFakeRouterTest -j4 > $LOGS/build-11.log`; `cd build/tests && ctest -R '^UpnpMapperFakeRouterTest$' --output-on-failure > $LOGS/test-12.log` | 0, 0, **8** |
| **GREEN, final tests, ctest** | `git apply $LOGS/fix.patch`; `cmake --build build --target zene UpnpMapperFakeRouterTest PortMappingCodecTest PortMappingOrchestratorTest -j4 > $LOGS/build-12.log`; `cd build/tests && ctest -R 'PortMapping\|UpnpMapper' --output-on-failure > $LOGS/test-13.log` | 0, 0, **0** |
| Final gate | `python3 .../feature_check.py <worktree> > $LOGS/gate-3.log` | 0 |

The RED output names the mechanism, not just a boolean (`logs/test-12.log`):

```
FAIL!  : UpnpMapperFakeRouterTest::aWanServiceWithoutControlUrlIsRefusedAndNeverTalkedTo() '!result.ok' returned FALSE. ()
   Loc: [../../tests/src/core/UpnpMapperFakeRouterTestParts1.h(136)]
FAIL!  : UpnpMapperFakeRouterTest::aServiceWithoutControlUrlDoesNotShadowTheOtherWanService() Compared values are not the same
   Actual   (m_router.last("AddPortMapping").requestLine): "POST /rootDesc.xml HTTP/1.1"
   Expected (QByteArray("POST /ctl/PPPConn HTTP/1.1"))   : "POST /ctl/PPPConn HTTP/1.1"
```

The GREEN run is `logs/test-13.log`: `PortMappingCodecTest`, `PortMappingOrchestratorTest` and
`UpnpMapperFakeRouterTest` all pass, 100% of 3 registered entries.

## Why the regression is not in PortMappingCodecTest.cpp

That file is at 499 of the 500-line code ratchet (`tests/file-length-gate.sh`, code lines, not physical lines).
The first draft added the two codec-level cases there: 521 code lines, and the gate said
`FAIL  file-length  NEW: new file over 500 lines: tests/src/core/PortMappingCodecTest.cpp (521)` with
`RESULT: FAIL`, `EXIT=1` (`logs/gate-1.log`). Splitting the definitions into a companion header (the
`ExportWavDitherInterleavedTest.h` precedent) still costs a declaration and an include in the `.cpp`, i.e. 501.
So the draft was withdrawn and the regression moved to `UpnpMapperFakeRouterTest.cpp` (base 298 code lines,
now 321) and `UpnpMapperFakeRouterTestParts1.h` (base 216, now 232) — the same ctest family and the same
feature, where it can assert the wire effect as well. `PortMappingCodecTest.cpp` is back to its committed
state (499 code lines, `git status` clean for it). The ratchet, its limit and its baseline were not touched.

## Registration

No product file was added and no inherited (upstream) file was changed, so `tests/fork-sources.txt` and
`tests/upstream-modifications.txt` stay as they are; the `fork-sources` and `all-sources-reproduce` gates pass
(`logs/gate-3.log`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  RED: `logs/test-12.log`, `ctest -R '^UpnpMapperFakeRouterTest$'` → EXIT=8 (both new cases fail, the second
  printing `POST /rootDesc.xml HTTP/1.1`). GREEN: `logs/test-13.log`, `ctest -R 'PortMapping|UpnpMapper'`
  → EXIT=0 (3/3 entries). The same pair was produced directly on the cases: `logs/test-9.log` EXIT=2 and
  `logs/test-10.log` EXIT=0. The product patch is `logs/fix.patch` (23 lines), applied/reverted with
  `git apply`/`git apply -R`, both EXIT=0.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No sleeps and no interval assertions
  are used. The seam is the file's existing fake router: the mapper's search endpoint is pointed at a
  `QUdpSocket` on 127.0.0.1 (`UpnpMapper::setSearchEndpoint`) and the description/SOAP replies come from a
  `QTcpServer` the test drives; the assertions run after the `UpnpMapper::finished` signal, so every request
  the mapper made is already recorded. The second case compares the recorded request line, not a duration.
- **The fix is at the cause and complete: every caller and sibling checked.** `parseIgdDescription()` has one
  caller (`src/core/PortMappingUpnp.cpp:177`, verified by search). The struct `IgdService` has one producer
  (this function) and is also built by hand in tests (`PortMappingCodecTest.cpp:555-558`,
  `UpnpMapperFakeRouterTest.cpp` never); `isValid()` is unchanged. All other services in a description
  (Layer3Forwarding, event/SCPD URLs) are untouched, and the selection order between WANIPConnection and
  WANPPPConnection is unchanged for addressable services — the new case 2 covers that sibling path.
- **No collateral damage.** Nothing persisted changes: no save format, setting or stored mapping is touched,
  and the fix only narrows which descriptions are accepted. Descriptions that do carry a `controlURL`
  (including relative ones, and ones already refused by `isRouterHttpUrl`) behave exactly as before — the
  existing `ssdpAndDescription()`, `aRedirectedDescriptionIsRefusedNotFollowed()` and the whole
  `PortMapping*` family pass unchanged. The 500-line ratchet was respected rather than re-anchored, and no
  limit or check was tightened elsewhere: `IgdService::isValid()` was deliberately left alone so callers that
  construct the struct directly are not rejected.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is FIXED, with the code path above.

## Other findings

- `tests/src/core/PortMappingCodecTest.cpp` sits one line under the 500-code-line ratchet, so no test can be
  added to it without a split; a note for whoever owns that file.
- `IgdService::isValid()` accepts any valid URL, including one that points at a non-service path. After this
  fix the parser cannot produce that from a description, so tightening it would only affect hand-built
  structs. Left unchanged on purpose.
