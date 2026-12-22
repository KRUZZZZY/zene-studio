FIXED

# Cluster new-p9-413 - the Windows interface scan walked a buffer no call filled

## Verdict

**REAL, and FIXED on this branch.** Ableton Link's Windows interface scan, vendored at
`src/3rdparty/ableton-link`, frees the buffer it allocated only for `ERROR_BUFFER_OVERFLOW`.
After any other error (`ERROR_NO_DATA`, `ERROR_NOT_ENOUGH_MEMORY`, `ERROR_INVALID_PARAMETER`)
the pointer stayed non-null, and `withIfAddrs()` gated only on "non-null", so the scanner
walked the uninitialised buffer as an adapter list. The port is dormant in every Zene build -
`ableton/platforms/Config.hpp:61` selects it only under `LINK_PLATFORM_WINDOWS` - and the fix
is verified on this host against a scripted stand-in for the IP Helper API, not on Windows.

The finding's line numbers were historical and its file name was `.h`; the code is
`ScanIpIfAddrs.hpp` and the defect is the constructor at lines 46-77 (pre-fix).

## Evidence (pre-fix, `git show HEAD:<file>`)

| Claim | Location (pre-fix) |
| --- | --- |
| Only `ERROR_SUCCESS` ends the loop, and only `ERROR_BUFFER_OVERFLOW` frees the buffer | `ScanIpIfAddrs.hpp:65-75` |
| Every other return falls out of the loop with `adapter_addrs` still set | `ScanIpIfAddrs.hpp:54,70-75` |
| `withIfAddrs()` treats "non-null" as "the API filled it" | `ScanIpIfAddrs.hpp:89-93` |
| `adapter_addrs` had no initializer, and each retry overwrote the previous buffer without freeing it (a leak on every non-overflow failure) | `ScanIpIfAddrs.hpp:54,96` |
| `assert(adapter_addrs)` is the only guard on `malloc`, and `NDEBUG` removes it (this build is `RelWithDebInfo`) | `ScanIpIfAddrs.hpp:55` |

The intended contract is the port's own sibling: `ableton/platforms/posix/ScanIpIfAddrs.hpp:45-47,68`
initialises `interfaces` to `NULL` and sets it to `NULL` when `getifaddrs` fails, so only a
successful result is ever walked. The Windows port deviated from it.

## Fix (`git diff -- src/3rdparty/ableton-link/`)

- `ScanIpIfAddrs.hpp:69-80`: after `ERROR_SUCCESS` the only other statement is `free()` plus
  `adapter_addrs = NULL`, for **every** failure. The retry loop and the size the call asked
  for are unchanged, so a hard error still costs the same three attempts it always did and a
  transient one can still recover on the next attempt.
- `ScanIpIfAddrs.hpp:56-59`: a failed `malloc` returns before the buffer is handed to the API
  (the `assert` is gone under `NDEBUG`, and this keeps the "only a filled buffer is scanned"
  invariant true in a release build).
- `ScanIpIfAddrs.hpp:101-103`: the member starts `NULL` (declared at 103), so the destructor and `withIfAddrs()`
  cannot read an uninitialised member in any path.
- `src/3rdparty/ableton-link/README.lmms`: "Local modifications: three" -> "four", with the
  Windows entry and the regression test named. `MANIFEST.tsv` still records the upstream blob,
  as it does for the three earlier local modifications (the file now intentionally differs
  from its pin, like they do).

No second validity flag: the pointer being null **is** "the API returned no list", so
`withIfAddrs()`'s existing `if (adapter_addrs)` cannot disagree with a flag.

## Test matrix

| Path | Test case | Pre-fix | Post-fix |
| --- | --- | --- | --- |
| Normal | `successScansTheList` (flags and 15000-byte start asserted) | pass | pass |
| Reconfiguration (buffer too small) | `overflowGrowsTheBufferAndScansTheNewOne` (48000 honoured) | pass | pass |
| Exhaustion (three overflows) | `overflowExhaustionScansNothing` | pass | pass |
| Failure (`ERROR_NO_DATA`) | `hardErrorScansNothing` | **FAIL** | pass |
| Failure after a retry | `hardErrorAfterOverflowScansNothing` | **FAIL** | pass |
| Failure, then a good answer | `aRetryAfterAHardErrorStillFindsAdapters` | pass | pass |
| The seam, success | `withIfAddrsIsCalledOnTheListTheApiReturned` | pass | pass |
| The seam, failure | `withIfAddrsIsNotCalledOnAHardError` | **FAIL** | pass |

