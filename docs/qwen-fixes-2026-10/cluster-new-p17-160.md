FIXED

# Cluster new-p17-160 - the Windows interface scan reported adapters that are down

## Verdict

**REAL, and FIXED on this branch.** Ableton Link's Windows interface scan, vendored at
`src/3rdparty/ableton-link`, added every IPv4 address `GetAdaptersAddresses()` reported,
without looking at the adapter's operational status. An adapter that is not up keeps the
addresses configured for it (a cable unplugged, a NIC disabled, a VPN that is down), and
Link discovery then tried to send its multicast probe to that stale address. The port's own
sibling implements the check the Windows port was missing, and Zene's Link seam depends on
it: `ableton/platforms/posix/ScanIpIfAddrs.hpp:93` and `:114` add an address only when
`ifa_flags & IFF_RUNNING`, and `src/core/AbletonLinkSession.cpp:52-65` confines Link to
loopback by *clearing* `IFF_RUNNING` on the other interfaces, so the flag is the contract
this scan is built on. The Windows port, dormant in every Zene build off Windows
(`ableton/platforms/Config.hpp:26,46` selects it only under `LINK_PLATFORM_WINDOWS`), had no
equivalent test.

The finding's path ended in `.h` and its line was historical; the file is
`ScanIpIfAddrs.hpp` and the unguarded loop is `operator()` at `ScanIpIfAddrs.hpp:113-146`
(pre-fix), inside the lambda at `:119-146`.

## Evidence (pre-fix, `git show HEAD:src/3rdparty/ableton-link/link/include/ableton/platforms/windows/ScanIpIfAddrs.hpp`)

| Claim | Location (pre-fix) |
| --- | --- |
| The scan is documented as covering the active interfaces | `ScanIpIfAddrs.hpp:111-112` ("Scan active network interfaces") |
| The IPv4 pass adds every `AF_INET` unicast address with no status test | `ScanIpIfAddrs.hpp:126-144` |
| `GetAdaptersAddresses()` is called with `AF_UNSPEC` and no flag that filters by status (`GAA_FLAG_SKIP_ANYCAST`, `..._MULTICAST`, `..._DNS_SERVER`, `..._FRIENDLY_NAME` only), so down adapters are in the list | `ScanIpIfAddrs.hpp:61-67` |
| The intended contract, the port's sibling: an address is added only when the interface is running | `ableton/platforms/posix/ScanIpIfAddrs.hpp:93` (IPv4), `:114` (IPv6) |
| A Zene caller relies on exactly that gate | `src/core/AbletonLinkSession.cpp:63` clears `IFF_RUNNING` to hide an interface |
| Nothing between the scan and Link's discovery re-checks the adapter | `ableton/platforms/asio/Context.hpp:231` (`scanNetworkInterfaces()` is `return mScanIpIfAddrs();`) |

## Fix

`src/3rdparty/ableton-link/link/include/ableton/platforms/windows/ScanIpIfAddrs.hpp:126-135`
- the IPv4 pass skips an adapter whose `OperStatus` is not `IfOperStatusUp`, before it looks
  at the adapter's unicast addresses. `IfOperStatusUp` is the Windows counterpart of
  `IFF_RUNNING`; `OperStatus` is always filled by `GetAdaptersAddresses()` (it is part of the
  adapter record, not gated by a `GAA_*` flag), so no extra call or allocation is added.

`ScanIpIfAddrs.hpp:166-168` - the IPv6 pass deliberately has no second test: a name only
enters `IpInterfaceNames` from the filtered pass above, so an adapter that is not operational
cannot contribute an IPv6 address either (and the IPv6 pass already requires that name). The
comment records the invariant instead of adding a line that no test could distinguish.

`src/3rdparty/ableton-link/README.lmms:94-102` - a second bullet for the same vendored file
(so "Local modifications: four" stays true), naming the regression cases.
`tests/upstream-modifications.txt:2108` - the existing declaration of that file gains the
reason for this change (the file was already declared, and the list still ends with a
newline; the line count is unchanged).

## Test matrix

Reused seam: `AbletonLinkWindowsInterfaceScanTest` compiles the port's own source text against
the scripted IP Helper stand-in in `tests/src/core/win32-iphlpapi-host/` (the same harness the
`new-p9-413` fix left behind), so the dormant port is exercised on this host.

