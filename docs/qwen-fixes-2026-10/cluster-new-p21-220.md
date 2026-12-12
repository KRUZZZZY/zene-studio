FIXED

# Cluster new-p21-220 — LinkAudioStream::resetCounters leaves m_primedReport stale

new-p21-220: FIXED

## Verdict

**REAL**, fixed. `report().primed` is read from the atomic `m_primedReport`
(`src/core/LinkAudioStream.cpp:160`, declared `include/LinkAudioStream.h:337`), but the
reconfigure/disable paths that reset or stop the stream never cleared it, so a report read
before the next receive period still claimed the jitter buffer was primed.

## Evidence (file:line, pre-fix unless marked)

| # | Claim | Source | What it shows |
|---|---|---|---|
| E1 | `report()` exposes `m_primedReport` directly | `src/core/LinkAudioStream.cpp:160` | `r.primed = m_primedReport.load(...)`; the snapshot is documented non-transactional (`include/LinkAudioStream.h:155`) |
| E2 | `resetCounters()` reset every counter and both latency slots, but not `m_primedReport` | `src/core/LinkAudioStream.cpp:441-451` (pre-fix) | the finding's line 434 area; loop stores 0 into the counters, latency stores at the end, no primed store |
| E3 | `publish()` is the reconfigure path and relies on `resetCounters()` | `src/core/LinkAudioStream.cpp:453-473` (pre-fix), `resetCounters()` called at `:459`, epoch bumped at `:464` | after a reconfigure, `primed` stayed stale until `receivePeriod()` next ran — forever for a send-only reconfigure, where `receivePeriod()` never runs |
| E4 | Disabling never even reaches `resetCounters()` | `src/core/LinkAudioStream.cpp:475-509`: `stopLocked()` at `:484`, then `!requested.enabled` returns at `:489`; `stopLocked()` (`src/core/LinkAudioSocket.cpp:253-269`, pre-fix) cleared `m_running`/`m_sendOn`/`m_receiveOn`/`m_stop` but not `m_primedReport` | a stopped report could still say `primed: true` (surfaced as `stats.primed` by `src/core/ControlCommandsLinkAudio.cpp:83`) |
| E5 | The audio side already cleared its private `m_primed` on the epoch path, only the report copy lagged | `src/core/LinkAudioStream.cpp:214-220` (pre-fix): epoch change sets `m_primed = false`; `:269` stored it back at period end | `m_primed` is audio-thread private (`include/LinkAudioStream.h:299`), so UI-thread code must clear the report through the atomic, not through `m_primed` |
| E6 | The fix (post-fix lines) | `src/core/LinkAudioStream.cpp:455` (`resetCounters()`), `src/core/LinkAudioSocket.cpp:260` (`stopLocked()`), and paired stores at every audio-thread `m_primed = false` site: `src/core/LinkAudioStream.cpp:219` (epoch), `:244` (rate-drained), `:266` (underrun), `:296` (`onRateChanged()`); the pre-existing early-return store `:233` and period-end store `:272` are unchanged | one relaxed atomic store per clearing, mirroring the existing `:233` pattern; no allocation, lock, wait or log added anywhere |

Callers and siblings audited:

- `configure()` refusal path (`src/core/LinkAudioStream.cpp:477-482`, pre-fix): returns before
  `stopLocked()`, changing nothing — intentionally untouched, so a refused reconfigure keeps a
  genuinely primed stream primed. Covered by the existing `refusalsChangeNothing` test.
- `configure()` failed `openSocket()` restore path (`:492-506`): previous config is re-applied
  recursively (which reaches `publish()`/`resetCounters()`), or stays stopped when there was no
  previous stream — `stopLocked()` now clears `m_primedReport` either way.
- Undo/redo steps in `src/core/ControlCommandsLinkAudio.cpp:195-197` call `configure(before)` /
  `configure(requested)`; both directions now report `primed: false` until the next real period.
- Send-only reconfigure: `publish()` → `resetCounters()` clears the flag and no receive period
  can resurrect it (`m_receiveOn` false), which the new test pins explicitly.
- Sample-rate change with receive off: `onRateChanged()` (`:296`) now clears the report too,
  instead of relying on a following `receivePeriod()`.

## RED / GREEN proof (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-220.r1/logs`)