Deterministic by construction: the stand-in (`tests/src/core/win32-iphlpapi-host/`) records
each `GetAdaptersAddresses` call and answers with whatever the test scripted. No clock, no
sleep, no thread. A failed call's buffer is uninitialised on Windows, so the scripted failures
fill it with a complete list (10.9.9.9) first: walking it is then observable as that address
instead of a segfault, which is the same walk that crashes on a real host.

Audio thread: nothing here runs on it. The one caller is
`platforms/asio/Context.hpp:231` (`scanNetworkInterfaces()`), reached by Link's
`InterfaceScanner` timer on the asio io_context thread. No saved data, no control command, no
undo step, no limit added.

Supported-platform requirement: the stand-in's `iphlpapi.h`/`winsock2.h` must never shadow the
real SDK, so the target is registered only on a non-Windows host
(`tests/CMakeLists.txt:1863-1872` and `8849-8856`, both inside `IF(NOT WIN32)`). A Windows
build compiles the port against the SDK exactly as before.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-413.r1/logs`. All commands run
in the worktree unless noted.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target cmake_check_build_system` | 0 | `build-1-configure.log` (regenerated the build files; the new target did not exist) |
| 2 | `cmake --build build --target AbletonLinkWindowsInterfaceScanTest -j4` | 2 | `build-2-test-red.log` - my first test revision: lambdas mixing `long` and `ULONG` returns; fixed in the test |
| 3 | same, after the test fix | 0 | `build-3-test-red.log` |
| 4 | `cd build/tests && ctest -R AbletonLinkWindowsInterfaceScanTest --output-on-failure` (**RED**, unfixed header) | 8 | `test-1-red.log`: `hardErrorScansNothing` FALSE at line 222, `hardErrorAfterOverflowScansNothing` FALSE at line 243, `withIfAddrsIsNotCalledOnAHardError` actual 1 expected 0 at line 302; 7 passed, 3 failed |
| 5 | `cmake --build build --target AbletonLinkWindowsInterfaceScanTest -j4` (fix applied) | 0 | `build-4-test-green.log` |
| 6 | `ctest -R AbletonLinkWindowsInterfaceScanTest --output-on-failure` | 8 | `test-2-green.log`: my own call-count expectation was wrong (3 attempts, not 2 - the retry is unchanged by the fix). Corrected in the test to 3 attempts plus two buffer-size assertions; no product change |
| 7 | build + `ctest -R AbletonLinkWindowsInterfaceScanTest` after that test correction | 0 / 0 | `build-5-test-green.log`, `test-3-green.log` |
| 8 | `cmake --build build --target <the six other AbletonLink tests> -j4`; `ctest -R AbletonLink --output-on-failure` (family) | 0 / 8 | `build-6-family.log`, `test-4-family.log`: `AbletonLinkAllocatorTest`, `AbletonLinkInteropTest`, `AbletonLinkEsp32RunnerTest`, `AbletonLinkWorkDispatcherTest`, `AbletonLinkContextStopTest`, this test pass (6 of 7); `AbletonLinkSessionTest` SEGFAULT - see "Other findings" |
| 9 | 4b, revert: `git diff -- src/3rdparty/.../ScanIpIfAddrs.hpp src/3rdparty/ableton-link/README.lmms > logs/fix.patch` | 0 | `fix.patch`, 81 lines |
| 10 | 4b: `git apply -R /home/.../logs/fix.patch` | 0 | header back to pre-fix |
| 11 | 4b: rebuild + `ctest -R AbletonLinkWindowsInterfaceScanTest --output-on-failure` (**RED**) | 0 / 8 | `build-7-4b-reverted.log`, `test-5-4b-reverted.log`: the same 3 failures |
| 12 | 4b: `ctest -R AbletonLinkSessionTest` with the fix reverted | 8 | `test-6-4b-session-reverted.log`: SEGFAULT without my change - the family failure is not mine |
| 13 | 4b: `git apply /home/.../logs/fix.patch` | 0 | `git diff --stat` shows the header and README again |
| 14 | 4b: rebuild + `ctest -R AbletonLinkWindowsInterfaceScanTest --output-on-failure` (**GREEN**) | 0 / 0 | `build-8-4b-reapplied.log`, `test-7-4b-reapplied.log` |
| 15 | `cmake --build build --target zene -j4` | 0 | `build-9-zene.log` |
| 16 | `ctest -R AbletonLinkWindowsInterfaceScanTest -V` | 0 | `test-8-green-verbose.log`: `Totals: 10 passed, 0 failed` |
| 17 | `FEATURE_CHECK_LOG_DIR=logs/feature-check python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py $PWD` | 0 | `feature-check-1.log`: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length "no new item in your files"; `RESULT: PASS` |

