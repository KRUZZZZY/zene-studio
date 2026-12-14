FIXED

# cluster testfix-CollabTransportTest — the throttled-retry case proved its premise with wall-clock windows

## Verdict: REAL (a defect in the test), fixed at the cause

The finding: `CollabTransportTest` failed in the promoting bar of
20261213T154523323Z (passed alone, tolerated as base-debt).

The bar's own log (`~/.config/kads/zene/state/runs/train/20261213T154523323Z/bar.log:4710-4713`)
holds exactly one failure for this test, and it is the premise assertion of
`throttledUntrackedEditIsRetried`:

```
FAIL!  : CollabTransportTest::throttledUntrackedEditIsRetried() Compared values are not the same
   Actual   (snapshotsSent): 3
   Expected (2)            : 2
   Loc: [.../tests/src/core/CollabTransportTestParts2.h(294)]
```

The same failure was reproduced in this worktree's earlier loop logs
(`loop-3.log:38-41`, `loop-4.log:38-41`: identical assertion, totals 66713 ms /
40864 ms vs ~14 s passing). Fresh this session, the unmodified test passed alone:
`--repeat until-fail:20` 20/20 (`test-3-baseline-repeat20.log`, EXIT 0), single
case under 20-CPU-burner load (`test-4-baseline-loaded-1.log`, EXIT 0), full
binary under load (`test-5-baseline-loaded-full.log`, EXIT 0) and 4 parallel
copies (`test-6-baseline-parallel-*.log`, all EXIT 0) — exactly "passes alone".

## Cause (product correct, test arrangement wrong)

`CollabSession::pollJournal()` (`src/core/CollabSessionSync.cpp:288-302`) keeps a
throttled untracked edit pending (`m_autoResyncPending`, set in
`trackUntrackedEdit`:284) and retries it when `AutoResyncIntervalMs` (3000,
:58) has elapsed since `m_lastAutoResyncMs`. That logic is correct.

The old test proved "still throttled" with wall-clock windows: after the first
resync it did `qWait(1600)` (expire the 1500 ms snapshot grace, :56) while
"staying inside the three-second request interval", then a second edit,
`qWait(350)` to let the 250 ms watch observe it, then `QCOMPARE(snapshotsSent, 2)`.
The budget from the first request (`m_lastAutoResyncMs`) to that compare is
latch1 + latch2 + 1600 + 350 ms and must stay < 3000 ms, leaving < 1050 ms for
the two preceding QTRY latches (snapshot delivery + tempo application). Under
bar load — 1195 tests, event-loop stalls — those latches exceed 1050 ms, the
retry legitimately fires early, and the compare sees 3. The product did the
right thing; the test's premise was a race against the machine.

## The fix (round 2): a run-time discoverable clock seam, no friend access

Round 1 was sent back: its red run reversed a retry mutation, not the product change
(reversing the product change broke the build: `stopWatchForTesting` and the friend
access vanished), the last latch was widened 2500 -> 5000 ms, and the watch it claimed
to stop was restarted by `join()` (`CollabSession.cpp:262`/`startWatch`, `CollabSessionSync.cpp:273`).

Product change (the whole of it, `git diff 5ef4a9be5e^ -- include/CollabSession.h src/core/CollabSessionSync.cpp`):
- `include/CollabSession.h`: private `qint64 nowMs() const`; under `LMMS_TESTING`
  `Q_INVOKABLE void setNowMsForTesting(qint64)` and the `m_nowMsForTesting` field.
  `stopWatchForTesting`, the `friend struct` and its forward declaration are gone.
- `src/core/CollabSessionSync.cpp`: the free `nowMs()` is `wallNowMs()`; the member
  `CollabSession::nowMs()` returns `m_nowMsForTesting` when set, else the wall clock
  (and only the wall clock when `LMMS_TESTING` is undefined: shipping behaviour unchanged).
  The three call sites (grace stamp in `applySnapshot`, grace check in
  `trackUntrackedEdit`, interval check in `pollJournal`) read it.

Test (`tests/src/core/CollabTransportTest.cpp` helpers, `CollabTransportTestParts2.h`
`throttledUntrackedEditIsRetried`), using only what a reversed product still has:
- `setSessionClock` calls the seam by name via `QMetaObject::invokeMethod` and the test
  `QVERIFY`s it; with the product reversed this is false and the test fails at
  `Parts2.h:283` ("the session has no injected-clock seam"), while the test still builds.
- After `join()` returns, `sessionWatch()` finds the session's non-single-shot child
  `QTimer` (the watch), the test stops it and `QVERIFY(!watch->isActive())`, so from there
  only the test delivers polls: `QMetaObject::invokeMethod(watch, "timeout")` (Qt 6's
  `timeout` takes a private tag, so `Q_EMIT` from outside does not compile).
- The vacuous `QTRY(snapshotsSent, 1, 500)` negative is replaced by a request counter:
  a `QSignalSpy` on `CollabSession::changed`. `pollJournal` sets the notice (`setNotice`
  emits `changed`) at the exact moment it calls `requestResync`, and nothing else runs
  between synchronous polls, so `requests.count()` is 0 inside the grace, 1 for the first
  resync, 0 at 105999 (inside the 3000 ms interval) and 1 at 106000, each compared
  synchronously. The count is cleared after each snapshot arrives (snapshot notices
  also emit `changed`).
