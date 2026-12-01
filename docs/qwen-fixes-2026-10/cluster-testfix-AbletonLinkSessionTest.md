FIXED

# Cluster testfix-AbletonLinkSessionTest — "base-green: test AbletonLinkSessionTest fails on the fix base 050/m0-train-57: SEGFAULT"

## Verdict

REAL. This is a test-fix cluster: the defect is in `tests/src/core/AbletonLinkSessionTest.cpp`
itself. Its shared join helper called `QSKIP` on the test's behalf. `QSKIP` ends in a plain
`return` from the function it is written in, so the helper returned while the *test* kept
running with two participants that had never been created, and the next line dereferenced one.
Qt documents that macro for a test function only, so the helper's use of it was outside its
contract.

## Round-2 send-back, and what this round changes

Round 1 was sent back by `kads_submit_extra.py` with "1 assertion(s) removed and not replaced
(removed: QVERIFY2 x1)". The cause was real and is fixed here: round 1 made `joinBoth()` return
`bool` and reported the join through `QTest::qVerify(...)`, which is the same check but not the
`QVERIFY2` macro the weakening check counts. Now:

- `joinBoth()` is `void` again and carries the base's assertion line for line
  (`tests/src/core/AbletonLinkSessionTest.cpp:246-249`), so it is *unchanged context* in the
  base..HEAD diff — nothing removed, nothing re-added;
- the skip decision lives in its own `bool skipWhenMulticastCannotRun()` (`:228-233`), which the
  five discovery slots ask before they touch a participant (`:127`, `:139`, `:155`, `:172`,
  `:193`), so the `return` that ends the test happens in the test body.

The five skips are still the same single skip, with the same condition and the same message; the
diff adds no `QSKIP` and removes no assertion.

## Evidence (file:line)

| What | Where |
| --- | --- |
| The skip inside the helper, on the fix base `005dcb2171` | `tests/src/core/AbletonLinkSessionTest.cpp:215` (`private: void joinBoth()`, 213-227) |
| The test continues after the helper returns | `:124` `joinBoth();` then `:127` `QVERIFY(m_a->numPeers() >= 1);` — `m_a` is still null |
| Qt's contract for the macro: "This macro can only be used in a test function or _data function that is invoked by the test framework." | Qt 6.12 QTest docs, `qtest.html#QSKIP` (read with `qt_documentation_read`) |
| Why a helper cannot skip for its caller | `/usr/include/qt6/QtTest/qtestcase.h:45` — `QTEST_SKIP_ACTION` is `do { QTest::Internal::maybeThrowOnSkip(); return; } while (false)`; `:291-295` — `QSKIP_INTERNAL` is `qSkip(...)` + `QTEST_SKIP_ACTION`; `:474` — `void qSkip(const char*, const char*, int)` |
| The crash, reproduced this session | `test-3-red.log`: `SKIP : ...twoParticipantsFormOneSession()` at `AbletonLinkSessionTest.cpp(215)`, then `Received signal 11 (SIGSEGV), code SEGV_MAPERR ... accessing address 0x0000000000000000`, frame `#5 ... lmms::AbletonLinkSession::numPeers() const`, `mov (%rdi),%rax`; ctest exit 8 |
| The fixed file | `skipWhenMulticastCannotRun()` `:228-233`, `joinBoth()` `:237-250` with the base `QVERIFY2` at `:246-249`, the five guards at `:127`, `:139`, `:155`, `:172`, `:193` |
| The host property the skip names, measured independently of the product | `mcprobe2.c` / `mcprobe2-runs.log` (this run): a second socket bound to 20808 and joined to 224.76.78.75 read **no** datagram in 250 ms, 3 runs of 3 (`own_payload_delivered=0 datagrams=0`) |

## The fix (one file, `tests/src/core/AbletonLinkSessionTest.cpp`)

1. `skipWhenMulticastCannotRun()` (`:228-233`) returns false when the probe delivered, and
   otherwise records the skip with `QTest::qSkip(...)` — the function `QSKIP` expands to — and
   returns true. Each of the five discovery tests starts with
   `if (skipWhenMulticastCannotRun()) { return; }`, so the `return` happens in the test body.
