FIXED

# Cluster new-p18-77 — Linux gateway discovery can select a down route

## Decision: REAL

`src/core/PortMappingCodec.cpp` parsed `/proc/net/route` rows in the anonymous
`defaultRouteOf()` helper and accepted a row when it had `RTF_GATEWAY` (0x2) but
never asked for `RTF_UP` (0x1). On this branch before the fix, line 133 read:

```cpp
if (!flagsOk || !gatewayOk || (flags & RtfGateway) == 0 || raw == 0) { return false; }
```

The only caller, `gatewayFromProcRoute()` (`src/core/PortMappingCodec.cpp:280`),
keeps the row with the lowest metric:

```cpp
if (!defaultRouteOf(line.simplified().split(' '), &gateway, &metric)) { continue; }
if (best.isNull() || metric < bestMetric) { best = QHostAddress(gateway); bestMetric = metric; }
```

So a default route on a link that is down (flags `0002`: gateway set, up clear)
won on metric over a usable `0003` default route, and
`PortMapping::discoverGateway()` (`src/core/PortMapping.cpp:71`) returned that
unusable address. Its caller hands that address to the NAT-PMP/PCP requests, so
the requests went to a gateway the kernel would not route to. The documented
contract of the function was "the default gateway ... (lowest metric)"
(`include/PortMappingCodec.h:86`), which only makes sense for a route that is up;
the fix states that in the contract too.

There is no other interpretation of the flags in the file, so this is the cause,
not a symptom.

## Fix

`src/core/PortMappingCodec.cpp`:

- `:45` new `constexpr int RtfUp = 0x1;` beside `RtfGateway`.
- `:136` the acceptance test now requires both flags:

```cpp
// A route on an interface that is down keeps RTF_GATEWAY but loses RTF_UP: it cannot carry the
// requests, so it must not win on metric over a default route that is up.
if (!flagsOk || !gatewayOk || (flags & (RtfUp | RtfGateway)) != (RtfUp | RtfGateway) || raw == 0) { return false; }
```

The existing filters are untouched: the destination must be `00000000`, the
gateway must parse and be non-zero, and the lowest accepted metric still wins.

`include/PortMappingCodec.h:86` — the contract comment now says "the
lowest-metric default route that is up"; the declaration and definition changed
together and every target that includes the header was rebuilt (`lmmsobjs`,
`zene`, and the four tests that include it).

### Callers and siblings checked

- `defaultRouteOf()` has one caller: `gatewayFromProcRoute()`
  (`src/core/PortMappingCodec.cpp:280`). There is no second /proc/net/route
  parser in the tree (`grep '/proc/net/route'` -> only `PortMapping.cpp:68`,
  `PortMappingOrchestratorTest.cpp:83` and this codec).
- `gatewayFromProcRoute()` has one product caller:
  `PortMapping::discoverGateway()` (`src/core/PortMapping.cpp:71`). A null
  result is already a supported answer there: `:72` falls through to the LAN
  `.1` guess at `:75`-`:80`, still reported as guessed, and UPnP is tried
  "whatever it finds" (comment at `:74`). So "no default route is up" now
  yields the documented guess instead of a dead gateway; no caller behaviour
  outside the bug changes.
- The other three users are tests (`PortMappingCodecTest.cpp:495`,
  `PortMappingOrchestratorTest.cpp:84`, and the new test) and stay consistent.

## Regression test

`tests/src/core/PortMappingOrchestratorTest.cpp:93`
`void aDownDefaultRouteIsNotADiscoveredGateway()`

It injects the table text (no sockets, no timers, no clock):

```
Iface   Destination  Gateway   Flags RefCnt Use Metric ...
eth0    00000000     0100000A  0002  0      0   100     gateway set, up clear: the lowest metric
wlp2s0  00000000     0101A8C0  0003  0      0   600     gateway and up: the usable route
```

and asserts that discovery returns `192.168.1.1`, then that a table whose only
default route is down returns null (so `discoverGateway()` falls back to its
guess). Before the fix the first assertion returned `10.0.0.1`.