Test: `LinkAudioStreamTest::reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod`
(declared in `tests/src/core/LinkAudioStreamTest.cpp`, defined in
`tests/src/core/LinkAudioStreamTestParts2.h`). It primes through the existing receive seams
(`LinkAudioStreamTestAccess::enableReceiver`/`writeRx` + `process()`), then reads `report()`
with no intervening period after (a) reconfigure to enabled, (b) disable, and (c) reconfigure
to send-only; it also proves the stream re-primes normally afterwards. No sleeps, no wall
clock, no threads racing the assertion: the I/O thread never writes `m_primedReport`.

| Step | Command | EXIT | Result |
|---|---|---|---|
| RED build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-01-red.log 2>&1` | 0 | built |
| RED test | `ctest -R LinkAudioStreamTest --output-on-failure > logs/test-01-red-all.log 2>&1` (from `build/tests`) | **8** | `FAIL! reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod — Actual (stream.report().primed): 1, Expected (false): 0` at `LinkAudioStreamTestParts2.h:202`; all 29 other cases PASS |
| GREEN build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-02-green.log 2>&1` | 0 | built |
| GREEN test | `ctest -R LinkAudioStreamTest --output-on-failure > logs/test-02-green-all.log 2>&1` | **0** | `100% tests passed out of 1` |
| GREEN single | `./LinkAudioStreamTest reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod > logs/test-03-green-single.log 2>&1` | **0** | `PASS` for the new case |
| zene build | `cmake --build build --target zene -j4 > logs/build-03-zene.log 2>&1` | 0 | built |
| 4b reverse | `git diff -- src/core/LinkAudioStream.cpp src/core/LinkAudioSocket.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | only the test files remain modified |
| 4b RED build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-04-reversed.log 2>&1` | 0 | built |
| 4b RED test | `./LinkAudioStreamTest reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod > logs/test-04-reversed-single.log 2>&1` | **1** | same FAIL at `LinkAudioStreamTestParts2.h:202`, `primed: 1` |
| 4b re-apply | `git apply logs/fix.patch` | 0 | fix restored |
| 4b GREEN build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-05-restored.log 2>&1` | 0 | built |
| 4b GREEN test | `./LinkAudioStreamTest reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod > logs/test-05-restored-single.log 2>&1` | **0** | `PASS` |
| final zene build | `cmake --build build --target zene -j4 > logs/build-06-zene-final.log 2>&1` | 0 | built |
| final family | `ctest -R LinkAudioStreamTest --output-on-failure > logs/test-06-final-family.log 2>&1` | **0** | `100% tests passed out of 1` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/feature-check-01.log 2>&1` | **0** | every row PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length) |

## Test matrix

| Path | Case | Result |
|---|---|---|
| normal | primed stream re-primes after reconfigure and after disable+enable (`writeRx` + `process()`) | PASS (`test-03-green-single.log`, `test-06-final-family.log`) |
| normal | empty period after reconfigure stays unprimed; underrun behaviour unchanged | PASS (new test; existing `anUnderrunDiscardsTheStalePartialFrames`) |
| failure | refused `configure()` changes nothing, including the primed flag | PASS (existing `refusalsChangeNothing`, family run) |
| exhaustion | no limit added; ring-full/overflow paths untouched | PASS (existing `ringKeepsOrderAcrossWrapAndRefusesOverflow`, `droppedGapSilenceIsCountedAsAnOverrun`) |
| reconfiguration | enable→enable, enable→disabled, enable→send-only all report `primed: false` before the next period; send-only stays false after a send period | PASS (new test; without the fix it fails at the first of these, `test-04-reversed-single.log`) |
| audio thread | only relaxed stores to the primed snapshot atomic; `m_primed` itself is never written off the audio thread (epoch path retained). The existing allocation-counting test still passes | PASS (`audioThreadAllocatesNothing` in family run) |
| platforms | no new API; the socket-file change is platform-neutral | PASS (`build-06-zene-final.log`, gates) |
| in-flight (round 2) | held priming period released after disable / after reconfigure must not resurrect `primed`; fresh period re-primes after reconfigure | PASS (`r2/logs/test-03-green-inflight.log`, `test-06-restored-family.log`); FAIL without the fix (`r2/logs/test-05-reversed-inflight.log`) |

Local TSan does not run on this box. Race reasoning (round 2 supersedes round 1 here): the
plain atomic-bool flag round 1 shipped could be re-published by a period already in flight
across a disable/reconfiguration — see the Round 2 section below. The fix tags the verdict
with its configuration epoch, so the argument no longer relies on store ordering at all.

## Round 2 — reviewer send-back: an in-flight period could resurrect primed

