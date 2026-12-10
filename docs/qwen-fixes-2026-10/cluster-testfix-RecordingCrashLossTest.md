FIXED

Cluster: testfix-RecordingCrashLossTest

## Verdict and decision

FIXED. Two defects, in the test and (found by the redesigned test) in the product:

1. **The original test was wall-clock paced** (`sleep_until` on an accumulated deadline):
   after a scheduling stall it burst-pushed the stall's worth of audio, so the measured
   loss was the stall, not the recorder's lag — hence failing in the loaded promoting bar
   while passing alone. The bound itself is conditional on a healthy disk-writer
   (`include/RecordingJournal.h:28-38`), so no product change could make that pacing
   sound. (Round-1 attempt fixed only this, but latched the pusher on *commits*, which
   reset the journal lag to zero at every stage and made the loss assertion a consequence
   of the setup. That design is removed; see below.)
2. **Real product defect, found by the sustained redesign:** `TrackRecorder::commitTake()`
   advanced the journal high-water mark (`m_journalFrames`) and counted the commit
   *whether or not the journal file write succeeded* (`src/core/audio/TrackRecorder.cpp`,
   commitTake/writeJournal, pre-fix). One failed journal write (transient ENOSPC/EMFILE, a
   directory that stops accepting the side file) therefore left the on-disk journal stale
   while the writer believed it current, and the next journal update waited a whole fresh
   interval — the crash-recovery lag exceeds the stated bound by the frames pushed while
   the journal was stale, with an otherwise healthy writer. Fix: `writeJournal()` now
   returns success, and `commitTake()` advances `m_journalFrames` and counts the commit
   only on success (`src/core/audio/TrackRecorder.cpp:280-284,291-302`;
   `include/TrackRecorder.h:172-177,183-189`, declarations/docs changed together). The
   writer loop's existing condition (`recorded - journalled >= interval`,
   `src/core/audio/TrackRecorder.cpp:444-448`) then retries the commit after the next
   batch instead of after a fresh interval. Success-path behaviour is unchanged.

## The redesigned deterministic test

`tests/src/core/RecordingCrashLossTest.cpp`: the crash child pushes blocks one by one and
after each push waits **only until the writer has recorded that block**
(`framesRecorded == framesPushed`) — never for a commit. That latch is the deterministic
surrogate for the device clock: the pusher cannot burst ahead of the writer's recording
(the original flake), but recorded-but-not-journalled lag is entirely the writer's to
bound. After every block the child samples `pushed - journalledFrames()` and reports the
worst value outside the failure window; the parent asserts it stays within
`lossBoundFrames()` at the project's rate, plus the original final assertions (recovered
take loses at most the bound and under a second, libsndfile holds and reads every
recovered frame, pattern check). Because the ring publishes only whole 512-frame writes
(`include/RecordRingBuffer.h:111`) and the writer commits in program order, a healthy
writer's sampled lag is at most ~5120 frames (observed exactly 5120 in every sustained
row) — the 8896 assertion has margin, and it is *not* implied by the setup: the setup
bounds only pushed-minus-recorded (= 0 at sampling), never recorded-minus-journalled.

Two rows inject journal-write failures deterministically: for blocks 20–44 the child makes
the take directory read-only (the open WAV keeps appending; the journal's QSaveFile temp
can no longer be created), then restores it. The child verifies with a probe file that
the directory really refuses new files (exit 6 otherwise — a loud failure, never a silent
no-op, e.g. under root). One row is killed 2 blocks after the heal, before a fresh
interval could elapse; one sustains to 2.1 s after the heal.

Results on the old product (`logs/test-1-red-oldproduct.log`, EXIT=1): all sustained rows
pass (maxlag=5120), the killed-soon-after-heal row fails — captured=24064,
`journalled_internal=20480` (advanced despite failed writes), recovered=5120 (stale
journal file), **lost=18944 > bound 8896**. On the fixed product
(`logs/test-2-green.log`, EXIT=0): that row recovers=23040, lost=1024 (the retry lands on
the first post-heal batch); totals 13 passed, 0 failed.

## Negative controls (same regression test, old vs corrected behaviour)

- **Procedure 4b, product patch reversed/restored** (`logs/fix.patch` = diff of
  `src/core/audio/TrackRecorder.cpp` + `include/TrackRecorder.h` only):
  `git apply -R` → rebuild EXIT=0 → `ctest -R RecordingCrashLossTest` **EXIT=8**,
  lost=18944 (`logs/test-3-reverted-RED.log`) → `git apply` → rebuild EXIT=0 →
  same ctest command **EXIT=0** (`logs/test-4-restored-GREEN.log`). The test compiles and
  runs identically against both products (public API only); only the behaviour differs.
- **Mutation control for sustained lag** (temporary, reverted, not shipped): with the
  writer's commit call disabled, the *same* test fails every sustained row on the sampled
  lag assertion — journal lag accumulates to 10240 (20 blocks), 24576, 48640 and 101376
  frames (2.1 s row), EXIT=7 (`logs/test-5-mutation-nocommits.log`). This proves the
  sustained-capture assertions detect accumulated writer lag rather than following from
  the setup, addressing the round-1 send-back directly.