The test lives in `PortMappingOrchestratorTest.cpp` rather than
`PortMappingCodecTest.cpp` because the codec test file is at 499 of the 500-code-line
gate limit: adding the test there made the `file-length` gate fail
(`NEW: new file over 500 lines: tests/src/core/PortMappingCodecTest.cpp (507)`,
`logs/gates-1.log`, EXIT=1). The orchestrator test file already calls
`gatewayFromProcRoute()` on `/proc/net/route` (`:84`), so the table contract
has a home there and the gate passes with room to spare.

### Test matrix

| path | case | covered by |
|---|---|---|
| normal | lowest-metric default route that is up wins | `gatewayFromRecordedRouteTable` (still passes), new test |
| failure | gateway flag without up flag is rejected | new test, first assertion |
| exhaustion | no default route up at all -> null -> documented LAN guess | new test, second assertion; `theDefaultGatewayIsTheRouteTablesOrAGuessReportedAsOne` |
| reconfiguration | the table is re-read on every `discoverGateway()` call, nothing cached; a second parse in the same process is the new test and the existing one | both tests in one process |
| audio thread | not on the audio path: `discoverGateway()` runs from `PortMapping::start()` on the host/UI side; the change adds no allocation, lock, wait or log | code read of `PortMapping.cpp:64-80` |
| platforms | the parser is compiled on every platform; only the `/proc` read is `#ifdef Q_OS_LINUX` (`PortMapping.cpp:67`). The test uses `QByteArray`, `QCOMPARE`, `QHostAddress` only — Qt 5.15 / Qt 6 / MSVC clean | code read; `qtdocs` not needed |

No skip was added (`QSKIP`, `QEXPECT_FAIL` and friends are untouched); the new
slot runs on this Linux box because it only parses text.

## Commands and exit codes (from `~/.config/kads/zene/state/runs/new-p18-77.r1/logs`)

Step 4 — RED with the test in the codec file (later moved, see above):

```
cmake --build build --target PortMappingCodecTest -j4 > logs/build-1.log 2>&1        EXIT=0
cd build/tests && ctest -R PortMappingCodecTest --output-on-failure \
  > logs/test-1-red.log 2>&1                                                          EXIT=8
  FAIL! PortMappingCodecTest::... Actual (gatewayFromProcRoute(table)): "10.0.0.1"
```

Step 4 — GREEN after the fix:

```
cmake --build build --target zene PortMappingCodecTest PortMappingOrchestratorTest \
  UpnpMapperFakeRouterTest CollabPolicyTest -j4 > logs/build-2.log 2>&1               EXIT=0
cd build/tests && ctest -R PortMapping --output-on-failure > logs/test-2-green.log 2>&1  EXIT=0
cd build/tests && ctest -R 'CollabPolicyTest|UpnpMapperFakeRouterTest' \
  --output-on-failure > logs/test-3-header-family.log 2>&1                            EXIT=0
```

Step 4b — prove the test catches the bug (product files only in the patch):

```
git diff -- src/core/PortMappingCodec.cpp include/PortMappingCodec.h \
  > logs/fix.patch                                                                    EXIT=0
git apply -R logs/fix.patch                                                           EXIT=0
cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest \
  UpnpMapperFakeRouterTest CollabPolicyTest -j4 > logs/build-5-reverted.log 2>&1      EXIT=0
cd build/tests && ctest -R PortMappingOrchestratorTest --output-on-failure \
  > logs/test-6-red-orchestrator.log 2>&1                                             EXIT=8
  FAIL!  : PortMappingOrchestratorTest::aDownDefaultRouteIsNotADiscoveredGateway()
   Actual   (gatewayFromProcRoute(table))                : "10.0.0.1"
   Expected (QHostAddress(QStringLiteral("192.168.1.1"))): "192.168.1.1"
   Loc: [../../tests/src/core/PortMappingOrchestratorTest.cpp(98)]
git apply logs/fix.patch                                                              EXIT=0
cmake --build build --target zene PortMappingOrchestratorTest PortMappingCodecTest \
  UpnpMapperFakeRouterTest CollabPolicyTest -j4 > logs/build-6-restored.log 2>&1      EXIT=0
cd build/tests && ctest -R 'PortMapping|UpnpMapperFakeRouterTest|CollabPolicyTest' \
  --output-on-failure > logs/test-7-green-restored.log 2>&1                           EXIT=0
  1/4 CollabPolicyTest Passed
  2/4 PortMappingCodecTest Passed
  3/4 PortMappingOrchestratorTest Passed
  4/4 UpnpMapperFakeRouterTest Passed
```