The RED exit codes in steps 4 and 11 are both `8` with the same three failing cases, and the
GREEN exit codes in steps 7, 14 and 16 are `0`.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Step 10-11: `git apply -R logs/fix.patch` (EXIT 0), rebuild (EXIT 0), ctest EXIT **8** with
   `hardErrorScansNothing`, `hardErrorAfterOverflowScansNothing` and
   `withIfAddrsIsNotCalledOnAHardError` failing (`test-5-4b-reverted.log`). Step 13-14:
   `git apply logs/fix.patch` (EXIT 0), rebuild (EXIT 0), ctest EXIT **0**
   (`test-7-4b-reapplied.log`). Step 4 is the same RED before the fix existed in the tree.
2. **Deterministic.** The seam is the stand-in's `zene_win32_host::responder()`, a scripted
   function the test sets per case; `zene_win32_host::calls()` records every call for the
   attempt-count assertions. No wall clock, no sleep, no thread, no network.
3. **Cause, and every caller and sibling.** The cause is the failure path of the one
   constructor; fixed there. Callers: `platforms/asio/Context.hpp:231`
   (`scanNetworkInterfaces()` -> `mScanIpIfAddrs()`), whose only consumer is Link's
   `discovery/InterfaceScanner`. Siblings: the POSIX port already nulls its list on failure
   (`posix/ScanIpIfAddrs.hpp:45-47,68`) and needed no change; the ESP32 port uses a different
   API and has no buffer; the copy under `plugins/CarlaBase/carla/` is a git submodule
   (`git ls-files --stage` -> mode `160000`), not this repository's code, so it is untouched.
   Nothing outside `LINK_PLATFORM_WINDOWS` compiles the changed header, which is why only the
   test target rebuilt after the edit (`build-5-test-green.log`).
4. **No collateral damage.** No saved data, project format, control command, undo step or
   limit is touched. The normal, reconfiguration, exhaustion and recovery paths keep their
   behaviour: those four cases pass both before and after the fix (steps 4 and 14), which is
   what shows the change is confined to the failure path. `zene` still builds (step 15).
5. **ALREADY-FIXED / FALSE-POSITIVE:** not applicable - the verdict is REAL. The pre-fix code
   is in the table above (`ScanIpIfAddrs.hpp:65-75` plus the non-null gate at 89-93).

## Other findings

- `AbletonLinkSessionTest` **SEGFAULTs on this host**, in `twoParticipantsFormOneSession`:
  the case SKIPs because no multicast datagram arrives on 224.76.78.75:20808
  (`AbletonLinkSessionTest.cpp:215`), and the crash is `lmms::AbletonLinkSession::numPeers()`
  reading through a null pointer (`test-4-family.log`). It reproduces with this fix reverted
  (`test-6-4b-session-reverted.log`), so it is not caused by this change; it is a real defect
  in the skip path of a test that needs multicast, and out of scope here.
- `detail::GetIfAddrs::adapter` (`ScanIpIfAddrs.hpp:104`) is an unused, uninitialised member.
  Pre-existing and harmless; left alone to keep the diff to the defect.
- The identical Windows defect exists in the Ableton Link copy inside the CarlaBase submodule
  (`plugins/CarlaBase/carla/source/modules/hylia/link/ableton/platforms/windows/ScanIpIfAddrs.hpp:53-72`).
  A submodule is updated by its own pin, not from here.