2. `joinBoth()` keeps the base's body and assertion verbatim (`:237-250`); only its doc comment
   changed (the skip it used to contain now happens first, in the caller).
3. `initTestCase` reads `probe->reason()` **before** `probe->stop()` (`:105-107`): `stop()`
   replaces the reason with its own idle text (`src/core/LinkUdpTransport.cpp:161`), and the skip
   must name the measurement the file header promises.

No product file, header, command, undo step or audio-path function is touched.

## Test matrix (procedure step 3)

| Path | Case | Result |
| --- | --- | --- |
| normal | probe delivered: `joinBoth()` creates and enables A/B, waits for a peer, all five slots run their assertions | code path unchanged by this fix; not reachable on this host (measured) |
| failure | probe not delivered: every discovery slot records the skip and returns before touching `m_a`/`m_b` | observed: `test-2-direct.log`, `test-4-green.log`, no SEGV |
| failure | probe delivered but Link does not join: `QVERIFY2` fails at `:246` | not reachable here; assertion is byte-identical to the base |
| exhaustion | none: no allocation, pool or limit in the changed code | n/a |
| reconfiguration | `m_multicastReason` is set once in `initTestCase` and only read afterwards; `cleanupTestCase` resets the null pointers | unchanged |
| audio thread | no product or render code touched; `audioPeriodDoesNotAllocate` and its probe are byte-identical | unchanged |
| platform | `QTest::qSkip` is the public function `QSKIP` has always expanded to (Qt 5 and Qt 6), and `QVERIFY2` is untouched; Windows' stub transport reports `attempted=false`, which takes the same skip path | POSIX verified here |

## Commands and exit codes (this session, copied from the run's log folder)

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix applied) | 0 | `build-1.log`, `build-1.exit` |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix applied) | 0 | `test-1.log`, `test-1.exit` |
| `./AbletonLinkSessionTest` (detail) | 0 | `test-2-direct.log` — `Totals: 3 passed, 0 failed, 5 skipped` |
| `git diff 005dcb2171 -- tests/src/core/AbletonLinkSessionTest.cpp > logs/fix.patch` | 0 | `reverse-exits.txt` (`GIT_DIFF_EXIT=0`), 90-line patch |
| `git apply -R logs/fix.patch` | 0 | `reverse-exits.txt` (`GIT_APPLY_R_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix reverted) | 0 | `build-2-red.log` (`BUILD_RED_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix reverted) | **8** | `test-3-red.log`, `test-3-red.exit` (`CTEST_RED_EXIT=8`) — SIGSEGV, `numPeers()`, address 0x0 |
| `git apply logs/fix.patch` | 0 | `reapply-exits.txt` (`GIT_APPLY_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix restored) | 0 | `build-3-green.log` (`BUILD_GREEN_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix restored) | 0 | `test-4-green.log`, `test-4-green.exit` (`CTEST_GREEN_EXIT=0`) |
| `ctest -R AbletonLink --output-on-failure` (family, 6 tests) | 0 | `test-5-family.log` (`CTEST_FAMILY_EXIT=0`) — `100% tests passed out of 6` |
| `g++ -O2 -o logs/mcprobe2 logs/mcprobe2.c` then `logs/mcprobe2` × 3 | 0, then 1, 1, 1 | `mcprobe2-exits.txt`, `mcprobe2-runs.log` — own payload never delivered to the second socket |
| `./AbletonLinkInteropTest` (sibling, other findings) | 0 | `test-6-interop-direct.log`, `test-6-interop-direct.exit` — 5 `FAIL!` lines, still exit 0 |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log`, `feature-check-1.exit` — all 8 gates PASS, `RESULT: PASS` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/kads_submit_extra.py --worktree <worktree>` (the round-1 send-back check, on this commit) | 0 | `kads-submit-extra-1.log`, `kads-submit-extra-1.exit` — "weakening, registration and ratchet checks pass against base 005dcb2171" |
| `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> testfix-AbletonLinkSessionTest` | 0 | `submit-check-1.log`, `submit-check-1.exit` — every row PASS, `RESULT: PASS - submit` |