(The same reverse/restore cycle was run once before the test moved, with the
test still in `PortMappingCodecTest.cpp`: `logs/build-3-reverted.log` EXIT=0,
`logs/test-4-red-reverted.log` EXIT=8, `logs/build-4-restored.log` EXIT=0,
`logs/test-5-green-restored.log` EXIT=0. The final red/green evidence is the
orchestrator pair above.)

Step 5 — gates:

```
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1   EXIT=0
feature-check kads-new-p18-77 (base 005dcb217, 3 changed files)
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

Registration: no new product file. Both changed product files are already listed
in `tests/fork-sources.txt` (`include/PortMappingCodec.h:1358`,
`src/core/PortMappingCodec.cpp:2220`) and so is the test file
(`tests/src/core/PortMappingOrchestratorTest.cpp:3000`), so no list change was
needed; the fork-sources gate confirms it.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** `git apply -R logs/fix.patch` EXIT=0, rebuild EXIT=0,
  `ctest -R PortMappingOrchestratorTest` EXIT=8 with `Actual "10.0.0.1"` vs
  `Expected "192.168.1.1"`. `git apply logs/fix.patch` EXIT=0, rebuild EXIT=0,
  `ctest -R 'PortMapping|UpnpMapperFakeRouterTest|CollabPolicyTest'` EXIT=0
  (4/4 passed).
- **The test is deterministic: no wall-clock timing, sleeps or races.** The
  whole test is a literal `/proc/net/route` text passed to
  `gatewayFromProcRoute()`; no socket, timer, thread or `QTest::qWait`, so there
  is nothing to inject. The seam is the text parameter, which the function
  exists to parse.
- **The fix is at the cause and complete; every caller and sibling checked.**
  `defaultRouteOf` (`src/core/PortMappingCodec.cpp:127`) is the only place the
  flags are interpreted; its only caller is `gatewayFromProcRoute()` (`:280`);
  its only product caller is `PortMapping::discoverGateway()`
  (`src/core/PortMapping.cpp:71`), whose null fallback (`:75`-`:80`) is the
  documented guess and was left as it is. `include/PortMappingCodec.h:86` states
  the new contract, and the header change was followed by rebuilding `zene` and
  all four including tests. Grep for `/proc/net/route` found no second parser.
- **No collateral damage.** No save format, project file, command or control
  surface is touched: the change only rejects route rows the kernel marks as not
  up, which cannot carry a request. Rows that legitimately pass still do —
  `0003` (up+gateway) keeps working, covered by
  `gatewayFromRecordedRouteTable` in the same run, and `0001` (up, no gateway)
  is still rejected as an interface route exactly as before. The check is not a
  numeric limit, so no other caller can "exceed" it.
- **Verdict REAL / ALREADY-FIXED / FALSE-POSITIVE evidence.** REAL: the guard at
  `src/core/PortMappingCodec.cpp:133` (before the fix) tested only `RtfGateway`,
  and `gatewayFromProcRoute()` (`:280`) ordered the surviving rows by metric
  alone, so the `0002` row won. The regression run above shows the same table
  returning the down route's `10.0.0.1` without the fix.

## Other findings

- A default route can also be marked `RTF_REJECT`/`RTF_BLACKHOLE` while carrying
  a gateway. Filtering those is a different behaviour change and is not part of
  this finding; left as it was.
- The `file-length` gate is one line from red on
  `tests/src/core/PortMappingCodecTest.cpp` (499 of 500 code lines), which is why
  this regression test went into the sibling file. Anyone adding a test there
  next will hit the limit.