## Commands run (r2 logs folder; exits copied from the logs)

- `cmake --build build --target RecordingCrashLossTest -j4` (old product + new test) — EXIT=0 (`logs/build-1-red-oldproduct.log`)
- `./RecordingCrashLossTest` (old product) — **EXIT=1**, journal-failure row lost=18944 (`logs/test-1-red-oldproduct.log`)
- `cmake --build build --target RecordingCrashLossTest -j4` (product fix) — EXIT=0 (`logs/build-2-green.log`)
- `./RecordingCrashLossTest` (fixed) — EXIT=0, 13 passed (`logs/test-2-green.log`)
- `git diff -- src/core/audio/TrackRecorder.cpp include/TrackRecorder.h > logs/fix.patch` — EXIT=0; `git apply -R logs/fix.patch` — EXIT=0
- rebuild reverted — EXIT=0 (`logs/build-3-reverted.log`); `ctest -R RecordingCrashLossTest --output-on-failure` — **EXIT=8** (`logs/test-3-reverted-RED.log`)
- `git apply logs/fix.patch` — EXIT=0; rebuild — EXIT=0 (`logs/build-4-restored.log`); same ctest — EXIT=0 (`logs/test-4-restored-GREEN.log`)
- Mutation (commits disabled): rebuild EXIT=0 (`logs/build-5-mutation.log`); `./RecordingCrashLossTest` — EXIT=7, sustained lag to 101376 (`logs/test-5-mutation-nocommits.log`); mutation reverted by edit
- `cmake --build build --target RecordingCrashLossTest zene -j4` — EXIT=0 (`logs/build-6-restored-plus-zene.log`)
- 12 parallel instances of the fixed binary — all EXIT=0 (`logs/parallel-new-*.log`)
- Family rebuild (header changed; all includers) — EXIT=0 (`logs/build-7-family.log`); `ctest -R Recording --output-on-failure` — EXIT=0, 9/9 (`logs/test-6-family.log`)
- `python3 .../qwen/feature_check.py <worktree>` — EXIT=0, RESULT: PASS, all 8 gates PASS (`logs/gates-1.log`)

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it: same
  `ctest -R RecordingCrashLossTest --output-on-failure` command both ways — EXIT=8 with
  the fix patch reversed (lost=18944 > 8896 on the journal-failure row), EXIT=0 restored
  (lost=1024 on that row). Binary-level pair likewise EXIT=1 → EXIT=0
  (`logs/test-1-red-oldproduct.log`, `logs/test-2-green.log`).
- Deterministic: no wall-clock timing, sleeps or races in the test. Synchronisation is
  latches on the recorder's atomic counters (`framesRecorded == framesPushed` per block;
  no commit latch anywhere); failure injection is a filesystem permission toggle at exact
  block counts, probe-verified. The writer-loop invariant (recorded−journalled < interval
  + one batch, in writer program order) makes the healthy outcomes scheduler-independent;
  verified under 12-way parallel load (all EXIT=0). Local TSan does not run on this box;
  the only cross-thread state read is the existing atomics, unchanged in kind.
- Fix at the cause and complete: the cause was commitTake advancing the journal
  high-water on a failed write. Checked every caller/sibling of the changed functions:
  `writeJournal()` callers are `arm()` (ignores the result; its pre-existing
  journal-exists check still governs the no-journal path) and `commitTake()` (now gated);
  `journalledFrames()`'s only product reader is `ControlRecordingSupport.cpp:207`
  (`frames_journalled` — now truthful about the on-disk journal, same type/range);
  `commitCount()` is read by tests/logging only and now counts successful commits, as its
  header comment now states. `MultiTrackRecorder` and the recovery menu/control paths are
  untouched and covered by the family run (9/9 EXIT=0).
- No collateral damage: success-path journal/header/file contents are byte-identical to
  before (same write order, same values); only the failure path changes (retry next batch,
  high-water not advanced). Old projects/saves are unaffected (no format change; journal
  v2 untouched). The one behavioural cost is bounded to the failure case: while journal
  writes keep failing, the writer re-attempts header+sync per batch — already the degraded
  case, and it keeps the take's header current throughout.
- ALREADY-FIXED/FALSE-POSITIVE evidence (for the original wall-clock flake): the bound's
  healthy-writer condition at `include/RecordingJournal.h:28-38`; for the product defect
  the verdict is REAL, proven by the same-test failure above (lost=18944 with the fix
  reverted). Undo/commands/realtime: no commands added, no undo surface touched, nothing
  new on the audio thread (all changes are on the disk-writer thread); the allocation
  test still proves the audio-side entry point allocates nothing while commits happen.

## Other findings

- The read-only-directory failure injection assumes a non-root POSIX user (as in CI and
  this box, uid 1000); under root the probe check makes the child exit 6 and the row fail
  loudly rather than pass vacuously. The pre-existing Windows QSKIP for SIGKILL rows is
  unchanged and not added by this change.
