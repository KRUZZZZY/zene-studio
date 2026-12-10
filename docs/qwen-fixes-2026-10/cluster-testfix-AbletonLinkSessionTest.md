FIXED

# Cluster testfix-AbletonLinkSessionTest — "base-green: test AbletonLinkSessionTest fails on the fix base 050/m0-train-57: SEGFAULT"

## Verdict

REAL. This is a test-fix cluster: the defect is in `tests/src/core/AbletonLinkSessionTest.cpp`
itself. Its shared join helper called `QSKIP` on the test's behalf. `QSKIP` ends in a plain
`return` from the function it is written in, so the helper returned while the *test* kept
running with two participants that had never been created, and the next line dereferenced one.
Qt documents that macro for a test function only, so the helper's use of it was outside its
contract.

## Round 3: the forced environments (this round's send-back)

Round 2 was sent back as *test-proves-nothing*: the regression only reached the crashing path on
a host whose live multicast probe fails, so on a host where the probe delivers the fixed and the
unfixed test both pass. That is now removed by forcing the probe verdict in a private network,
per the diagnostic checkpoint:

- `tests/link-session-multicast-environments.sh` runs `AbletonLinkSessionTest` inside an
  unprivileged network namespace (`unshare -rn`) in three modes:
  - **absent** — only loopback, which is not multicast-capable, so `IP_ADD_MEMBERSHIP` fails and
    the probe never runs (`attempted=0`, "No such device"): the skip path, the path that crashed;
  - **probe-not-delivered** — an addressed veth pair, `ip route add 224.0.0.0/4 dev v0`, and a
    netfilter OUTPUT drop of 224.76.78.75:20808, so the probe runs and nothing arrives
    (`attempted=1, elapsed_ms=-1, bound_ms=250`): the reported shape;
  - **present** — the same veth pair without the drop, so the probe delivers and the two Link
    participants really join: every slot runs.
- `absent` and `present` are registered as CTest entries
  `AbletonLinkSessionTestMulticastAbsent` / `…Present` in the `LMMS_HAVE_ABLETON_LINK` block after
  the ControlLinkSync precedent (`tests/CMakeLists.txt:8865-8893`), `RUN_SERIAL TRUE`, `TIMEOUT
  300`, `SKIP_RETURN_CODE 77`, each taking `$<TARGET_FILE:AbletonLinkSessionTest>`. On Linux a host
  that cannot enter a namespace FAILS the entry; 77 is only for non-Linux (no namespaces there).
- `tests/CMakeLists.txt` is an inherited file, so the change is entered in
  `tests/upstream-modifications.txt` in the same commit.
- `tests/src/core/AbletonLinkSessionTest.cpp` is **untouched** this round, as the checkpoint asks.

## Evidence (file:line)

| What | Where |
| --- | --- |
| The skip inside the helper, on the fix base `005dcb2171` | `tests/src/core/AbletonLinkSessionTest.cpp:215` (`private: void joinBoth()`, 213-227) |
| The test continues after the helper returns | `:124` `joinBoth();` then `:127` `QVERIFY(m_a->numPeers() >= 1);` — `m_a` is still null |
| Qt's contract for the macro: "This macro can only be used in a test function or _data function that is invoked by the test framework." | Qt 6.12 QTest docs, `qtest.html#QSKIP` |
| Why a helper cannot skip for its caller | `/usr/include/qt6/QtTest/qtestcase.h:45` — `QTEST_SKIP_ACTION` is `do { QTest::Internal::maybeThrowOnSkip(); return; } while (false)`; `:291-295` — `QSKIP_INTERNAL` is `qSkip(...)` + `QTEST_SKIP_ACTION`; `:474` — `void qSkip(const char*, const char*, int)` |
| The fixed file | `skipWhenMulticastCannotRun()` `:228-233`, `joinBoth()` `:237-250` with the base `QVERIFY2` at `:246-249`, the five guards at `:127`, `:139`, `:155`, `:172`, `:193` |
| The forced environment | `tests/link-session-multicast-environments.sh` — `loopback_up`/`veth_up`/`drop_group` build the network, `check_absent`/`check_probe_not_delivered`/`check_present` state each mode's expected output |
| The registered entries | `tests/CMakeLists.txt:8879-8893` |
| The crash, forced this session | `test-2-red-absent-direct.log`: `SKIP : ...twoParticipantsFormOneSession()` with `attempted=0`, then `Received signal 11 (SIGSEGV) … accessing address 0x0000000000000000`, frame `#5 … lmms::AbletonLinkSession::numPeers() const`, `mov (%rdi),%rax`; the binary exits 139 and the script exits 1 |

