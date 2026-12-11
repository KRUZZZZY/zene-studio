FIXED

Cluster: testfix-TwoTrackRecordingHarness

## Verdict and decision

FIXED (round 2). The defect is in the test harness pacing, not in the product.
The product's drop-newest ring overflow is specified behaviour
(`include/RecordRingBuffer.h:101-117`, `docs/specs/SPEC-two-track-recording.md`
§3.3/§4.4); the harness converted any scheduling stall into a burst that
overflowed it, failing in the loaded promoting bar while passing alone.

Round 1 latched the producer per-block on recording. Review correctly
rejected it on three grounds, each addressed here:

1. **test-proves-nothing:** r1 passed with the harness change reversed because
   the stall was external (SIGSTOP). Now the registered test drives the stall
   itself: Phase A parks both writers at a new `LMMS_TESTING` gate
   (`TrackRecorder::pauseWritersForTesting/releaseWritersForTesting/
   parkWhileWritersHeldForTesting`, `include/TrackRecorder.h`,
   `src/core/audio/TrackRecorder.cpp`) after a drain latch (writers caught
   up, `recorded==pushed`), then pushes under a bounded-lead producer driven
   by an injected virtual device schedule (`DeviceSchedule`, 2 s virtual
   stall at block 96). Burst pacing (the original defect) overflows the
   parked ring deterministically: mutation run EXIT=1, overflow=512,
   12 checks failed (`logs/test-15-red-v3.log`). Healthy: lead 16896 ≤
   16384+512, overflow 0, all samples exact.
2. **weakened-check:** r1's per-block recording latch removed independent
   producer pressure. Phase B keeps it: writers free, producer at device
   rate (virtual schedule, no wall clock) with 16384-frame lead (32 blocks
   in flight per route, quarter ring) — plus recorded-but-not-journalled lag
   sampled > 0 (8192 observed), proving no serialisation on commits. All
   exact assertions unchanged (header, counts, per-sample ≤½ LSB, FNV digest).
3. **crash-or-data-loss:** r1 hung under write failure (`ulimit -f 16` →
   timeout 124) because `recorded` never reaches `pushed` after failed
   writes. Now the drain latch, both lead loops, and the post-loop release
   all break on `writeErrorCount()>0`/overflow and release the gate, so the
   capture terminates as reported failures: same `ulimit` command → EXIT=1,
   `RESULT: FAIL - 23 check(s) failed`, no hang (`logs/writeerr-6.log`;
   r1 behaviour reproduced this session at EXIT=124 before the fix).

Product change is test-seam-only (`LMMS_TESTING`-gated, mirroring
`failNextWriterThreadStartForTesting`); shipping code paths unchanged
(`park...` extracted to keep `writerLoop` CCN ≤ 10 — gate initially flagged
CCN 11, fixed). No commands, no undo surface, nothing new on the audio thread.

## Self-check

- FAILS without fix / PASSES with it: wall-clock burst mutation in Phase A
  (writers parked, gate released only after burst) → EXIT=1 overflow=512
  (`logs/test-15-red-v3.log`); healthy → EXIT=0 (`logs/test-20-final-green.log`).
  Whole-patch reversal (`git apply -R fix.patch`, the reviewer's procedure):
  reverted harness passes alone (expected — it contains no stall driver),
  restored passes; the *pacing* reversal that matters is the burst mutation
  above, which is the original defect reintroduced inside the new scenario.
- Deterministic: injected virtual clock + writer gate latch + drain latch on
  recorder atomics. No wall-clock sleeps in capture paths (the only sleep is
  the writer gate's 1 ms park poll, the same idiom as the writer's existing
  2 ms idle sleep). 12/12 parallel EXIT=0. TSan does not run on this box.
- Cause complete: checked siblings — unavailable-route section unchanged;
  `verifyTrack` drains via `disarmAll` before counting (Phase A verification
  initially raced writers: recorded=81920/98304, fixed by disarm-first);
  `RecordingCrashLossTest` already uses recording latch (different contract:
  crash-loss bound, not overflow). `writerLoop` gate extracted to helper for
  CCN; `#endif // LMMS_TESTING` form satisfies check-namespace gate.
- No collateral: shipping behaviour byte-identical (gate compiled only under
  `LMMS_TESTING`, defined for `lmmsobjs`+tests). Old saves unaffected (no
  format change). Family 8/8 EXIT=0 (`logs/test-17-family2.log`).
- Gates: `feature_check.py` EXIT=0 PASS all 8 (`logs/gates-4.log`) after
  CCN + namespace fixes (initial FAILs recorded in `logs/gates-1.log`,
  `logs/gates-2.log`).

## Commands run (r2 logs)

- Normal: `ctest -R TwoTrackRecordingHarness` EXIT=0 (`logs/test-20-final-green.log`)
- RED mutation (burst pacing): EXIT=1 overflow=512 (`logs/test-15-red-v3.log`)
- Write-error: `trap "" XFSZ; ulimit -f 16; timeout 30s build/tests/TwoTrackRecordingHarness` EXIT=1 (`logs/writeerr-6.log`); r1 under same: EXIT=124 (reproduced at session start)
- Family (8 tests incl. zene rebuild): EXIT=0 (`logs/test-17-family2.log`)
- 4b: `git diff > fix.patch`/`git apply -R` EXIT=0, rebuild EXIT=0, reverted direct EXIT=0 (no stall driver); `git apply` EXIT=0, ctest EXIT=0 (`logs/test-19-restored.log`)
- Gates EXIT=0 (`logs/gates-4.log`)