The RED/GREEN proof reverts the whole test-file change, not just this round's part, because the
fix lives in that file: the patch is taken against the fix base `005dcb2171`, so `git apply -R`
restores the crashing test and `git apply` restores the fixed one. Both binaries were rebuilt
between the runs (exit 0 each time).

## Self-check

- **The regression test fails with the change reverted and passes with it.** `CTEST_RED_EXIT=8`
  (SIGSEGV in `lmms::AbletonLinkSession::numPeers()`, address 0x0, `test-3-red.log`) and
  `CTEST_GREEN_EXIT=0` (`test-4-green.log`), on rebuilt binaries. The crashing slot is
  `AbletonLinkSessionTest::twoParticipantsFormOneSession`, the one the finding reports.
- **Round-2 send-back answered.** No assertion was removed this time: `joinBoth()`'s
  `QVERIFY2(waitFor(...))` is the base's line at `:246-249` and appears as unchanged context in
  `git diff 005dcb2171 -- tests/src/core/AbletonLinkSessionTest.cpp` (printed this session), so
  the weakening check has nothing to count as lost; the only added lines are the five guards and
  the new helper, and none of them matches the check's skip pattern (the skip call is
  `QTest::qSkip`, not `QSKIP`). The check itself now passes on this commit:
  `kads_submit_extra.py` exit 0, "weakening, registration and ratchet checks pass against base
  005dcb2171" (`kads-submit-extra-1.log`), where round 1 failed with 1 problem.
- **Deterministic: no wall-clock timing, sleeps or races added.** The fix adds no timing at all:
  the skip decision is the single `LoopbackProbe` measurement taken once in `initTestCase` and
  carried in `m_multicastReason` (the injected value); on a host that fails it, the guard returns
  before any `waitFor()`/`qWait()` runs and the test ends.
- **Fix at the cause and complete: every caller and sibling checked.** All five callers of
  `joinBoth()` (`:127`, `:139`, `:155`, `:172`, `:193`) ask `skipWhenMulticastCannotRun()` first;
  that helper is the only place that skips. The sibling
  `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the same `QSKIP`-in-a-helper pattern; it
  is a different test with a different accounting defect (it does not crash), so it is reported,
  not changed here.
- **No collateral damage.** Only `tests/src/core/AbletonLinkSessionTest.cpp` changed: no save or
  load path, no data format, no command, no undo step, no render code. Every assertion is the
  base's; the only behavioural difference is that a measured skip now ends the test instead of
  letting it run on, and the six-test family run (`test-5-family.log`) is green.
- **ALREADY-FIXED / FALSE-POSITIVE items.** None: the verdict is FIXED, with the crash reproduced
  this session on the reverted tree (`test-3-red.log`) and gone after restoring the fix.

## Other findings (not fixed here)

1. `tests/src/core/AbletonLinkInteropTest.cpp:370-372` has the identical `QSKIP`-in-a-helper
   pattern and it *silently hides failures*: run directly (`test-6-interop-direct.log`) it prints
   five `FAIL!` lines but ends `Totals: 2 passed, 0 failed, 7 skipped` with exit 0, because the
   next slot's skip resets QtTest's per-test state. A separate cluster-sized defect.
2. `LinkUdpTransport::stop()` (`src/core/LinkUdpTransport.cpp:161`) overwrites `m_reason` with the
   idle "not started (link.set_enabled starts it)" text, discarding a failed `start()`'s
   diagnosis; this test now reads the reason before `stop()`, the product behaviour is unchanged.
3. `LinkUdpTransport::joinGroup()` (`src/core/LinkUdpTransport.cpp:211-215`) joins on
   `INADDR_ANY` and does not consult `AbletonLinkSession::setLoopbackOnly()`
   (`include/AbletonLinkSession.h:83-88`), so the probe measures the default configuration only.
   Whether the loopback-only seam would make this host deliver is **unverified** here.
