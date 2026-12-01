FIXED

# Cluster testfix-AbletonLinkSessionTest — "base-green: test AbletonLinkSessionTest fails on the fix base 050/m0-train-57: SEGFAULT"

## Verdict

REAL. This is a test-fix cluster: the defect is in `tests/src/core/AbletonLinkSessionTest.cpp`
itself. Its shared join helper called `QSKIP` on the test's behalf. `QSKIP` ends in a plain
`return` from the function it is written in, so the helper returned while the *test* kept
running with two participants that had never been created, and the next line dereferenced one.
Qt documents that macro for a test function only, so the helper's use of it was outside its
contract.

## Evidence (file:line)

| What | Where |
| --- | --- |
| The skip inside the helper, on the fix base `005dcb2171` | `tests/src/core/AbletonLinkSessionTest.cpp:215` (`private: void joinBoth()`, 213-227) |
| The test continues after the helper returns | `:124` `joinBoth();` then `:127` `QVERIFY(m_a->numPeers() >= 1);` — `m_a` is still null |
| Qt's contract for the macro: "This macro can only be used in a test function or _data function that is invoked by the test framework." | Qt 6.12 QTest docs, `qtest.html#QSKIP` (read with `qt_documentation_read`, this session) |
| Why a helper cannot skip for its caller | `/usr/include/qt6/QtTest/qtestcase.h:45` — `QTEST_SKIP_ACTION` is `do { QTest::Internal::maybeThrowOnSkip(); return; } while (false)`; `:291-295` — `QSKIP_INTERNAL` is `qSkip(...)` + `QTEST_SKIP_ACTION`; `:474` — `void qSkip(const char*, const char*, int)` |
| The crash, reproduced this session | `test-9-red.log`: `SKIP : ...twoParticipantsFormOneSession()`, then `Received signal 11 (SIGSEGV), code SEGV_MAPERR ... accessing address 0x0000000000000000` with frame `_ZNK4lmms18AbletonLinkSession8numPeersEv: mov (%rdi),%rax`; ctest exit 8 |
| The host property the skip names, measured independently of the product | `mcprobe2.c` / `mcprobe2-runs.log`: a second socket bound to 20808 and joined to 224.76.78.75 read **no** datagram at all in 250 ms, 3 runs of 3 (`own_payload_delivered=0 datagrams=0`). The skip is an honest measurement, not a way to go green. |

## The fix (one file, `tests/src/core/AbletonLinkSessionTest.cpp`)

1. `joinBoth()` (`:223-244`) now returns `bool`. When this host measured that discovery cannot
   run here it calls `QTest::qSkip(...)` — the function `QSKIP` expands to — and returns `false`;
   each of the five discovery tests starts with `if (!joinBoth()) { return; }`
   (`:127`, `:138`, `:153`, `:169`, `:189`), so the `return` happens in the test body, where it
   ends the test. There is still exactly **one** skip, with the same condition and the same
   message; the diff adds no `QSKIP`.
2. The discovery wait is now `QTest::qVerify(...)` (`:237-243`), so a failed join also ends the
   test instead of letting it run on into `numPeers()` with no peers (the same null-dereference
   shape, one step later).
3. `initTestCase` reads `probe->reason()` **before** `probe->stop()` (`:105-107`): `stop()`
   replaces the reason with its own idle text (`src/core/LinkUdpTransport.cpp:161`), and the
   skip must name the measurement the file header promises.

No product file, header, command, undo step or audio-path function is touched.

## Test matrix (procedure step 3)

| Path | Case | Result |
| --- | --- | --- |
| normal | probe delivered: `joinBoth()` creates and enables A/B, waits for a peer, all five slots run their assertions | code path unchanged by this fix; not reachable on this host (measured, `mcprobe2-runs.log`) |
| failure | probe not delivered: every discovery slot records the skip and returns before touching `m_a`/`m_b` | observed: `test-8-rework-direct.log`, `test-10-green.log`, no SEGV |
| failure | probe delivered but Link does not join: `qVerify` fails once and the test stops | not reachable here; the branch is the one assertion quoted on `:237-243` |
| exhaustion | none: no allocation, pool or limit in the changed code | n/a |
| reconfiguration | `m_multicastReason` is set once in `initTestCase` and only read afterwards; `cleanupTestCase` resets the null pointers | unchanged |
| audio thread | no product or render code touched; `audioPeriodDoesNotAllocate` and its probe are byte-identical | unchanged |
| platform | `QTest::qVerify` is already called by two tests in this tree (`tests/src/core/RoutingGraphScheduleTest.cpp:477`, `tests/src/plugins/ClapEffectIntegrationTest.cpp:877`), and `qSkip`/`qVerify` are QTest's public API on both Qt 5 and Qt 6; Windows' stub transport reports `attempted=false`, which takes the same skip path | POSIX verified here |