Round 1 cleared `m_primedReport` in `resetCounters()`/`stopLocked()`, but `tap()`
(`include/LinkAudioStream.h:238`, pre-round-2 numbering) lets a period that already started
run to completion, and its end-of-period store (`receivePeriod()`, formerly `:272`) could land
after the disable had returned — leaving the stopped stream reporting `primed: true`
indefinitely (no further period can clear it once `s_active`/`m_receiveOn` are off). Round 1's
report explicitly accepted that window as snapshot semantics; the reviewer correctly rejected
it, because for this flag the stale value is sticky, not transient.

Fix: the primed verdict now travels with its epoch in one atomic word,
`m_primedSnapshot = (epoch << 1) | primed` (`include/LinkAudioStream.h:353`,
`storePrimedReport()` at `src/core/LinkAudioStream.cpp:228`):

- `receivePeriod()` loads `epoch` once at entry (`:236` post-fix area) and every store in the
  period is tagged with that epoch (`:240,254,265,287,296`).
- `report()` (`src/core/LinkAudioStream.cpp:173-178`) shows `primed` only when the snapshot's
  epoch equals the current `m_epoch`; a late store from an old period therefore cannot
  resurrect the flag in any interleaving — no check-then-store window, no lock.
- `stopLocked()` bumps `m_epoch` before clearing (`src/core/LinkAudioSocket.cpp:262`), and
  `publish()` already bumps it (`LinkAudioStream.cpp:469` pre-round-2 numbering), so both a
  disable and a reconfiguration invalidate in-flight verdicts. `resetCounters()` and
  `onRateChanged()` store `false` tagged with the current epoch (`:479`, `:320`).
- Audio-thread cost unchanged in kind: one relaxed atomic store (plus, when the test seam is
  committed but off, one relaxed flag load in `waitAtReportHold()` — the same production-off
  pattern as the existing I/O-thread holds; no lock is taken then).

Controlled interleaving: a third hold on the existing seam class,
`LinkAudioStreamSeam::setReportHold`/`waitAtReportHold()` (committed separately first,
`276aab9fc2`, inert in production — existing synchronous test passes on it,
`r2/logs/test-01-seam-sync.log` EXIT 0), stops the audio thread inside `receivePeriod()` just
before the primed store. The two new slots hold a priming period there, land
`configure({})` (disable) resp. `configure(receiver(5))` (reconfigure) entirely inside the
window, release the hold, join the thread, and assert `report().primed == false` (and
`running` false resp. true, plus re-priming still works after reconfigure). A bounded
wait-for-counter (`waitForReportHolds`, `tests/src/core/LinkAudioStreamTestSupport.h`) mirrors
the existing `waitForSendHolds` pattern; an RAII guard releases and joins the held thread on
every exit path.

Round 2 commands (logs in `runs/new-p21-220.r2/logs`; `fix.patch` there is the product diff
against the seam commit, i.e. only the epoch-tagging change, which is why reversing it keeps
the seam and the test compilable):

| Step | Command | EXIT | Result |
|---|---|---|---|
| RED build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-02-red.log 2>&1` | 0 | built (seam + test, round-1 logic) |
| RED test | `./LinkAudioStreamTest anInFlightPeriodDoesNotRestorePrimedAfterDisable anInFlightPeriodDoesNotRestorePrimedAfterReconfigure > logs/test-02-red-inflight.log 2>&1` | **2** | both FAIL `primed: 1` at `LinkAudioStreamTestParts2.h:264` / `:296` — the held old period resurrects primed after the transition completes |
| GREEN build | `cmake --build build --target LinkAudioStreamTest -j4 > logs/build-03-green.log 2>&1` | 0 | built |
| GREEN test | `./LinkAudioStreamTest anInFlightPeriodDoesNotRestorePrimedAfterDisable anInFlightPeriodDoesNotRestorePrimedAfterReconfigure reconfigureAndDisableClearThePrimedReportBeforeTheNextPeriod > logs/test-03-green-inflight.log 2>&1` | **0** | all PASS |
| zene build | `cmake --build build --target zene -j4 > logs/build-04-zene.log 2>&1` | 0 | header changed; app rebuilt |
| GREEN family | `ctest -R LinkAudioStreamTest --output-on-failure > logs/test-04-green-family.log 2>&1` | **0** | `100% tests passed out of 1` |
| 4b reverse | `git diff -- include/LinkAudioStream.h src/core/LinkAudioStream.cpp src/core/LinkAudioSocket.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | only test files remain modified |
| 4b RED | build (`logs/build-05-reversed.log` EXIT 0) + `./LinkAudioStreamTest anInFlight…Disable anInFlight…Reconfigure > logs/test-05-reversed-inflight.log 2>&1` | **2** | both FAIL `primed: 1`, same lines :264/:296 |
| 4b restored | `git apply logs/fix.patch` EXIT 0; build `logs/build-06-restored.log` EXIT 0; `ctest -R LinkAudioStreamTest > logs/test-06-restored-family.log 2>&1` | **0** | family passes |
| gates | `python3 …/feature_check.py <worktree> > logs/feature-check-01.log 2>&1` | **0** | every row PASS |

