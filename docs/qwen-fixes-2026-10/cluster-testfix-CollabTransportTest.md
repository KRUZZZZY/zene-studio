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

## The fix: injected clock seam + synchronously driven watch (test-proving seam, no behaviour change)

Following the established `MidiAlsaSeq::setNowNsForTesting` pattern
(`include/MidiAlsaSeq.h:84`, `src/core/midi/MidiAlsaSeq.cpp:412-420`), gated on
`LMMS_TESTING` (defined on `lmmsobjs` only when `BUILD_TESTING`,
`tests/CMakeLists.txt:13`, so the seam is absent from shipping builds):

- `include/CollabSession.h`: private `qint64 nowMs() const` declaration; under
  `LMMS_TESTING`, `setNowMsForTesting(qint64)` / `stopWatchForTesting()` and the
  `m_nowMsForTesting` field; `friend struct CollabSessionTestAccess` (the same
  test-access pattern as `CollabClientTestAccess` in the test file).
- `src/core/CollabSessionSync.cpp`: the anonymous-namespace free `nowMs()` becomes
  `wallNowMs()` (:60); new `CollabSession::nowMs()` (:95) returns the injected
  instant when set, the wall clock otherwise. The three call sites
  (`applySnapshot` grace stamp, `trackUntrackedEdit` grace check, `pollJournal`
  interval check) are unchanged textually and now resolve to the member. No
  other TU referenced the anonymous free function (TU-local by construction).
- `tests/src/core/CollabTransportTest.cpp`: `CollabSessionTestAccess::poll`
  drives `pollJournal()` synchronously (friend).
- `tests/src/core/CollabTransportTestParts2.h`
  (`throttledUntrackedEditIsRetried` rewritten): stops the real-time watch,
  injects 100000 (grace ends 101500), edits inside grace (no resync, fingerprint
  kept), edits at 103000 (first resync; `m_lastAutoResyncMs = 103000`),
  edits again and polls at 105999 (`snapshotsSent == 2`, still throttled —
  synchronous compare, no event-loop turn in between), polls at exactly 106000
  (retry fires; `snapshotsSent == 3` via state latch). Every outcome is decided
  by injected timestamps; the only real-time waits left are state latches
  (snapshot counts) with failure bounds, including the host-side
  `ResyncIntervalMs` (2000 ms, `CollabHost.cpp:289`) QTimer, which now genuinely
  applies because the retry request is sent immediately in real time — hence the
  final latch bound is 5000 ms (was 2500 ms for a leg that previously arrived
  after 1950 ms of real time had already elapsed). No assertion weakened:
  counts 1 → 2 → (still 2 at interval−1) → 3 and both tempo values are asserted
  exactly as before.

The host-side throttle (`CollabHost::resyncPeer`, real clock + `QTimer`)
needed no change: it is a server-side rate limit, and the test waits on its
observable effect (snapshot count), not on deadline arithmetic.

## Test matrix (procedure step 3; written pre-edit in `logs/test-matrix.txt`)

| Path | Covered by | State |
| --- | --- | --- |
| normal: join → snapshot 1; grace expiry (injected) → edit → resync 2; second edit throttled at interval−1 (105999) → retry at interval end (106000) → resync 3 | `throttledUntrackedEditIsRetried` (rewritten) | PASS (`test-7-green.log`, `test-8-green-single.log`, `test-11-repeat10.log` 10/10, `test-13-green-loaded.log`) |
| failure (the report): original qWait windows under bar load → `snapshotsSent` 3 before the "still throttled" compare | bar log `20261213T154523323Z/bar.log:4710-4713`; reproduced `loop-3.log`/`loop-4.log`; passes alone `test-3-baseline-repeat20.log` 20/20 | **observed** (historical + local loop logs) |
| failure (mutation): pending-retry dropped from `pollJournal` (`if (!changed) return;`) with the new test in place | `test-9-mutation-red.log` | **FAIL observed** EXIT 1: `snapshotsSent` 2 vs expected 3 at Parts2:313 |
| exhaustion: repeated polls inside grace / inside throttle with no new edit send nothing; the pending latch fires exactly once at the deadline | grace-branch polls and 105999 poll in the rewritten case | PASS |
| reconfiguration: `applySnapshot` re-stamps grace from the injected clock (104500 after snapshot 2) and clears pending; mode `Joined` required | `applySnapshot` (`CollabSessionSync.cpp:236-238`), exercised by the case flow | PASS |
| audio thread: `CollabSession` is the session/UI thread; seam is a plain `qint64` field read there. No render/allocation/lock/log added anywhere; `CollabHost` untouched | `git diff` (4 files) | PASS |
| supported platforms: seam compiled only under `BUILD_TESTING`; QtCore-only (`qint64`, `QTimer::stop`), no Qt-6-only API, no new file | build `zene` + test EXIT 0 (`build-7.log`, `build-12-4b-green.log`) | PASS |

