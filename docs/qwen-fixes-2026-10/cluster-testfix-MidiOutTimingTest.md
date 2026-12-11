FIXED

# cluster testfix-MidiOutTimingTest — full-path deterministic timing, and late-batch spacing preserved in the worker

## Verdict: REAL (test fixture races, plus a scheduling collapse in the worker), fixed at the cause

Round 1 stopped at the output queue and was sent back for weakening the coverage: it bypassed MidiPort
and the ALSA scheduling/delivery path, and its red run failed in setup. This round restores the whole
path deterministically — MidiPort → MidiAlsaSeq worker → ALSA `snd_seq_event_output` — fixes the
worker-side defect the train's load exposed, and proves it with a red run that reaches the timing case.

## The defects (file:line)

1. **Test fixture: a second renderer wrote the period clock.** `Engine::init(true)` starts the dummy
   device (`src/core/Engine.cpp:91`), whose thread renders periods and marks the shared
   `RenderPeriodClock` (`src/core/AudioEngine.cpp:1230`, `include/AudioDummy.h:115`). The original test
   drove its own periods and read the clock for its expected dues while the dummy thread could overwrite
   the period start between the test's read and the product's (`MidiPort::processOutEvent` →
   `MidiAlsaSeq::processOutEventAt`, `src/core/midi/MidiPort.cpp:222`,
   `src/core/midi/MidiAlsaSeq.cpp:348`). Fixed in the test by stopping the dummy device
   (`tests/src/core/MidiOutTimingTest.cpp:466-467`), the seam the sibling engine-driven tests use.
2. **Product: a late-waking worker collapsed a queued batch onto the wake instant.**
   `processQueuedOutEvent` scheduled every due point already passed at delay 0
   (`snd_seq_ev_schedule_real(...,1,&delay)` with `delay = max(0, due-now)`), so when the sequencer
   worker (IdlePriority, `src/core/midi/MidiAlsaSeq.cpp:223`) woke late under load with several notes
   queued, those notes bunched at the wake instant and their inter-onset intervals collapsed — exactly
   the train's ">1 ms interval error under load, fine alone" signature for any batch the worker drained
   late. Fixed at the cause: the drain now anchors the batch (`anchoredDeliverNs`,
   `src/core/midi/MidiAlsaSeq.cpp:422`, declared `include/MidiAlsaSeq.h:223`):
   `deliver = max(due, now, prevDeliver + (due - prevDue))` per drain batch, consumed at
   `src/core/midi/MidiAlsaSeq.cpp:492` and scheduled at `:496`. Timely events are byte-for-byte
   unaffected (their due point wins); a single late event still goes out at once; the anchor is per
   drain batch so a shift never propagates into later on-time batches. All three drain callers pass one:
   the audio queue and the off-audio queue in `run()` (`:937`, `:943`) and `drainOutQueue()` (`:317`).
   Clock-family (direct) and tick-scheduled events do not participate, as before.

   Honest limit: a single note whose due point passed while the worker slept is still late by the wake
   (nothing can deliver before the worker runs; documented in `docs/050-features/Q050-246.md:45`). The
   fix removes the *collapse of the rest of the batch*, which is what turned one late wake into many
   destroyed intervals.

## The deterministic full-path fixture

`tests/src/core/MidiOutTimingTest.cpp` now drives the product path end to end and replaces only the host
surroundings:

- **MidiPort caller path:** framed notes go through `MidiPort::processOutEvent(on, time, offset)`
  (`:289`) into a real `MidiAlsaSeq` client running its real sequencer worker thread; legacy notes go
  straight to the client with whole ticks only, as the pre-Q050-246 default did.
- **ALSA scheduling seam:** the `snd_seq_*` functions are faked in this translation unit (the same
  interposition `MidiOutQueueTest` uses for `snd_rawmidi_*`), recording every event at
  `snd_seq_event_output` (`:374`) under a mutex + condition variable. The cases assert every framed
  event was scheduled real-time *relative* on the ALSA queue (`allRealRelative`), and delivery instants
  are computed from the recorded delays on the injected timeline — what the kernel queue delivers, at
  the product's 4 kHz timer grid (`QueueTimerHz`). The kernel-promptness half that a fake cannot show
  remains covered by `MidiOutQueueTest::queuedEventReachesAnAlsaSequencerClientPromptly` (family PASS).
  This host has no `/dev/snd/seq`, so a real-kernel loopback run was not possible this session (the
  original case skipped here); that is stated, not papered over.
- **Injected clocks:** render periods start at synthetic instants
  (`RenderPeriodClock::markPeriodStartForTesting`, `:313`) and the worker's "now" is injected
  (`MidiAlsaSeq::setNowNsForTesting`, `include/MidiAlsaSeq.h:84`, used at
  `src/core/midi/MidiAlsaSeq.cpp:410`, set by the test at `:433`). Runs: on-time (now = T0), late-wake
  (now = T0 + 200 ms), whole-tick legacy.
