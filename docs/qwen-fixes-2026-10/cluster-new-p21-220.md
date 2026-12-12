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
| audio thread | only relaxed stores to the existing atomic `m_primedReport`; `m_primed` itself is never written off the audio thread (epoch path retained). The existing allocation-counting test still passes | PASS (`audioThreadAllocatesNothing` in family run) |
| platforms | no new API; `std::atomic<bool>` member already existed; the socket-file change is platform-neutral | PASS (`build-06-zene-final.log`, gates) |

Local TSan does not run on this box. Race reasoning: every access to `m_primedReport` is a
relaxed atomic load/store (existing member, `include/LinkAudioStream.h:337`); `m_primed`
remains written only on the audio thread. One period already in flight on the audio thread
while the UI thread stops/reconfigures can still publish its end-of-period store afterwards —
the same already-accepted snapshot semantics as every other counter (documented at
`include/LinkAudioStream.h:155`); no new shared mutable state is introduced.

## Self-check

- **Decision with evidence.** REAL: E2/E3/E4 above cite the exact pre-fix functions; the RED
  run shows `report().primed == 1` immediately after a successful reconfigure with the period
  counter already reset to 0 (`test-01-red-all.log`), which is the reported stale window.
- **Test fails without the fix, passes with it.** RED (fix reversed, 4b): binary EXIT 1,
  `test-04-reversed-single.log`. GREEN (fix applied): binary EXIT 0,
  `test-05-restored-single.log`; full family `ctest -R LinkAudioStreamTest` EXIT 0,
  `test-06-final-family.log`. No skip was added to any test; the one pre-existing `QSKIP` in
  `pcmStreamsWhileLinkSyncIsActive` is untouched and not part of this change.
- **The test is deterministic: no wall-clock timing, sleeps or races.** It primes through the
  existing seams (`LinkAudioStreamTestAccess::enableReceiver`/`writeRx`) and direct `process()`
  calls on the test thread, then reads `report()` synchronously between `configure()` calls.
  `configure()` binds loopback port 0 exactly like the existing tests; the I/O thread it starts
  never writes `m_primedReport`, so no assertion depends on its scheduling. No `QSKIP` was added.
- **ALREADY-FIXED / FALSE-POSITIVE:** not applicable — the verdict is FIXED (REAL), with the
  pre-fix evidence in E2–E4 above and the RED run showing the stale `primed: 1`.
- **At the cause and complete.** The cause was the report copy not being reset where the
  stream is reset/stopped. Fixed in `resetCounters()` (reconfigure/publish) and
  `stopLocked()` (disable, failed-start, destructor), and paired with every audio-thread
  `m_primed = false` site so the report copy never lags a clearing by more than the
  documented snapshot semantics. The refusal path, which by contract changes nothing, is
  deliberately not cleared.
- **No collateral damage.** Counters on disable are preserved exactly as before (only the
  primed flag changes); refusals are unchanged; no command, schema or snapshot changed, so
  the ControlCommandsSnapshot canary does not move; nothing persisted is touched, so old
  projects/saves load identically. No new limit or check was added.
- **Realtime / undo / commands.** Audio-thread additions are single relaxed atomic stores to
  a pre-existing atomic — no allocation, lock, wait or log; `audioThreadAllocatesNothing`
  passes. No control command was added. Undo steps for `link.audio_set_enabled` still call
  `configure(before/requested)` as one honest step each way (`commandsAreRegisteredAndUndoable`
  passes).
- **Registration and gates.** Both changed product files are already registered
  (`tests/upstream-modifications.txt` entries for `src/core/LinkAudioStream.cpp` and the
  LinkAudioSocket split; test files in `tests/all-sources.txt`); `feature_check.py` EXIT 0
  with `fork-sources` and `all-sources-reproduce` PASS (`feature-check-01.log`). No new file
  was created, so no new registration line was needed.

## Other findings

- None. The remaining `m_primed = false` sites without an immediate report store were folded
  into this fix for consistency; no unrelated defect was noticed in the touched functions.