| Path | Case | Pre-fix | Post-fix |
| --- | --- | --- | --- |
| Normal | `successScansTheList` (two addresses, flags, 15000-byte start) | pass | pass |
| Normal, new | `onlyTheOperationalAdaptersAddressesAreReported` (down + up, in order) | **FAIL** | pass |
| Bug, single adapter | `anAdapterThatIsDownIsSkipped` (the first record itself is down) | **FAIL** | pass |
| Bug, every non-up state | `everyNonOperationalStateIsSkipped` (down, testing, unknown, dormant, not-present, lower-layer-down) | **FAIL** (6 rows) | pass |
| Reconfiguration (buffer too small) | `overflowGrowsTheBufferAndScansTheNewOne` | pass | pass |
| Exhaustion (three overflows) | `overflowExhaustionScansNothing` | pass | pass |
| Failure (`ERROR_NO_DATA`, and after a retry) | `hardErrorScansNothing`, `hardErrorAfterOverflowScansNothing`, `aRetryAfterAHardErrorStillFindsAdapters` | pass | pass |
| Walk order | `aNonOperationalAdapterDoesNotHideTheAdaptersAfterIt` (down adapter between two up ones; a `break` would fail this) | **FAIL** | pass |
| Seam header | `withIfAddrsIsCalledOnTheListTheApiReturned`, `withIfAddrsIsNotCalledOnAHardError` | pass | pass |
| Audio thread | not applicable: the scan runs on Link's discovery/asio worker (`platforms/asio/Context.hpp:231`), never on the audio period path; the change adds one comparison and no allocation, lock, wait or log | - | - |
| Supported platforms | the Windows port is compiled by no target off Windows (`platforms/Config.hpp:26,46`); the discipline is the port's own source text compiled here against the stand-in, with the SDK's `IF_OPER_STATUS`/`IfOperStatusUp` values (`ifdef.h`, pulled in by `iptypes.h` through `<iphlpapi.h>`); the real Windows toolchain is not on this host | - | - |

Test file: `tests/src/core/AbletonLinkWindowsInterfaceScanTest.cpp` (4 new cases / 9 new
assertions rows). Stand-in: `tests/src/core/win32-iphlpapi-host/iphlpapi.h` gains
`IF_OPER_STATUS`, `IfOperStatusUp` and the `OperStatus` field, and the list builder now lays
out several adapters with their own status and addresses. No test was skipped or weakened;
the 6 pre-existing cases pass unchanged.

## Commands and exit codes (all logs under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-160.r1/logs/`)

| # | Command | Log | Exit |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target AbletonLinkWindowsInterfaceScanTest -j4` (baseline) | `build-1-baseline.log` | `BUILD_EXIT=0` |
| 2 | `ctest -R AbletonLinkWindowsInterfaceScanTest --output-on-failure` (baseline, from `build/tests`) | `test-1-baseline.log` | `EXIT=0` (1/1 passed) |
| 3 | build, then `ctest -R ...` - **RED**, tests added, product unchanged | `build-2-red.log`, `test-2-red.log` | `BUILD_EXIT=0`, `TEST_EXIT=8` (`Totals: 10 passed, 9 failed`) |
| 4 | build, then `ctest -R ...` - **GREEN**, fix in place | `build-3-green.log`, `test-3-green.log` | `BUILD_EXIT=0`, `TEST_EXIT=0` (1/1 passed) |
| 5 | `cd build/tests && ./AbletonLinkWindowsInterfaceScanTest` (per-case evidence) | `test-3b-green-direct.log` | `DIRECT_EXIT=0` (`Totals: 19 passed, 0 failed, 0 skipped`) |
| 6 | `git diff -- src/3rdparty/.../ScanIpIfAddrs.hpp > logs/fix.patch` (step 4b) | `fix.patch` | `DIFF_EXIT=0` |
| 7 | `git apply -R logs/fix.patch` (step 4b) | - | `REVERSE_APPLY_EXIT=0` |
| 8 | build + `./AbletonLinkWindowsInterfaceScanTest` + `ctest -R ...` with the fix reverted | `build-4-reverted.log`, `test-4-reverted.log`, `test-4b-reverted-ctest.log` | `BUILD_EXIT=0`, `BINARY_EXIT=9` (`Totals: 10 passed, 9 failed`), `TEST_EXIT=8` |
| 9 | `git apply logs/fix.patch` (step 4b) | - | `REAPPLY_EXIT=0` |
| 10 | build + `./AbletonLinkWindowsInterfaceScanTest` with the fix restored | `build-5-restored.log`, `test-5-restored.log` | `BUILD_EXIT=0`, `BINARY_EXIT=0` (`Totals: 19 passed, 0 failed`) |
| 11 | `ctest -R AbletonLink` (family; the sibling binaries had not been built yet, so 6 were "Not Run") | `test-5b-restored-ctest.log` | `TEST_EXIT=8` (not a test result - see 13) |
| 12 | `cmake --build build --target ... AbletonLinkPhaseLockTest -j4` - my typo, that target does not exist (`LinkPhaseLockTest` does) | `build-6-family.log` | `BUILD_EXIT=2`, no product file involved |
| 13 | build the 6 Link family targets, then `ctest -R AbletonLink` | `build-7-family.log`, `test-7-family.log` | `BUILD_EXIT=0`, `TEST_EXIT=8` - 6 of 7 pass; `AbletonLinkSessionTest` SEGFAULTs after its multicast `QSKIP` (pre-existing on this host, see Other findings) |
| 14 | `ctest -R "AbletonLinkAllocatorTest\|AbletonLinkInteropTest\|AbletonLinkEsp32RunnerTest\|AbletonLinkWorkDispatcherTest\|AbletonLinkContextStopTest\|AbletonLinkWindowsInterfaceScanTest"` (family without the broken test) | `test-8-family-without-session.log` | `TEST_EXIT=0` (6/6 passed) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gate-1-feature-check.log` | `GATE_EXIT=0`, `RESULT: PASS` |

## Self-check

**? The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Step 4b above was run literally. With only the product header reverted (`git apply -R`,
`REVERSE_APPLY_EXIT=0`) and the test tree untouched, the rebuilt target reports
`Totals: 10 passed, 9 failed` (`BINARY_EXIT=9`, `ctest` `TEST_EXIT=8`, log
`test-4b-reverted-ctest.log`). The names of the 9 failures are exactly the new cases:
`anAdapterThatIsDownIsSkipped`, `onlyTheOperationalAdaptersAddressesAreReported`,
`aNonOperationalAdapterDoesNotHideTheAdaptersAfterIt` and the six
`everyNonOperationalStateIsSkipped(...)` rows. With the patch re-applied (`REAPPLY_EXIT=0`)
the same binary reports `Totals: 19 passed, 0 failed` (`BINARY_EXIT=0`).

**? The test is deterministic: no wall-clock timing, sleeps or races.**
The test injects the API answer: `zene_win32_host::responder()` is a scripted
`std::function` that writes a fixed adapter list into the caller's buffer and returns a fixed
`ERROR_*` code; `zene_win32_host::calls()` records every call, so the assertions are on
injected values and call counts, not on time. There is no clock, no sleep, no thread and no
randomness: `init()`/`cleanup()` reset the two statics, and the whole binary finishes in
about 1 ms.

**? The fix is at the cause and complete.**
The cause is the missing status test at the point where an address is admitted, so the test
went there, before the unicast loop, and covers the first record of the list as well as later
ones. Callers and siblings checked: the only consumer of the scan is
`platforms/asio/Context.hpp:231` -> Link's `discovery::IpInterfaceScanner`, which does not
re-check status, so the gate belongs in the scan; the IPv4 gate also covers the IPv6 pass
because that pass keys on a name only the IPv4 pass inserts (now at
`ScanIpIfAddrs.hpp:166-168`); the posix port already filters (`:93`, `:114`) and is
unchanged; the ESP32 port has its own scanner and is untouched; Zene's Link seam
(`src/core/AbletonLinkSession.cpp:52-65`, `#ifndef _WIN32`) already expresses the same
contract. The registration journal (`README.lmms`) and the declaration
(`tests/upstream-modifications.txt`) are updated in the same commit.