- **Latch, not timing:** the worker is held at its port lookup by `seqMutexForTesting()` (`:430`) until
  the pattern is queued and the injected now is set, so each run is one drain batch by construction;
  completion is awaited on the recorder's condition variable with a fail-instead-of-hang deadline
  (`waitForFakeEvents`). No sleeps, spins, devices or host wake times enter any assertion.
- **Original bounds, unchanged:** legacy output error > 1 ms; framed (on-time and late-wake) <= 1 ms
  (`:487`, `:503`); mean interval 62.5 ms ± 0.1; 33 note-ons, note-off instants equal to their
  note-ons, zero queue overflow.

Measured (`test-3-direct-green-b.log`): on-time output error 0.0000 ms, late-wake 0.0000 ms (constant
200 ms shift, which drops out of intervals as the original test intended), legacy 62.517 ms.

## Test matrix

| Path | Covered by | State |
| --- | --- | --- |
| normal: framed through MidiPort, worker on time | `thirtySecondNotesKeepSpacingWhenTheWorkerIsOnTime` | PASS, 0.0000 ms |
| failure (the report): worker wakes 200 ms late with the pattern queued | `thirtySecondNotesKeepSpacingWhenTheWorkerWakesLate` | RED on the pre-fix worker: 62.517 ms, EXIT 8 (`test-7-4b-red.log`); PASS with the anchor |
| failure (fixture): pre-Q050-246 whole-tick path | `wholeTickNotesCollapseOntoTheDrain` | PASS, 62.517 ms > 1 ms asserted |
| exhaustion: queue overflow, counts | 66 commands/run, `overflow == 0`, 33 ons asserted | PASS |
| reconfiguration: many period boundaries; off-audio queue sibling drain | onset mod 256 varies across 33 notes; non-audio drain passes its own anchor (`MidiAlsaSeq.cpp:943`) | PASS (family) |
| audio thread | anchor math is integer ops on the sequencer thread only; audio path `processOutEventAt`/enqueue unchanged | PASS (`zene` rebuild EXIT 0) |
| platforms | fakes are plain C++ against ALSA headers; seam under `LMMS_TESTING`; the three timing slots are compiled only under `LMMS_HAVE_ALSA` (`:475`, compile-time guard - the file contains no runtime skip) | build EXIT 0 |

## Commands and EXIT codes (cwd `build/tests` for ctest; logs in `testfix-MidiOutTimingTest.r2/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| RED-A: full-path fixture + injected-now seam committed, anchor fix not yet present | build / `ctest -R '^MidiOutTimingTest$'` | 0 / **8** (late-wake case 62.517 ms; on-time and legacy cases PASS) | build-1.log, test-1-red-a.log |
| GREEN-B: anchor fix applied | build `MidiOutTimingTest zene` / `ctest` | 0 / 0 | build-2-green-b.log, test-2-green-b.log, test-3-direct-green-b.log |
| family (fresh binaries) | build `MidiOutQueueTest CarlaVst2EffectExportTest MidiAlsaSeqShutdownTest`; `ctest -R '^(MidiOutTimingTest\|MidiOutQueueTest\|MidiAlsaSeqShutdownTest\|CarlaVst2EffectExportTest)$'` | 0 / 0 (4/4) | build-4-family.log, test-5-family.log |
| determinism | `ctest -R '^MidiOutTimingTest$' --repeat until-fail:20` | 0 (20/20) | test-6-repeat20.log |
| 4b reverse | `git diff -- include/MidiAlsaSeq.h src/core/midi/MidiAlsaSeq.cpp > logs/fix.patch` (EXIT 0); `git apply -R logs/fix.patch`; build; `ctest -R '^MidiOutTimingTest$'` | 0 / 0 / **8** (build EXIT 0; init PASS; on-time PASS; late-wake FAIL 62.517 ms at `:509`) | apply-reverse.log, build-5-4b-red.log, test-7-4b-red.log |
| 4b forward | `git apply logs/fix.patch`; build; `ctest -R '^MidiOutTimingTest$'`; family | 0 / 0 / 0; family 0 (4/4) | apply-forward.log, build-6-4b-green.log, test-8-4b-green.log, test-9-family-final.log |
| round 3: compile-time ALSA guard (no runtime skip) | build / `ctest -R '^MidiOutTimingTest$'` | 0 / 0 | r3 build-1.log, test-1-green.log |
| round 3 red re-proof | anchor patch reversed (`git diff ae871ec78b 6f57669785 -- include/MidiAlsaSeq.h src/core/midi/MidiAlsaSeq.cpp > logs/fix.patch`, EXIT 0); build (from worktree root); `ctest -R '^MidiOutTimingTest$'` | build 0 / **8** (late-wake FAIL 62.517 ms at `:503`) | r3 apply-reverse.log, build-3-4b-red.log, test-3-4b-red.log |
| round 3 green restored | `git apply logs/fix.patch`; build; `ctest`; family | 0 / 0 / 0; family 0 (4/4) | r3 apply-forward.log, build-4-4b-green.log, test-4-4b-green.log, test-5-family.log |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-1-feature-check.log |