## Commands and exit codes (this session, copied from the run's log folder)

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix applied) | 0 | `build-6-rework.log`, `build-6-rework.exit` |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix applied) | 0 | `test-7-rework.log`, `test-7-rework.exit` |
| `./AbletonLinkSessionTest` (detail) | 0 | `test-8-rework-direct.log` — `Totals: 3 passed, 0 failed, 5 skipped` |
| `git diff 005dcb2171 -- tests/src/core/AbletonLinkSessionTest.cpp > logs/fix.patch` | 0 | `reverse-exits-2.txt` (`GIT_DIFF_EXIT=0`), 108-line patch |
| `git apply -R logs/fix.patch` | 0 | `reverse-exits-2.txt` (`GIT_APPLY_R_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix reverted) | 0 | `build-7-red.log` (`BUILD_RED_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix reverted) | **8** | `test-9-red.log`, `test-9-red.exit` (`CTEST_RED_EXIT=8`) — SIGSEGV, `numPeers()`, address 0x0 |
| `git apply logs/fix.patch` | 0 | `reapply-exits-2.txt` (`GIT_APPLY_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix restored) | 0 | `build-8-green.log` (`BUILD_GREEN_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix restored) | 0 | `test-10-green.log`, `test-10-green.exit` (`CTEST_GREEN_EXIT=0`) |
| `ctest -R AbletonLink --output-on-failure` (family, 6 tests) | 0 | `test-11-family.log`, `test-11-family.exit` — `100% tests passed out of 6` |
| `g++ -O2 -o logs/mcprobe2 logs/mcprobe2.c` | 0 | `mcprobe2-exits.txt` (`MC2_CC_EXIT=0`) |
| `logs/mcprobe2` (3 runs) | 1, 1, 1 | `mcprobe2-runs.log`, `mcprobe2-exits.txt` — own payload never delivered to the second socket |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before the commit) | 0 | `feature-check-2.log`, `feature-check-2.exit` — all 8 gates PASS, `RESULT: PASS` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (on the committed tree) | 0 | `feature-check-3.log`, `feature-check-3.exit` — all 8 gates PASS, `RESULT: PASS`, 2 changed files |

The RED/GREEN proof for this cluster reverts the whole test-file change, not just the last
commit's part, because the fix lives in that file: the patch is taken against the fix base
`005dcb2171`, so `git apply -R` restores the crashing test and `git apply` restores the fixed one.
Both binaries were rebuilt between the runs (exit 0 each time).

## Self-check

- **The regression test fails with the change reverted and passes with it.** `CTEST_RED_EXIT=8`
  (SIGSEGV in `lmms::AbletonLinkSession::numPeers()`, address 0x0, `test-9-red.log`) and
  `CTEST_GREEN_EXIT=0` (`test-10-green.log`), on rebuilt binaries. The crashing slot is
  `AbletonLinkSessionTest::twoParticipantsFormOneSession`, the one the finding reports.
- **Deterministic: no wall-clock timing, sleeps or races added.** The fix adds no timing at all:
  the skip decision is the single `LoopbackProbe` measurement taken once in `initTestCase` and
  carried in `m_multicastReason` (the injected value); on a host that fails it, `joinBoth()`
  returns before any `waitFor()`/`qWait()` runs and the test ends. The RED run crashed every time
  the base binary ran because that path has no timing in it either.
- **Fix at the cause and complete: every caller and sibling checked.** All five callers of
  `joinBoth()` (`:127`, `:138`, `:153`, `:169`, `:189`) take its `bool`; it is its only mention
  besides its definition. The sibling `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the
  same `QSKIP`-in-a-helper pattern; it is a different test with a different accounting defect (it
  does not crash — see Other findings), so it is reported, not changed here.
- **No collateral damage.** Only `tests/src/core/AbletonLinkSessionTest.cpp` changed: no save or
  load path, no data format, no command, no undo step, no render code. Every existing assertion is
  byte-identical; the only behavioural difference is that a skip or a failed join now ends the
  test instead of letting it run on, and no test that legitimately continues is affected (the
  six-test family run, `test-11-family.log`, is green).
- **ALREADY-FIXED / FALSE-POSITIVE items.** None: the verdict is FIXED, with the crash reproduced
  this session on the reverted tree (`test-9-red.log`) and gone after restoring the fix.

## Other findings (not fixed here)

1. `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the identical `QSKIP`-in-a-helper
   pattern and it *silently hides failures*: run directly (`test-12-interop-direct.log`) it prints
   five `FAIL!` lines but ends `Totals: 2 passed, 0 failed, 7 skipped` with exit 0, because the
   next slot's skip resets QtTest's per-test state. A separate cluster-sized defect.
2. `LinkUdpTransport::stop()` (`src/core/LinkUdpTransport.cpp:161`) overwrites `m_reason` with the
   idle "not started (link.set_enabled starts it)" text, discarding a failed `start()`'s
   diagnosis; this test now reads the reason before `stop()`, the product behaviour is unchanged.
3. `LinkUdpTransport::joinGroup()` (`src/core/LinkUdpTransport.cpp:211-215`) joins on
   `INADDR_ANY` and does not consult `AbletonLinkSession::setLoopbackOnly()`
   (`include/AbletonLinkSession.h:83-88`), so the probe measures the default configuration only.
   Whether the loopback-only seam would make this host deliver is **unverified** here.
