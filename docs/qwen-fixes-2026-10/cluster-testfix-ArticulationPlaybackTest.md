FIXED

# cluster testfix-ArticulationPlaybackTest

`train: test ArticulationPlaybackTest fails on the train branch` — the test is intermittently red on this
branch, and the cause is a data race in the test's own logging fixture, not in the engine: two deliveries
of one instrument run on two AudioEngine worker threads at once, and the fixture's event log gave both of
them the same slot, so one event was lost. A lost note-on is what
`everyStackedArpeggioStepFollowsItsArticulation` reports as a step with half a chord.

## Reproduction (this session)

`ArticulationPlaybackTest` passes on an idle box (logs/test-1.log, `EXIT=0`; 20 repeats, all
`EXIT=0`) and fails under load: 7 of 40 back-to-back runs failed, every one of them in
`everyStackedArpeggioStepFollowsItsArticulation`, plus once in `aStackedChordFollowsItsArticulation`
(logs/parallel-summary.log, `ROUND 1 RUN 2 EXIT=1`, `ROUND 1 RUN 5 EXIT=1`, `ROUND 2 RUN 2 EXIT=1`,
`ROUND 2 RUN 7 EXIT=1`, `ROUND 4 RUN 5 EXIT=1`, `ROUND 4 RUN 7 EXIT=1`, `ROUND 4 RUN 8 EXIT=1`).

Two failures, both of them a fixture readback:

```
FAIL!  : ArticulationPlaybackTest::everyStackedArpeggioStepFollowsItsArticulation() 'isArticulatedMajorChord(heardGroup)' returned FALSE.
         (a step was heard as 'p7 c11=90 k25 k60 k67' in 'p7 c11=90 k25 k60 k64 k67 p7 c11=90 k25 k60 k67 ...')   (logs/par-1-2.log)
FAIL!  : ArticulationPlaybackTest::everyStackedArpeggioStepFollowsItsArticulation() Compared values are not the same
           Actual   (sounded.held): 1                                                                               (logs/par-4-5.log)
           Expected (0)           : 0
```

The chord on 60 is `Major` (0, 4, 7) and `MpeTestConsumer` is `Flag::IsMidiBased`
(`tests/src/plugins/MpeTestConsumer.cpp:170`), so `InstrumentFunctionNoteStacking::processNote`
(`src/core/InstrumentFunctions.cpp:232`, children at `:277`) skips the duplicate root and creates 64 and
67. A run that logs `k60 k67` for a step is missing the 64 delivery entirely — the whole 7-step render
never logged it.

## Why: the engine hands a chord's voices to the instrument concurrently

* `AudioEngine::renderStageInstruments` plays the period's play handles on the worker pool:
  `AudioEngineWorkerThread::fillJobQueue(m_playHandles)` (`src/core/AudioEngine.cpp:1113-1117`), and
  `startAndWaitForJobs` (`src/core/AudioEngineWorkerThread.cpp:405`) lets any awake worker take a job.
* Each note handle's play reaches `InstrumentTrack::sendNoteOn`, which hands the event to the instrument:
  `m_instrument->handleMidiEvent(MidiEvent(MidiNoteOn, ...))` (`src/tracks/InstrumentTrackNotes.cpp:321`,
  `:339`).
* So the two stacked children of one chord step, at the same frame offset, are two handles, two workers,
  and two `handleMidiEvent` calls at the same time. Measured with a temporary `fprintf` in
  `NotePlayHandle::play` (reverted, never committed), logs/probe-1.log:

```
PROBE noteon key=67 origin=2 offset=87 tid=56701
PROBE noteon key=64 origin=2 offset=87 tid=46618
```

  Same offset 87, two thread ids: the same chord's voices arrive concurrently.
* The fixture's log was not written for that. Before this fix it did
  `m_log[m_loggedEvents++] = {...}` and `++m_held` / `--m_held` on plain `int`s — a read-modify-write
  that two threads can interleave (both read N, both write slot N, one overwrites the other) and a
  `++`/`--` that loses one of the pair. That is exactly the lost `k64` and the `held == 1` above.

## Fix (at the cause, in the fixture the test measures with)

`tests/src/plugins/MpeTestConsumer.cpp`:

* `takeLogSlot()` (`:383-388`) reserves the slot as one atomic step, `m_loggedEvents.fetch_add(1)`, instead of
  reading the index and writing it back; `m_loggedEvents` is `std::atomic<int>` (`:391`).
* `countHeld()` (`:373-377`) counts with `m_held.fetch_add`/`fetch_sub`; `m_held` is `std::atomic<int>` (`:392`), the seam pointer `:393`.
* `logEvent` (`:353-370`) decides the event first and only then takes a slot, so exactly the same events
  consume slots as before (`default: return` — note-ons, program changes, controllers).
* `saveSettings` (`:294`) reads the index once and stops at `kLogCapacity`, because an atomic reservation
  can run past the array under concurrency; `loadSettings` (`:309-316`) resets both counters with
  `store(0)`.