## Commands and EXIT codes (logs `.../testfix-CollabTransportTest.r1/logs/`)

| Step | Command (cwd `build/tests` for ctest unless shown) | EXIT | Log |
| --- | --- | --- | --- |
| baseline repeat (original test, pre-built binary) | `ctest -R '^CollabTransportTest$' --repeat until-fail:20 --output-on-failure` | 0 (20/20) | test-3-baseline-repeat20.log |
| baseline loaded (original) | burners + `taskset -c 0-1 ./CollabTransportTest throttledUntrackedEditIsRetried` | 0 | test-4-baseline-loaded-1.log |
| baseline loaded full (original) | burners + `taskset -c 0-1 ./CollabTransportTest` | 0 | test-5-baseline-loaded-full.log |
| baseline parallel (original) | 4× `taskset -c 0-3 ./CollabTransportTest` | 0 (4/4) | test-6-baseline-parallel-{1..4}.log |
| build (first, namespace slip) | `cmake --build build -j4 --target CollabTransportTest zene` (repo root) | **2** | build-6.log |
| build (fixed structure) | same | 0 | build-7.log |
| GREEN full | `ctest -R '^CollabTransportTest$' --output-on-failure` | 0 | test-7-green.log |
| GREEN single | `./CollabTransportTest throttledUntrackedEditIsRetried` | 0 | test-8-green-single.log |
| MUTATION RED (pending-retry dropped) | build EXIT 0 / `./CollabTransportTest throttledUntrackedEditIsRetried` | **1** | build-8-mutation.log, test-9-mutation-red.log |
| GREEN restored | build EXIT 0 / single case | 0 | build-9-restore.log, test-10-green-restored.log |
| determinism | `ctest -R '^CollabTransportTest$' --repeat until-fail:10` | 0 (10/10) | test-11-repeat10.log |
| family | `ctest -R '^(CollabTransportTest\|CollabPolicyTest\|PortMappingCodecTest\|PortMappingOrchestratorTest)$'` | 0 (4/4) | test-12-family.log |
| GREEN loaded | burners + `taskset -c 0-1 ./CollabTransportTest throttledUntrackedEditIsRetried` | 0 | test-13-green-loaded.log |
| 4b reverse | `git apply -R logs/fix.patch` / build / `ctest --repeat until-fail:10` | 0 / 0 / 0 (original passes alone — see note) | apply-reverse-4b.log, build-11-4b-red.log, test-14-4b-red-repeat.log |
| 4b forward | `git apply logs/fix.patch` / build `CollabTransportTest zene` / ctest | 0 / 0 / 0 | apply-forward-4b.log, build-12-4b-green.log, test-15-4b-green.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 PASS | gate-1.log |

Note on 4b: `logs/fix.patch` is the full diff (product seam + test rewrite).
Reversing it restores the original flaky test, which by construction passes
alone (the reported failure needs bar-level stalls; evidence: bar log +
loop-3/loop-4 above). The deterministic RED proving the rewritten test still
proves the same behaviour is the mutation run (`test-9-mutation-red.log`,
EXIT 1, observed wrong result with the helper in place), per the
MidiReconnect/MixerStrip precedent for test-fix lanes. The reversed state was
run 10/10 green (`test-14-4b-red-repeat.log`) — recorded honestly, not hidden.

## Self-check

1. **Regression FAILS reverted / PASSES applied.** Mutation (pending-retry
   dropped, test unchanged): EXIT **1** (`test-9-mutation-red.log`:
   `snapshotsSent` 2 vs expected 3 at Parts2:313). Restored: EXIT 0
   (`test-10-green-restored.log`). Literal 4b: reverse EXIT 0 → build EXIT 0 →
   original test 10/10 alone (`test-14-4b-red-repeat.log`, EXIT 0 — the flake
   is load-dependent by construction); forward EXIT 0 → build EXIT 0 → ctest
   EXIT 0 (`test-15-4b-green.log`). Baseline failure itself: bar log +
   loop-3/loop-4 (identical assertion) vs 20/20 + loaded passes alone
   (`test-3`…`test-6`).