## The fix (unchanged by this round)

1. `skipWhenMulticastCannotRun()` (`tests/src/core/AbletonLinkSessionTest.cpp:228-233`) returns
   false when the probe delivered, and otherwise records the skip with `QTest::qSkip(...)` — the
   function `QSKIP` expands to — and returns true. Each of the five discovery tests starts with
   `if (skipWhenMulticastCannotRun()) { return; }`, so the `return` happens in the test body.
2. `joinBoth()` keeps the base's body and assertion verbatim (`:237-250`); the earlier
   `QVERIFY2`-removal send-back is resolved and stays resolved.
3. `initTestCase` reads `probe->reason()` **before** `probe->stop()` (`:105-107`): `stop()`
   replaces the reason with its own idle text (`src/core/LinkUdpTransport.cpp:161`), and the skip
   must name the measurement the file header promises.

No product file, header, command, undo step or audio-path function is touched.

## Test matrix (procedure step 3)

| Path | Case | Result |
| --- | --- | --- |
| normal | probe delivered: `joinBoth()` creates and enables A/B, waits for a peer, all five slots run their assertions | **exercised**: `mode-present-1.log` and `AbletonLinkSessionTestMulticastPresent` — `Totals: 8 passed, 0 failed, 0 skipped` |
| failure | probe ran, nothing delivered: every discovery slot records the skip and returns before touching `m_a`/`m_b` | **exercised**: `mode-probe-not-delivered-1.log` — `attempted=1, elapsed_ms=-1, bound_ms=250`, `3 passed, 0 failed, 5 skipped` |
| failure | no multicast-capable interface: the probe never runs | **exercised**: `mode-absent-1.log` — `attempted=0`, "No such device", `3 passed, 0 failed, 5 skipped` |
| failure | probe delivered but Link does not join: `QVERIFY2` at `:246` fails | asserted by the base assertion; not driven by any mode (a delivered probe with no peer needs a second, broken peer) |
| exhaustion | none: no allocation, pool or limit in the changed code | n/a |
| reconfiguration | `m_multicastReason` is set once in `initTestCase` and only read afterwards; `cleanupTestCase` resets the null pointers | unchanged |
| audio thread | no product or render code touched; `audioPeriodDoesNotAllocate` and its probe are byte-identical; the `present` mode exercises it (`allocations=0`) | exercised |
| platform | the seam is Linux-only; elsewhere the script reports 77 and ctest says "Skipped", never "Passed". On Linux a namespace that cannot be entered fails the entry. `QTest::qSkip` is the function `QSKIP` has always expanded to, and `QVERIFY2` is untouched | POSIX verified here (Qt 6.12) |

## Commands and exit codes (this session, copied from the run's log folder)