* Still allocation-free, lock-free and log-free on the audio path: three atomics and the existing fixed
  array.

`tests/src/plugins/MpeConsumerProbe.h:69-76` adds the test seam the regression test drives: a
`LogSeam` callback the fixture runs between taking a slot and storing the event — the window in which a
second delivery is in flight. It is `nullptr` unless a test installs one (one atomic load per logged
event); `setLogSeam` is implemented at `MpeTestConsumer.cpp:256`.

Nothing in `src/` changed. The engine's parallel note delivery is by design (upstream LMMS renders play
handles on the worker pool); the fixture must be safe for it.

## Regression test

`tests/src/core/ArticulationPlaybackTest.cpp:615` `anOverlappingDeliveryIsNotLost` — single-threaded and
deterministic: it installs the seam, delivers `k60`, and the seam delivers `k64` from inside the first
delivery's window (`deliverOverlappingNote`, `:90`, one-shot). Both must be logged, `k60 k64`, two
offsets, `held == 2`. Against the plain read-then-write index the second delivery takes slot 0 as well
and is overwritten: the log reads `k60`. No threads, no sleeps, no wall clock.

`tests/src/core/ArticulationPlaybackTest.cpp:635` `theEventLogStopsAtItsCapacity` covers the exhaustion
path the fix touches: 200 deliveries into a 64-slot log keep a bounded, unchanged prefix, and the
readback cannot walk past the array. It passes before and after the fix; it is coverage for the clamp,
not the regression.

## Test matrix

