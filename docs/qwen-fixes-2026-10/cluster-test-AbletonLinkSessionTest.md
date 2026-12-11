ALREADY-FIXED

# Cluster test-AbletonLinkSessionTest — QSKIP in joinBoth helper

## Verdict

ALREADY-FIXED on this branch (base 956872bb3d). The defect (QSKIP inside a
helper returns only from the helper, caller then dereferences null m_a/m_b)
was fixed by the prior cluster testfix-AbletonLinkSessionTest. Verified in
this session by reading the code and re-running the deterministic forced
environments; no product or test code changes were needed or made.

## Evidence (file:line, read this session)

- `tests/src/core/AbletonLinkSessionTest.cpp:228-233` — `bool
  skipWhenMulticastCannotRun()` uses `QTest::qSkip(...)` at :231 and
  `return true;` at :232; no QSKIP.
- `tests/src/core/AbletonLinkSessionTest.cpp:127,139,155,172,193` — all five
  discovery slots guard in the test body: `if (skipWhenMulticastCannotRun())
  { return; }` before `joinBoth()` (e.g. :127-128, then `:131`
  `QVERIFY(m_a->numPeers() >= 1);` only reachable after a successful join).
- `tests/src/core/AbletonLinkSessionTest.cpp:237-250` — `joinBoth()` contains
  no QSKIP; join assertion `QVERIFY2(waitFor(...numPeers() >= 1...))` at :246.
- `tests/src/core/AbletonLinkSessionTest.cpp:105-108` — `probe->reason()` read
  at :107 before `probe->stop()` at :108.
- `tests/CMakeLists.txt:9172-9184` — `AbletonLinkSessionTestMulticastAbsent`
  and `AbletonLinkSessionTestMulticastPresent` registered, RUN_SERIAL,
  TIMEOUT 300, SKIP_RETURN_CODE 77, invoking
  `tests/link-session-multicast-environments.sh`.
- `tests/link-session-multicast-environments.sh:114-130` — `check_absent()`
  expects `attempted=0` + `3 passed, 0 failed, 5 skipped`; `check_present()`
  expects `8 passed, 0 failed, 0 skipped`.
- Prior record: `docs/qwen-fixes-2026-10/cluster-testfix-AbletonLinkSessionTest.md:1`
  opens `FIXED` and documents the crash (SIGSEGV in `numPeers()`, exit 139)
  on the reverted base and the fix here.

## Commands run this session (logs in run folder)

| Command | EXIT | Log |
|---|---|---|
| `cmake --build build --target AbletonLinkSessionTest -j4` | 0 | `build-01.log` |
| `bash tests/link-session-multicast-environments.sh absent build/tests/AbletonLinkSessionTest` | 0 | `absent-01.log` — `attempted=0`, `Totals: 3 passed, 0 failed, 5 skipped`, `absent: PASS` |
| `bash tests/link-session-multicast-environments.sh present build/tests/AbletonLinkSessionTest` | 0 | `present-01.log` — `Totals: 8 passed, 0 failed, 0 skipped`, `present: PASS` |
| `bash tests/link-session-multicast-environments.sh probe-not-delivered build/tests/AbletonLinkSessionTest` | 0 | `pnd-01.log` — `attempted=1, elapsed_ms=-1, bound_ms=250`, `3 passed, 0 failed, 5 skipped`, `probe-not-delivered: PASS` |
| `ctest -R AbletonLinkSessionTestMulticast --output-on-failure` (from build/tests) | 0 | `ctest-01.log` |
| `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `feature-01.log` — all 8 gates PASS, `RESULT: PASS` (0 changed files) |

RED/GREEN reproduced this session by restoring the pre-fix test file
(`git show c6a31f55d5^:tests/src/core/AbletonLinkSessionTest.cpp`, the revision
before the guard landed): build EXIT 0 (`build-red2.log`), then
`bash tests/link-session-multicast-environments.sh absent build/tests/AbletonLinkSessionTest`
EXIT 1 (`red-absent-02.log`) — `attempted=0` skip, then `absent: test exit=139`
(SIGSEGV) and `FAIL: absent: the test exited 139`. Restored with
`git checkout -- tests/src/core/AbletonLinkSessionTest.cpp`, rebuilt
(`build-green2.log` EXIT 0), and both modes PASS again (`green-absent-02.log`
EXIT 0, `green-present-02.log` EXIT 0). The parent of the later commit
9199212296 still carries the guard (that commit only restored the join
assertion), so the true pre-fix revision is the one used above.

## Self-check

- **Decision backed by evidence:** ALREADY-FIXED — code refs above plus three
  forced-mode runs this session, all EXIT 0 with the expected totals.
- **Regression test:** existing deterministic harness
  (`AbletonLinkSessionTestMulticastAbsent`/`Present`, tests/CMakeLists.txt:9172-9184);
  absent mode forces the crashing skip path in a network namespace (no
  sleeps/races on host network), present mode proves the fix cannot pass by
  skipping everything (8 passed, 0 skipped). Both PASS this session, and the
  pre-fix file FAILS absent mode this session (EXIT 1, test exit 139 SIGSEGV;
  `red-absent-02.log`) while the current file PASSES (EXIT 0;
  `green-absent-02.log`) — red/green with the same command. Seam: unprivileged
  network namespace (`unshare -rn`); injected value: the probe verdict forced
  by the namespace's interfaces (loopback-only vs addressed veth pair).
- **Siblings checked:** all five `joinBoth()` callers guarded in the test body
  (:127,:139,:155,:172,:193). Sibling `AbletonLinkInteropTest.cpp` QSKIP-in-helper
  is a separate defect (documented in the prior cluster record), not changed here.
- **No collateral damage:** zero files changed besides this report; no product,
  audio-thread, undo, saved-project or command code touched.
- **Gates:** feature_check RESULT: PASS (see table); submit_check run after commit.

## Other findings

- (unchanged from prior record) `tests/src/core/AbletonLinkInteropTest.cpp:370-372`
  still carries the identical QSKIP-in-helper pattern for a separate cluster.