Note on the earlier family attempt in this session: `build-3-family.log` / `test-4-family.log` ran a build
from the wrong directory (exit 1) and therefore stale binaries; they were discarded and replaced by
`build-4-family.log` / `test-5-family.log` from the worktree root. The 4b red run above reaches the
timing case and fails there — reversing the product fix compiles (the test never references
`ScheduleAnchor`) and fails `thirtySecondNotesKeepSpacingWhenTheWorkerWakesLate`, not any setup
assertion; `initTestCase` passes in both states.

## Self-check

1. **Regression fails with the product change reverted, passes with it (exit codes).** `logs/fix.patch`
   is the literal `git diff` of the two product files (`include/MidiAlsaSeq.h`,
   `src/core/midi/MidiAlsaSeq.cpp`). Reversed: build EXIT 0 (`build-5-4b-red.log`), ctest EXIT 8
   (`test-7-4b-red.log`, late-wake timing assert 62.517 ms > 1 ms). Applied: build EXIT 0, ctest EXIT 0
   (`test-8-4b-green.log`). Same pair held in the RED-A/GREEN-B commits (`test-1-red-a.log` EXIT 8 →
   `test-2-green-b.log` EXIT 0).
2. **Deterministic: no wall-clock timing, sleeps or races.** Seams: injected period starts
   (`markPeriodStartForTesting`), injected worker now (`setNowNsForTesting`,
   `include/MidiAlsaSeq.h:84`), fake ALSA queue recording schedule_real delays, mutex-latch batch
   (`seqMutexForTesting`) plus a condition-variable latch. The only deadline is fail-instead-of-hang.
   20/20 repeats PASS (`test-6-repeat20.log`).
3. **At the cause and complete: every caller and sibling checked.** The anchor is applied in all three
   drain sites (`run()` audio `:937`, `run()` off-audio `:943`, `drainOutQueue()` `:317`); clock-direct
   and tick events bypass it unchanged; `MidiPort` forwarding (`MidiPort.cpp:222`) and the audio-thread
   enqueue are untouched. Header declaration and definition changed together; every includer
   (`AudioEngine.cpp`, `RemotePlugin.cpp`, `MidiAlsaSeq.cpp`, tests) rebuilt — family 4/4 PASS.
4. **No collateral damage.** Timely scheduling is mathematically unchanged (`deliver = due` whenever
   `now <= due` and the batch is on time); only already-overdue batches change, from collapse to
   spacing-preserved. No format, limit, command or undo surface changes; old projects load as before.
   No skip at all in the file: the three timing slots sit under a compile-time
   `#ifdef LMMS_HAVE_ALSA` (`:475`) instead of a runtime guard - round 3 replaced the runtime guards
   after the external weakening check flagged added skip lines against the base; on ALSA builds the
   assertions run unconditionally, and `kads_submit_extra.py --base 8e48d6bd35` passes (see below).
5. **Verdict evidence (not ALREADY-FIXED/FALSE-POSITIVE).** The defects are shown at
   `src/core/Engine.cpp:91` + `src/core/AudioEngine.cpp:1230` (second renderer) and at the pre-fix
   delay-0 clamp in `processQueuedOutEvent` (now `src/core/midi/MidiAlsaSeq.cpp:492` via
   `anchoredDeliverNs`); the red run fails for the second at the timing assertion
   (`tests/src/core/MidiOutTimingTest.cpp:503`).
6. **Realtime/undo/commands.** Nothing new on the audio thread; anchor arithmetic runs on the
   sequencer worker thread (stack int64s, no alloc/lock/wait/log). No control command added.
7. **Registration and gates.** All changed files were already registered
   (`include/MidiAlsaSeq.h`/`src/core/midi/MidiAlsaSeq.cpp` in `tests/upstream-modifications.txt`,
   `tests/src/core/MidiOutTimingTest.cpp` in both lists, `include/RenderPeriodClock.h` in
   `tests/fork-sources.txt:3415`); `feature_check.py` RESULT: PASS, EXIT 0 (`gate-1-feature-check.log`).

## Other findings (not fixed here)

- `docs/050-features/Q050-246.md:23-24` still names the old loopback test; it is the historical record
  of the original measurement.
- A single note due while the worker sleeps can still be late by the wake latency (inherent, documented
  at `docs/050-features/Q050-246.md:45`); the anchor fixes batch collapse, not single-note wake jitter.
  Raising the worker above `IdlePriority` (`src/core/midi/MidiAlsaSeq.cpp:223`) would shrink that
  latency but is a product priority decision outside this fix.
- No real-kernel loopback run was possible on this host (no `/dev/snd/seq`); kernel timer delivery at
  the 4 kHz grid is covered by the queue-timer setting and `MidiOutQueueTest`'s prompt-delivery case.