**? No collateral damage.**
No saved data or project file is involved (the change has no serialization, no command, no
setting). Off Windows the changed header is compiled by no product target
(`platforms/Config.hpp:26,46`; only the test includes it, confirmed by `multi_grep` for the
header path), so every other target's behaviour is byte-identical. On Windows the only
behaviour change is that a non-operational adapter contributes no address; an operational
adapter goes through the same path as before, which the unchanged
`successScansTheList`/`overflowGrowsTheBufferAndScansTheNewOne` cases assert. The check
cannot reject a legitimate caller: it does not filter addresses, only adapters whose status
says they are not carrying traffic. No control command was added, so the
`ControlCommandsSnapshot` canary is untouched, and nothing new runs on the audio thread.

**? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code or contract.**
Not applicable - the verdict is FIXED; the pre-fix text has no status test
(`ScanIpIfAddrs.hpp:126-144` at HEAD) while its sibling and its own comment both say the
scan covers active interfaces.

## Other findings

* `AbletonLinkSessionTest` SEGFAULTs on this host (`test-7-family.log`): its multicast case
  `twoParticipantsFormOneSession` hits `QSKIP` (no datagram on 224.76.78.75:20808) and then
  calls `lmms::AbletonLinkSession::numPeers()` through a null member. It is pre-existing and
  outside this change: the test's own dependency file
  (`build/tests/CMakeFiles/AbletonLinkSessionTest.dir/compiler_depend.make`) contains no
  path to the header I changed, and earlier clusters saw the same crash
  (`docs/qwen-fixes-2026-10/cluster-new-p10-26.md:180-189`). Not fixed here.
* `plugins/CarlaBase/carla/source/modules/hylia/link/ableton/platforms/windows/ScanIpIfAddrs.hpp`
  is a second, older copy of this scanner with the same missing status test. It belongs to
  Carla's Makefile tree, is referenced by no Zene CMakeLists (a search for `hylia` matches
  only Carla's own `Makefile`/`Makefile.deps.mk`) and is left alone.
* The Windows port keeps the loopback/Link-phase behaviour of `ableton/platforms/Config.hpp`
  as upstream has it; the loopback seam Zene adds is `#ifndef _WIN32` only
  (`src/core/AbletonLinkSession.cpp:52`), so `ZENE_LINK_LOOPBACK_ONLY` does nothing on
  Windows. Out of scope for this bug.