- The last latch is back at 2500 ms (`QTRY_COMPARE_WITH_TIMEOUT(snapshotsSent, 3, 2500)`);
  no timeout anywhere was widened relative to the original test. Registration:
  `tests/upstream-modifications.txt` has the `include/CollabSession.h` entry.

## Commands and EXIT codes (logs in `.../testfix-CollabTransportTest.r2/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build (first try: `Q_EMIT watch->timeout()`) | `cmake --build build -j4 --target zene CollabTransportTest` | 2 (QPrivateSignal) | build-10-green.log |
| GREEN build | same command | 0 | build-11-green.log |
| GREEN | `cd build/tests && ctest -R CollabTransportTest --output-on-failure` | 0 | test-11-green.log |
| 4b reverse of the product diff | `git diff 5ef4a9be5e^ -- include/CollabSession.h src/core/CollabSessionSync.cpp > fix.patch`; `git apply -R fix.patch` | 0 | apply-reverse-4b-r2.log |
| RED build (test unchanged, builds) | `cmake --build build -j4 --target zene CollabTransportTest` | 0 | build-12-red.log |
| RED | `ctest -R CollabTransportTest --output-on-failure` | 8 (ctest) | test-12-red.log |
| 4b forward | `git apply fix.patch` | 0 | apply-forward-4b-r2.log |
| GREEN build | same build | 0 | build-13-green.log |
| GREEN | same ctest | 0 | test-13-green.log |
| determinism | `ctest -R CollabTransportTest --repeat until-fail:10` | 0 (10/10) | test-14-repeat10.log |
| gates | `python3 .../feature_check.py <worktree>` | 0, RESULT: PASS | gate-10.log |

RED output (`test-12-red.log`): `FAIL! : CollabTransportTest::throttledUntrackedEditIsRetried()
'setSessionClock(m_session, 100'000)' returned FALSE. (the session has no injected-clock seam)`,
`Loc: [../../tests/src/core/CollabTransportTestParts2.h(283)]`, with
`QMetaObject::invokeMethod: No such method lmms::collab::CollabSession::setNowMsForTesting(qint64)`;
`Totals: 45 passed, 1 failed`. The other 45 cases pass in the reversed state.

Honest limit of the red: with the whole product change reversed there is no clock to inject,
so the test cannot reach its behaviour assertions; the failing assertion is the seam's
existence, found at run time. The behaviour assertions (counts 0/1/0/1 on injected instants)
run only with the seam present; they passed there 10/10.

## Test matrix

| Path | Covered by | State |
| --- | --- | --- |
| normal: grace (injected) -> no request; past grace -> resync 1; interval-1 -> still pending; interval end -> retry | `throttledUntrackedEditIsRetried` | PASS (test-13, 10/10 test-14) |
| failure: product seam absent | same test, seam QVERIFY | FAIL observed, test-12-red.log |
| exhaustion: repeated polls inside grace/throttle send nothing | request counter 0 | PASS |
| reconfiguration: `applySnapshot` re-stamps grace from the injected clock (104500) | case flow | PASS |
| audio thread | session/UI thread only, no render path touched | n/a |
| platforms | seam is `LMMS_TESTING`-only, QtCore-only (`qint64`, `QMetaObject`, `QTimer`) | built |

## Self-check

1. Regression fails reverted / passes applied: RED EXIT 8 and GREEN EXIT 0 above, the same
   binary source, the reversal being only the product diff (include/CollabSession.h,
   src/core/CollabSessionSync.cpp). The test builds in the reversed state (build-12-red.log EXIT 0).
2. Deterministic: grace and throttle read injected timestamps; the watch is stopped after
   `join()` and `QVERIFY(!watch->isActive())`; polls are delivered by the test; negatives
   are synchronous counter compares. Remaining waits are state latches (snapshot arrival).
   The final 2500 ms latch waits for the host's own 2000 ms `ResyncIntervalMs` timer; this
   is the original bound, unchanged. Residual risk: if the machine stalls past ~500 ms that
   latch could fail; 10/10 repeats passed.
3. At the cause: the three clock reads in the session all go through `nowMs()`; no other
   path into `pollJournal` except the watch timer (and the test through its signal).
4. No collateral damage: shipping builds compile the seam out; no saved data, command or protocol change.
5. Not ALREADY-FIXED/FALSE-POSITIVE: the bar failure is on record (bar.log:4710-4713).
6. Gates: `RESULT: PASS` (gate-10.log). No skip added; no assertion weakened.
7. Transport-state file note: `CollabSession*` is not in the `Song*`/`*Transport*` set, so no state-sequence is required.

## Other findings (not fixed here)

- `throttledFailedCommandGetsReplacementSnapshot` (`CollabTransportTestParts1.h:226`) uses a
  wall-clock `elapsed() < ResyncIntervalMs` window; the host's resync throttle has no clock seam.
- `failedPromotionKeepsPeerRemote` / `sessionReportsFailedPromotionAndKeepsPeerRemote` end with
  `QTest::qWait(100)` settle sleeps before asserting an unchanged role.

Delegation: Haiku ran every build and ctest (green, 4b red/green, repeat-10, gate) and reported EXIT codes; I read the logs and diffs.
