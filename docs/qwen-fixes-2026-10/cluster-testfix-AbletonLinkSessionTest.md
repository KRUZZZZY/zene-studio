FIXED

# Cluster testfix-AbletonLinkSessionTest — "base-green: test AbletonLinkSessionTest fails on the fix base 050/m0-train-57: SEGFAULT"

## Verdict

REAL, and fixed in the test itself (this is a test-fix cluster: `tests/src/core/AbletonLinkSessionTest.cpp`
is the artefact that carried the defect). The test crashed in its own skip path: `QSKIP` lived in the
shared private helper `joinBoth()`, so it returned from the helper and left the *test* running with two
null participants, and the next line dereferenced one.

## Evidence (file:line, all on HEAD `005dcb2171`)

| What | Where |
| --- | --- |
| `QSKIP` inside the helper `joinBoth()` | `tests/src/core/AbletonLinkSessionTest.cpp:215` (helper at 213-227) |
| The caller that continues after the skip | `tests/src/core/AbletonLinkSessionTest.cpp:121-127`: `QVERIFY(m_a->numPeers() >= 1)` with `m_a == nullptr` |
| Why the skip does not abort the caller | Qt 6.12 `/usr/include/qt6/QtTest/qtestcase.h:45`: `QTEST_SKIP_ACTION` is `maybeThrowOnSkip(); return;` (`QTEST_THROW_ON_SKIP` is not defined in this build — the crash proves the plain-return branch) |
| The crash | `test-1.log`: `SKIP ... twoParticipantsFormOneSession()` then `Received signal 11 (SIGSEGV) ... accessing address 0x0000000000000000`, `lmms::AbletonLinkSession::numPeers(): mov (%rdi),%rax` |