| Path | Where |
| --- | --- |
| normal (in-order log, one delivery at a time) | the 14 existing tests in the file, all still green |
| failure (two deliveries of one instrument overlap) | `anOverlappingDeliveryIsNotLost` — FAILED before, PASSES after |
| exhaustion (more deliveries than slots) | `theEventLogStopsAtItsCapacity` |
| reconfiguration (log reset between renders) | `clearLog()` in every test, now `store(0)` on both counters |
| audio-thread constraints | atomics only; no allocation, lock, wait or log added to `handleMidiEvent` |
| supported platforms | `<atomic>` only, no Qt-6-only API, no new file (all three files were already registered in `tests/fork-sources.txt`); the fixture is not loaded on Windows, as before (`initTestCase`'s existing skip) |

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/testfix-ArticulationPlaybackTest.r1/logs`)

```
# reproduce
build/tests> for round in 1..5; for i in 1..8; ./ArticulationPlaybackTest      -> parallel-summary.log: 7 runs EXIT=1
# RED: seam + regression test, log still a plain int
cmake --build build --target ArticulationPlaybackTest -j4                      -> build-5-red.log EXIT=0
cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure         -> test-3-red.log EXIT=8
   FAIL! anOverlappingDeliveryIsNotLost  Actual (listened.events): "k60"  Expected: "k60 k64"
   FAIL! everyStackedArpeggioStepFollowsItsArticulation (the train's own symptom, same run)
# GREEN: atomic slot reservation
cmake --build build --target ArticulationPlaybackTest -j4                      -> build-6-green.log EXIT=0
cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure         -> test-4-green.log EXIT=0
# 4b: the fix as a patch, reverted and re-applied
git apply -R .../logs/fix.patch                                                -> APPLY_REVERSE_EXIT=0 (prove-revert.log)
cmake --build build --target ArticulationPlaybackTest -j4                      -> build-8-prove-red.log EXIT=0
cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure         -> test-7-prove-red.log EXIT=8
git apply .../logs/fix.patch                                                   -> APPLY_FORWARD_EXIT=0 (prove-revert.log)
cmake --build build --target ArticulationPlaybackTest -j4                      -> build-9-prove-green.log EXIT=0
cd build/tests && ctest -R ArticulationPlaybackTest --output-on-failure         -> test-8-prove-green.log EXIT=0
# family and stability
cmake --build build --target MpePlaybackTest -j4                               -> build-7-mpe.log EXIT=0
cd build/tests && ctest -R "(Articulation|Mpe)PlaybackTest" --output-on-failure -> test-6-family.log EXIT=0
build/tests> for i in 1..30; ./ArticulationPlaybackTest                         -> green-repeat.log 30 x EXIT=0
# final state of the committed tree
cmake --build build --target ArticulationPlaybackTest -j4                      -> build-10-final.log EXIT=0
cd build/tests && ctest -R "(Articulation|Mpe)PlaybackTest" --output-on-failure -> test-9-final-family.log EXIT=0
# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>          -> feature-check.log EXIT=0 (RESULT: PASS)
```

The failure is load-dependent: the same binary passed 20 sequential runs before the fix and 24 more with
the temporary probe prints in place (the `fprintf` closes the window). The seam test does not depend on
that: it fails the fix's absence every time (test-3-red.log, test-7-prove-red.log), single-threaded.

## No collateral damage

* Only test files changed: the fixture, its probe header, and the test. No `src/` change, so no product
  behaviour, project format, undo step or control command moves.
* The two tests that load the fixture (`ArticulationPlaybackTest`, `MpePlaybackTest`) both pass
  (test-9-final-family.log `EXIT=0`); the other 14 tests in the file are untouched and green.
* The log's content contract is unchanged: the same event types consume slots, in the same order for a
  single-threaded stream, with the same `events`/`offsets`/`held` attributes.
* Registration: all three files are already in `tests/fork-sources.txt` (2776, 3245, 3246); nothing new.

## Self-check

**The regression test FAILS with the fix reverted and PASSES with it (exit codes).** `git apply -R
logs/fix.patch` (the fix is that file's only content) printed `APPLY_REVERSE_EXIT=0`
(logs/prove-revert.log), the rebuild `EXIT=0` (logs/build-8-prove-red.log) and
`ctest -R ArticulationPlaybackTest` `EXIT=8` with `FAIL! ArticulationPlaybackTest::anOverlappingDeliveryIsNotLost
... Actual (listened.events): "k60" Expected: "k60 k64"` (logs/test-7-prove-red.log). `git apply
logs/fix.patch` printed `APPLY_FORWARD_EXIT=0`, the rebuild `EXIT=0` (logs/build-9-prove-green.log) and
the same ctest `EXIT=0` (logs/test-8-prove-green.log). The restored file was compared with the tested copy
(`diff -q`, identical). The same test failed on the RED build twice (logs/test-3-red.log `EXIT=8`,
logs/test-7-prove-red.log `EXIT=8`) and passed on every GREEN build (logs/test-4-green.log,
logs/test-8-prove-green.log, logs/test-9-final-family.log, all `EXIT=0`).

**The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
`testmpe::ConsumerProbe::setLogSeam` (`tests/src/plugins/MpeConsumerProbe.h:75-76`), called by
`takeLogSlot()` (`tests/src/plugins/MpeTestConsumer.cpp:383-388`) after the slot is taken and before the
event is stored. The test (`anOverlappingDeliveryIsNotLost`, `ArticulationPlaybackTest.cpp:615`) delivers
`k60` and the seam delivers `k64` from inside that window (`deliverOverlappingNote`, `:90-99`), one-shot so
it cannot recurse. Both deliveries run on the test's own thread: no `std::thread`, no sleep, no timeout, no
timestamp and no wall clock anywhere in the test; the assertion is on the log's content (`k60 k64`, two
offsets, `held == 2`). The real concurrency the seam models was measured once, outside the test, and that
instrumentation was reverted (logs/probe-1.log: the same offset 87 logged from two thread ids).

**The fix is at the cause and complete.** Every read and write of the two shared counters is atomic now:
the index `m_loggedEvents` (`MpeTestConsumer.cpp:391`) is reserved with `fetch_add` (`:385`) and read with
`load` (`:294`, `:367`); `m_held` (`:392`) with `fetch_add`/`fetch_sub` (`:375-376`) and `load` (`:307`);
the reset (`:313-314`) with `store`. The two readers of that state are the same function pair
(`saveSettings`/`loadSettings`), both updated. `ConsumerProbe` has exactly one implementer
(`MpeTestConsumer`, `:166`), so the new pure virtual is complete; the other test that loads the fixture,
`MpePlaybackTest`, passes (`logs/test-9-final-family.log EXIT=0`). The same window exists for the probe's
per-axis state (`record()`, `:396-402`), which no test drives from two threads at once; that is listed
under Other findings rather than changed here (out of scope).

**No collateral damage.** No `src/` file changed, so no product behaviour, project format, undo step or
control command moves; the fixture is test-only and never installed (`tests/CMakeLists.txt` builds it from
`tests/`, not `plugins/`). The log's contract is unchanged: the same event types consume slots (`default:
return`, `:365`), a single-threaded stream produces the same `events`/`offsets`/`held` as before (the 14
untouched tests in the file pass, `logs/test-9-final-family.log`). The one new bound — the readback stops
at `kLogCapacity` (`:294`) — can only shorten a readback that could already never exceed the fixed array
before the change (`kLogCapacity` is unchanged at 64, `:349`), so no caller that legitimately exceeded it
loses data.

**ALREADY-FIXED / FALSE-POSITIVE:** not this verdict; the defect was real and is now fixed, with the
symptom reproduced on the unmodified branch (logs/parallel-summary.log, 7 of 40 runs `EXIT=1`).

## Other findings

* `src/core/AudioEngineProfiler.cpp:49` reads `m_periodTimer.elapsed()` (milliseconds) into a value named
  `m_lastPeriodMicros` and divides it by a period length in microseconds (`:52`), so `cpuLoad()` reads
  1000x low and `AudioEngine::criticalXRuns()` (`src/core/AudioEngine.cpp:817-821`) cannot trip on it. Not
  touched here; it matters because `criticalXRuns()` silently disposes new play handles
  (`AudioEngine.cpp:1778-1790`).
* `MpeTestConsumer`'s per-axis probe state (`record()`, `MpeTestConsumer.cpp:396-402`) is written without
  atomics as well. Every test that reads it drives one channel at a time, so it is not a defect today, but
  it is the same shape as the bug fixed here.