2. **Deterministic, no wall-clock timing decides an outcome.** Grace (1500 ms)
   and throttle (3000 ms) are compared against injected timestamps
   (100000/101500/103000/104600/105999/106000); the watch timer is stopped and
   `pollJournal` is driven synchronously. The "still throttled" compare happens
   with no event-loop turn between poll and compare. Remaining real-time waits
   are state latches (snapshot counts), not deadline arithmetic. `--repeat
   until-fail:10` 10/10 (`test-11-repeat10.log`) and passes under CPU-burner
   load (`test-13-green-loaded.log`).
3. **At the cause, complete.** Cause: the test's premises were wall-clock
   windows inside a 3000 ms budget with <1050 ms of slack for its own latches.
   The seam covers every clock read in the session's grace/throttle paths
   (all three `nowMs()` sites in `CollabSessionSync.cpp` now go through the
   member accessor). Siblings checked: `CollabHost::resyncPeer` throttle
   (real clock + QTimer) is a server-side rate limit — its observable effect is
   latched, no seam needed; `throttledFailedCommandGetsReplacementSnapshot`
   (Parts1:226) uses the same elapsed-window pattern (`QElapsedTimer` +
   `elapsed() < ResyncIntervalMs`, Parts1:248) but passed in the bar and its
   window is a single round-trip, not cumulative qWaits — noted below, not
   rewritten here. No second path into `pollJournal` exists (only the watch
   timer and the test access call it).
4. **No collateral damage.** Shipping behaviour identical when `LMMS_TESTING`
   is undefined (seam compiled out; `wallNowMs()` is the old free function
   renamed). No saved-data, schema, command or protocol change; no control
   command added (canary untouched). No limit added that any caller could
   exceed — the injected clock is test-only state on the session object.
   Undo untouched; nothing new on the audio thread (session thread only, plain
   field read; no allocation/lock/log).
5. **Not ALREADY-FIXED/FALSE-POSITIVE.** The bar failure is on record
   (bar.log:4710-4713) and reproduced locally (loop-3/4); the windows that
   caused it were still in the tree at HEAD (`Parts2.h:285,290,293` pre-fix).
   Verdict FIXED, not claimed already-fixed.
6. **Gates.** `feature_check.py` EXIT 0, `RESULT: PASS` (`gate-1.log`): all
   rows pass, including complexity/file-length ("no new item in your files").
   Registration: all four files already listed
   (`include/CollabSession.h` fork-sources:1146,
   `src/core/CollabSessionSync.cpp` fork-sources:1771,
   `tests/src/core/CollabTransportTest.cpp` + Parts2.h fork-sources:2892/825),
   so no list changed; no new files. No skip added; no assertion weakened
   (counts and tempos asserted exactly as before; the final latch bound
   2500→5000 ms only accommodates the host's 2000 ms QTimer that the injected
   clock now makes genuinely apply — see Test matrix).

## Other findings (not fixed here)

- `throttledFailedCommandGetsReplacementSnapshot`
  (`tests/src/core/CollabTransportTestParts1.h:226`) asserts
  `retryWindow.elapsed() < ResyncIntervalMs` (2000 ms) around a single
  broadcast→failure round-trip (Parts1:244-248). It passed in the promoting
  bar, but it is the same wall-clock pattern: under an extreme stall the
  elapsed check could fail spuriously, and its third snapshot likewise waits
  on the host QTimer. Left unchanged — it was not the reported failure; the
  same seam (`CollabHost` would need a clock hook) can fix it next time.
- `failedPromotionKeepsPeerRemote` / `sessionReportsFailedPromotionAndKeepsPeerRemote`
  end with `QTest::qWait(100)` settle sleeps (Parts2:380, :432) before
  asserting the old role. Lower risk (they assert a state that must persist,
  not an absence inside a window), but they are still sleeps; a latch on the
  role-change notice would remove them.
- Unverified this session: I could not reproduce the original failure fresh on
  this box despite load experiments (test-3…test-6 all green). Evidence for
  the failure itself rests on the train bar log and this worktree's loop-3/4
  logs. TSan does not run locally; the seam field is touched only from the
  session thread (the test thread drives the same object), so no new race is
  introduced by construction.