The skip itself is not the defect: it is the file's designed precondition (file header, and
`include/LinkPeerTransport.h:52-66`). I measured the same platform property myself with an
independent two-socket probe (source and both runs saved as `mcprobe.c`,
`mcprobe-default-iface.log`, `mcprobe-loopback-iface.log` in the run's log folder): sending to
224.76.78.75:20808 and joining on `INADDR_ANY` gave `sendto=5 poll=0` (nothing delivered); pinning
both sockets to `127.0.0.1` gave `sendto=5 poll=1`, `recv=5 'PROBE'`. So this host cannot loop that
multicast datagram on its default interface, and `delivered=false` is an honest measurement.

## The fix (one file, 26 +/9 -)

1. `JOIN_BOTH_OR_SKIP()` (`tests/src/core/AbletonLinkSessionTest.cpp:95-105`) expands the skip decision
   in the **test body**, where `QSKIP`'s `return` ends the test, and then calls `joinBoth()`. All five
   discovery slots use it (lines 139, 150, 165, 181, 201). No skip is added: the file still has exactly
   one `QSKIP`, in the same place and with the same message.
2. `joinBoth()` (line 229) keeps its `QVERIFY2` and gains a guard: reaching it with the measured reason
   still set is a clean assertion failure, never a null dereference.
3. `initTestCase` reads `probe->reason()` **before** `probe->stop()` (lines 117-120). `stop()` replaces the
   reason with its own idle text, so the skip could not name the measurement the file header promises:
   before the fix it said `... bound_ms=250): not started (link.set_enabled starts it)`; it now says
   `... : 224.76.78.75 cannot be received on this host: a datagram sent to 224.76.78.75:20808 was not
   read by a SECOND socket here that bound the port and joined the group within 250 ms ...`
   (`test-3-direct.log`).

No product file, header, command, undo step or audio-path function is touched: the diff is one test file.

## Commands and exit codes (copied from the logs in the run's log folder)

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target AbletonLinkSessionTest -j4` (unfixed HEAD) | 0 | `build-1.log` |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (unfixed HEAD) | **8** | `test-1.log` — `***Exception: SegFault`, `719 - AbletonLinkSessionTest (SEGFAULT)` |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix applied) | 0 | `build-2.log` |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix applied) | 0 | `test-2.log` — `1/1 Test #719 ... Passed` |
| `./AbletonLinkSessionTest` (direct, detail) | 0 | `test-3-direct.log` — `Totals: 3 passed, 0 failed, 5 skipped` |
| `git diff -- tests/src/core/AbletonLinkSessionTest.cpp > logs/fix.patch` | 0 | `reverse-exits.txt` (`GIT_DIFF_EXIT=0`) |
| `git apply -R logs/fix.patch` | 0 | `reverse-exits.txt` (`GIT_APPLY_R_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix reverted) | 0 | `build-3-red.log` (`BUILD_RED_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix reverted) | **8** | `test-4-red.log` (`CTEST_RED_EXIT=8`) — same SIGSEGV, same `numPeers()` frame, address 0x0 |
| `git apply logs/fix.patch` | 0 | `reapply-exits.txt` (`GIT_APPLY_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest -j4` (fix restored) | 0 | `build-4-green.log` (`BUILD_GREEN_EXIT=0`) |
| `ctest -R AbletonLinkSessionTest --output-on-failure` (fix restored) | 0 | `test-5-green.log` (`CTEST_GREEN_EXIT=0`) |
| `cmake --build build --target AbletonLinkSessionTest AbletonLinkAllocatorTest AbletonLinkInteropTest AbletonLinkEsp32RunnerTest AbletonLinkWorkDispatcherTest AbletonLinkContextStopTest -j4` | 0 | `build-5-family.log` |
| `ctest -R AbletonLink --output-on-failure` | 0 | `test-6-family.log` — `100% tests passed out of 6` |
| `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-check-1.log` — all 8 gates PASS, `RESULT: PASS` |

The fix for this cluster lives in the test file, so the reverted patch in the RED step is that file's own
diff; there is no product file to revert. RED is ctest exit 8 (SIGSEGV) and GREEN is ctest exit 0, both on
a rebuilt binary.

## Test matrix (procedure step 3)

| Path | Case | Result |
| --- | --- | --- |
| normal | probe delivered: `joinBoth()` creates and enables A/B, waits for a peer, all five slots run their assertions | not reachable on this host (measured above); the code path is unchanged by this fix |
| failure / skip | probe not delivered: every discovery slot records one skip and returns before touching `m_a`/`m_b` | observed: `test-3-direct.log`, no SEGV |
| exhaustion | none: no allocation, pool or limit in the changed code | n/a |
| reconfiguration | `m_multicastReason` is set once in `initTestCase` and never cleared; `joinBoth()` is not reached in the skip case | `m_a`/`m_b` stay null; `cleanupTestCase` resets null pointers (fine) |
| audio thread | no product or render code touched; `audioPeriodDoesNotAllocate` and its `AllocationProbe` are byte-identical | unchanged |
| platform | Qt 5.15 and Qt 6 (`QSKIP` → 3-argument `QTest::qSkip` in both); Windows' stub transport reports `attempted=false`, so it takes the same skip path — and crashed the same way at base | POSIX verified here |

## Self-check

- **Regression test fails with the change reverted, passes with it.** Yes, with exit codes: reverted →
  `CTEST_RED_EXIT=8` (SEGFAULT, `test-4-red.log`); restored → `CTEST_GREEN_EXIT=0` (`test-5-green.log`).
  Because the fix is in the test file, the reverted patch is that file's diff; the named test is
  `AbletonLinkSessionTest::twoParticipantsFormOneSession`, the slot the finding reports as crashing.
- **Deterministic, no wall-clock timing, sleeps or races added.** The fix adds no timing at all: the skip
  decision is the single `LoopbackProbe` measurement taken in `initTestCase` (the injected value is
  `m_multicastReason`), and on a host that fails it the macro returns before any `waitFor()`/`qWait()` runs.
  Nothing in the fix waits, polls or sleeps.
- **Fix at the cause and complete; callers and siblings checked.** All five callers of `joinBoth()`
  (lines 139, 150, 165, 181, 201) go through the macro; the only other mention is its definition and the
  guard message (`awk` over `joinBoth()|JOIN_BOTH_OR_SKIP()`). The sibling `AbletonLinkInteropTest.cpp:370-373`
  has the same pattern; it does **not** crash (its helper touches no lazy-null member), so it is reported
  under Other findings instead of being changed here.
- **No collateral damage.** Only `tests/src/core/AbletonLinkSessionTest.cpp` changed: no save/load, no data
  format, no command, no undo, no render code. Every existing assertion is untouched; the one new check
  (the `joinBoth()` guard) fires only if a future test calls the helper directly with the measured reason
  set, so no legitimate path trips it — the six-test family run (`test-6-family.log`) is green.
- **ALREADY-FIXED / FALSE-POSITIVE items.** None: the verdict is FIXED, with the crash reproduced at HEAD
  (`test-1.log`) and after reverting the fix (`test-4-red.log`).

## Other findings (not fixed here)

1. `tests/src/core/AbletonLinkInteropTest.cpp:370-373` has the identical `QSKIP`-in-a-helper pattern. On this
   host it prints `SKIP` and then four `FAIL!` lines, but the next skip for the same slot overwrites the
   failure in QtTest's totals, so it reports `2 passed, 0 failed, 7 skipped` and ctest passes
   (`test-sibling-direct-1.log`, exit 0). It is a separate cluster-sized defect: without multicast its
   assertions run after a skip that was meant to end the test, and the result hides that.
2. `LinkUdpTransport::stop()` (`src/core/LinkUdpTransport.cpp:161`) overwrites `m_reason` with the idle
   "not started (link.set_enabled starts it)" text, discarding a failed `start()`'s diagnosis. This test now
   reads the reason before `stop()`, so the cluster is fixed; the product behaviour is left as it is.
3. Multicast is delivered on this host when both sockets are pinned to `127.0.0.1` (measured), but the probe
   joins `INADDR_ANY`, so on hosts like this the discovery tests can never run even though
   `AbletonLinkSession::setLoopbackOnly(true)` / `ZENE_LINK_LOOPBACK_ONLY=1` would give Link a working path.
   Making the probe honour that seam would change what the measurement means; out of scope for this
   cluster.