| Command | EXIT | Log |
| --- | --- | --- |
| `bash tests/link-session-multicast-environments.sh absent build/tests/AbletonLinkSessionTest` | 0 | `mode-absent-1.log`, `mode-absent-1.exit` |
| `… probe-not-delivered …` | 0 | `mode-probe-not-delivered-1.log`, `mode-probe-not-delivered-1.exit` |
| `… present …` | 0 | `mode-present-1.log`, `mode-present-1.exit` — `Totals: 8 passed, 0 failed, 0 skipped` |
| `cmake --build build --target AbletonLinkSessionTest -j4` (reconfigure: entries registered) | 0 | `build-1.log`, `build-1.exit`; `ctest -N` lists #997/#998 (`ctest-list-1.log`) |
| `ctest -R AbletonLinkSessionTestMulticast --output-on-failure` (fix applied) | 0 | `test-1-green.log`, `test-1-green.exit` — 2/2 pass |
| `git checkout 005dcb2171 -- tests/src/core/AbletonLinkSessionTest.cpp` | 0 | `red-exits.txt` (`CHECKOUT_BASE_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix reverted) | 0 | `build-2-red.log` (`BUILD_RED_EXIT=0`) |
| `bash tests/link-session-multicast-environments.sh absent …` (fix reverted) | **1** | `test-2-red-absent-direct.log` (`ABSENT_RED_EXIT=1`) — test exit 139, SIGSEGV in `numPeers()` at 0x0 |
| `ctest -R AbletonLinkSessionTestMulticastAbsent --output-on-failure` (fix reverted) | **8** | `test-3-red-absent-ctest.log` (`CTEST_ABSENT_RED_EXIT=8`) — `997 … (Failed)` |
| `git checkout HEAD -- tests/src/core/AbletonLinkSessionTest.cpp` | 0 | `green-exits.txt` (`CHECKOUT_RESTORE_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix restored) | 0 | `build-3-green.log` (`BUILD_GREEN_EXIT=0`) |
| `bash tests/link-session-multicast-environments.sh absent …` (fix restored) | 0 | `test-4-green-absent-direct.log` (`ABSENT_GREEN_EXIT=0`) — `absent: PASS`, five skips |
| `ctest -R AbletonLinkSessionTestMulticast --output-on-failure` (fix restored) | 0 | `test-5-green-ctest.log` (`CTEST_GREEN_EXIT=0`) — 2/2 pass |
| `ctest -R AbletonLink --output-on-failure` (family, 6 old + 2 new) | 0 | `test-6-family.log` (`CTEST_FAMILY_EXIT=0`) — `100% tests passed out of 8` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log`, `feature-check-1.exit` — all 8 gates PASS, `RESULT: PASS` |

The RED and GREEN runs use the same command and the same environment; only the test file's
revision differs, so the outcome no longer depends on what the host's live network delivers.

## Self-check

- **The regression test fails with the change reverted and passes with it.** Reverted:
  `AbletonLinkSessionTestMulticastAbsent` fails, ctest exit 8, and the direct run shows SIGSEGV
  at address 0x0 in `lmms::AbletonLinkSession::numPeers()` after the `attempted=0` skip
  (`test-2-red-absent-direct.log`, `test-3-red-absent-ctest.log`). Restored: the same entry
  passes, ctest exit 0 (`test-5-green-ctest.log`). The same command, both ways.
- **Deterministic: no wall-clock timing, sleeps or races.** The seam is the network namespace, the
  injected value is the probe verdict, and both outcomes are forced: `absent` (no multicast
  interface) and `present` (addressed veth pair carrying the group) reproduce the skip path and
  the join path with no dependence on the host's network. The script starts no timer and retries
  nothing; the only 250 ms in either log is the product's own probe bound, which is what
  `elapsed_ms=-1` records.
- **Fix at the cause and complete: every caller and sibling checked.** All five callers of
  `joinBoth()` (`:127`, `:139`, `:155`, `:172`, `:193`) ask `skipWhenMulticastCannotRun()` first;
  that helper is the only place that skips. The sibling
  `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the same `QSKIP`-in-a-helper pattern; it
  is a different test with a different accounting defect (it does not crash), so it is reported,
  not changed here.
- **No collateral damage.** The test's assertions are the base's, so the earlier assertion
  send-back stays resolved; the new harness only chooses the network the existing binary runs in,
  and the eight-entry family run (`test-6-family.log`) is green. `tests/CMakeLists.txt` gains two
  `add_test` entries and their properties; nothing else in it changes.
- **ALREADY-FIXED / FALSE-POSITIVE items.** None: the verdict is FIXED, with the crash reproduced
  this session on the reverted tree inside the forced environment.

## Other findings (not fixed here)

1. `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the identical `QSKIP`-in-a-helper
   pattern and it *silently hides failures*: run directly (`test-7-interop-direct.log`: exit 0,
   five `FAIL!` lines) it ends `Totals: 2 passed, 0 failed, 7 skipped`, because the next slot's
   skip resets QtTest's per-test state. A separate cluster-sized defect; the same namespace
   harness would give it a deterministic home.
2. `LinkUdpTransport::stop()` (`src/core/LinkUdpTransport.cpp:161`) overwrites `m_reason` with the
   idle "not started (link.set_enabled starts it)" text, discarding a failed `start()`'s
   diagnosis; this test reads the reason before `stop()`, the product behaviour is unchanged.