Normal/failure/exhaustion paths are unchanged from round 1 and still pass in the family run;
the reconfigure slot additionally proves a fresh period re-primes the new configuration
(primed true again after fresh `writeRx` + `process()`).

## Self-check

- **Decision with evidence.** REAL: E2/E3/E4 above cite the exact pre-fix functions; the RED
  run shows `report().primed == 1` immediately after a successful reconfigure with the period
  counter already reset to 0 (`test-01-red-all.log`), which is the reported stale window.
- **Test fails without the fix, passes with it.** Round 1: RED binary EXIT 1
  (`r1/logs/test-04-reversed-single.log`), GREEN EXIT 0. Round 2 (in-flight slots): RED with the
  epoch-tagging reversed (`git apply -R r2/logs/fix.patch`) binary EXIT **2**, both slots FAIL
  with `primed: 1` (`r2/logs/test-05-reversed-inflight.log`); restored GREEN: single-binary
  EXIT 0 (`r2/logs/test-03-green-inflight.log`) and full family `ctest -R LinkAudioStreamTest`
  EXIT 0 (`r2/logs/test-06-restored-family.log`). No skip was added to any test; the one
  pre-existing `QSKIP` in `pcmStreamsWhileLinkSyncIsActive` is untouched.
- **The test is deterministic: no wall-clock timing, sleeps or races.** Synchronous cases prime
  through the existing seams (`enableReceiver`/`writeRx`) and direct `process()` calls. The
  round-2 in-flight cases use the `setReportHold` seam: the hold counter
  (`waitForReportHolds`, bounded wait-for-counter like the existing send/publish holds) proves
  the audio thread is parked before its primed store, the transition runs to completion on the
  test thread, then the hold is released and the thread is joined before any assertion on
  `report()`. No assertion depends on scheduling, the I/O thread, or elapsed time.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — the verdict is FIXED (REAL), with the
  pre-fix evidence in E2–E4 above and the RED run showing the stale `primed: 1`.
- **At the cause and complete.** The cause was the report copy not being reset where the
  stream is reset/stopped, and (round 2) not being epoch-validated against periods already in
  flight. Fixed by clearing in `resetCounters()`/`stopLocked()` and by tagging every verdict
  with its epoch in `m_primedSnapshot`, with `stopLocked()` bumping `m_epoch` so disable and
  reconfigure both invalidate in-flight verdicts (`report()` masks stale epochs in any store
  ordering). Every `m_primed = false` site stores through `storePrimedReport()`; the refusal
  path, which by contract changes nothing, is deliberately not cleared (no epoch bump on
  refusal, so a genuinely primed running stream stays primed).
- **No collateral damage.** Counters on disable are preserved exactly as before (only the
  primed flag changes); refusals are unchanged; no command, schema or snapshot changed, so
  the ControlCommandsSnapshot canary does not move; nothing persisted is touched, so old
  projects/saves load identically. No new limit or check was added.
- **Realtime / undo / commands.** Audio-thread additions are single relaxed atomic stores to
  `m_primedSnapshot` (and one relaxed flag load for the seam when it is off — the lock is only
  taken while a test holds it, the established seam pattern) — no allocation, lock, wait or log
  in production; `audioThreadAllocatesNothing` passes in the family run. No control command
  was added. Undo steps for `link.audio_set_enabled` still call `configure(before/requested)`
  as one honest step each way (`commandsAreRegisteredAndUndoable` passes).
- **Registration and gates.** Both changed product files are already registered
  (`tests/upstream-modifications.txt` entries for `src/core/LinkAudioStream.cpp` and the
  LinkAudioSocket split; test files in `tests/all-sources.txt`); `feature_check.py` EXIT 0
  with `fork-sources` and `all-sources-reproduce` PASS (`feature-check-01.log`). No new file
  was created, so no new registration line was needed.

## Other findings

- None. The remaining `m_primed = false` sites without an immediate report store were folded
  into this fix for consistency; no unrelated defect was noticed in the touched functions.
