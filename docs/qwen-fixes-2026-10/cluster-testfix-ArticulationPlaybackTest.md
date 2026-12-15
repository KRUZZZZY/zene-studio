FIXED

# cluster testfix-ArticulationPlaybackTest

`train: test ArticulationPlaybackTest fails on the train branch` — the test is intermittently red on this
branch, and the cause is a data race in the test's own logging fixture, not in the engine: two deliveries
of one instrument run on two AudioEngine worker threads at once, and the fixture's event log gave both of
them the same slot, so one event was lost. A lost note-on is what
`everyStackedArpeggioStepFollowsItsArticulation` reports as a step with half a chord.

## Reproduction (this session)

`ArticulationPlaybackTest` passes on an idle box (`logs/test-1.log` `EXIT=0`; 20 repeats, all `EXIT=0`)
and fails under load: 7 of 40 back-to-back runs failed, every one in
`everyStackedArpeggioStepFollowsItsArticulation`, plus once in `aStackedChordFollowsItsArticulation`
(`logs/parallel-summary.log`: `ROUND 1 RUN 2`, `ROUND 1 RUN 5`, `ROUND 2 RUN 2`, `ROUND 2 RUN 7`,
`ROUND 4 RUN 5`, `ROUND 4 RUN 7`, `ROUND 4 RUN 8`, each `EXIT=1`).

Two symptoms, both a fixture readback:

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
67. A run that logs `k60 k67` for a step never logged the 64 delivery at all in a 7-step render.

## Why: the engine hands a chord's voices to the instrument concurrently

* `AudioEngine::renderStageInstruments` plays the period's play handles on the worker pool:
  `AudioEngineWorkerThread::fillJobQueue(m_playHandles)` (`src/core/AudioEngine.cpp:1113-1117`), and
  `startAndWaitForJobs` (`src/core/AudioEngineWorkerThread.cpp:405`) lets any awake worker take a job.
* Each note handle's play reaches `InstrumentTrack::sendNoteOn`, which hands the event to the instrument:
  `m_instrument->handleMidiEvent(MidiEvent(MidiNoteOn, ...))` (`src/tracks/InstrumentTrackNotes.cpp:321`,
  `:339`).
* So the two stacked children of one chord step, at the same frame offset, are two handles, two workers and
  two `handleMidiEvent` calls at the same time. Measured with a temporary `fprintf` in
  `NotePlayHandle::play` (reverted, never committed), `logs/probe-1.log`:

```
PROBE noteon key=67 origin=2 offset=87 tid=56701
PROBE noteon key=64 origin=2 offset=87 tid=46618
```

  Same offset 87, two thread ids: the chord's voices arrive concurrently.
* The fixture's log was not written for that. Before this fix it did `m_log[m_loggedEvents++] = {...}`
  and `++m_held` / `--m_held` on plain `int`s — a read-modify-write two threads can interleave (both read
  N, both write slot N, one overwrites the other) and a `++`/`--` that loses one of the pair. That is the
  lost `k64` and the `held == 1` above.

## Fix (at the cause, in the fixture the test measures with)

`tests/src/plugins/MpeTestConsumer.cpp`:

* `takeLogSlot()` (`:403-408`) reserves the slot as one atomic step, `m_loggedEvents.fetch_add(1)`, instead
  of reading the index and writing it back; `m_loggedEvents` is `std::atomic<int>` (`:411`).
* `countHeld()` (`:393-397`) counts with `m_held.fetch_add`/`fetch_sub`; `m_held` is `std::atomic<int>`
  (`:412`).
* `logEvent` (`:351-368`) decides the event first and only then takes a slot, so exactly the same event
  types consume slots as before (`default: return` — note-ons, program changes, controllers).
* The readback stops at the fixed array: `recordedEvents()` (`:372-375`) reads the index once and cuts it
  at `kLogCapacity`, and `saveSettings` (`:297-306`) / `logEvents()` (`:257`) use it. A reservation can run
  past the array under concurrency; the array cannot grow.
* `loadSettings` (`:307-314`) and the probe's `clearLog()` (`:258-262`) reset both counters with `store(0)`.
* Still allocation-free, lock-free and log-free on the audio path: two atomics, one atomic seam pointer and
  the existing fixed array.

`tests/src/plugins/MpeConsumerProbe.h:75-85` adds the seam the regression test drives: a `LogSeam` callback
(`:81`) the fixture runs between taking a slot and storing the event — the window in which a second
delivery is in flight — plus `logEvents()`/`clearLog()` (`:84-85`) so the test reads the log through the
probe instead of duplicating `saveState`. The seam is one-shot (the fixture clears it with `exchange` before
calling it) and `nullptr` unless a test installs one: one atomic swap per logged event.

Nothing in `src/` changed. The engine's parallel note delivery is by design (upstream LMMS renders play
handles on the worker pool); the fixture has to be safe for it.

## Regression test

`tests/src/core/MpePlaybackTest.cpp:460` `twoDeliveriesThatOverlapAreBothLogged` — single-threaded and
deterministic: it clears the fixture's log, installs the seam, delivers `k60`, and the seam delivers `k64`
from inside the first delivery's window. Both must be logged: `probe->logEvents() == "k60 k64"`. Against
the plain read-then-write index the second delivery takes slot 0 as well and is overwritten, so the log
reads `k60`. No threads, no sleeps, no timestamp, no wall clock.

It lives in `MpePlaybackTest.cpp` — the fixture's own test binary — because `ArticulationPlaybackTest.cpp`
sits at 499 of the 500-code-line ratchet (499 before this work too), so it has no room for a test; the
subject here is the fixture, and the fixture is that file's subject (it loads it, dynamic-casts it to
`ConsumerProbe` and reads it back, exactly as this test does). `ArticulationPlaybackTest.cpp` is unchanged
by this fix and stays green; the attack it detects is the one that file's
`everyStackedArpeggioStepFollowsItsArticulation` reports.

## Test matrix

| Path | Where |
| --- | --- |
| normal (in-order log, one delivery at a time) | every other slot of both binaries, still green: `MpePlaybackTest` 13 passed, `ArticulationPlaybackTest` 17 passed (`logs/green2-mpe-1.log`, `logs/green2-art-1.log`) |
| failure (two deliveries of one instrument overlap) | `twoDeliveriesThatOverlapAreBothLogged` — FAILED before, PASSES after |
| exhaustion (a reservation past the fixed array) | `recordedEvents()` cuts the count at `kLogCapacity` (`:372-375`); with the pre-check in `logEvent` a single-threaded stream never reserves past it, so this bound is defensive and has no deterministic test that reaches it (a test seam cannot force two threads past the pre-check) |
| reconfiguration (log reset between renders) | `clearLog()` in the new test and `loadSettings`' `clearlog` path, both `store(0)` |
| audio-thread constraints | atomics only; nothing allocated, locked, waited on or logged is added to `handleMidiEvent` |
| supported platforms | `<atomic>`/QString only, no Qt-6-only API; no new file (all three files were already in `tests/fork-sources.txt`); the fixture is not loaded in a Windows test host, as before (`MpePlaybackTest`'s existing `initTestCase` skip) |

## Commands and exit codes (logs in `~/.config/kads/zene/state/runs/testfix-ArticulationPlaybackTest.r1/logs`)

```
# reproduce
build/tests> for round in 1..5; for i in 1..8; ./ArticulationPlaybackTest       -> parallel-summary.log: 7 runs EXIT=1
# GREEN (fixed code, regression test in place)
cmake --build build --target MpePlaybackTest ArticulationPlaybackTest -j4       -> build-11-moved.log EXIT=0
cd build/tests && ctest -R "(Articulation|Mpe)PlaybackTest" --output-on-failure  -> test-10-moved.log EXIT=0
# 4b: the fix as a patch (logs/fix.patch), reverted, then re-applied
git apply -R .../logs/fix.patch                                                 -> APPLY_REVERSE_EXIT=0 (prove-revert.log)
cmake --build build --target MpePlaybackTest ArticulationPlaybackTest -j4       -> build-12-prove-red.log EXIT=0
cd build/tests && ctest -R MpePlaybackTest --output-on-failure                   -> test-11-prove-red.log EXIT=8
git apply .../logs/fix.patch                                                    -> APPLY_FORWARD_EXIT=0 (prove-revert.log)
cmake --build build --target MpePlaybackTest ArticulationPlaybackTest -j4       -> build-13-prove-green.log EXIT=0
cd build/tests && ctest -R "(Articulation|Mpe)PlaybackTest" --output-on-failure  -> test-12-prove-green.log EXIT=0
# stability
build/tests> for i in 1..20; ./MpePlaybackTest; ./ArticulationPlaybackTest       -> green2-repeat.log 40 x EXIT=0
# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>           -> feature-check.log EXIT=0 (RESULT: PASS)
```

The failure is load-dependent: the same binary passed 20 sequential runs before the fix and 24 more with
the temporary probe prints in place (the `fprintf` closes the window). The seam test does not depend on
that: it failed the fix's absence every time it ran (`test-11-prove-red.log` `EXIT=8`).

## No collateral damage

* Only test files changed: the fixture, its probe header, the fixture's test. No `src/` change, so no
  product behaviour, project format, undo step or control command moves.
* The log's content contract is unchanged: the same event types consume slots, and for a single-threaded
  stream the same `events`/`offsets`/`held` come out (both fixture-loading tests pass, including every
  articulation slot driven through `saveState`).
* The one new bound is a readback clamp at `kLogCapacity` (`:372-375`); `kLogCapacity` is unchanged (64)
  and the array is the only storage, so no caller that could read data before loses any.
* Registration: all three files are already in `tests/fork-sources.txt` (2776, 3245, 3246); no new file.

## Self-check

**The regression test FAILS with the fix reverted and PASSES with it (exit codes).**
`git apply -R logs/fix.patch` (the patch is the atomic conversion, nothing else) printed
`APPLY_REVERSE_EXIT=0` (`logs/prove-revert.log`), the rebuild `EXIT=0` (`logs/build-12-prove-red.log`) and
`ctest -R MpePlaybackTest` `EXIT=8` with `FAIL! MpePlaybackTest::twoDeliveriesThatOverlapAreBothLogged ...
Actual (probe->logEvents()): "k60" Expected: "k60 k64"` (`logs/test-11-prove-red.log`). `git apply
logs/fix.patch` printed `APPLY_FORWARD_EXIT=0`, the rebuild `EXIT=0` (`logs/build-13-prove-green.log`) and
`ctest -R "(Articulation|Mpe)PlaybackTest"` `EXIT=0` (`logs/test-12-prove-green.log`). The restored file was
compared with the tested copy (`diff -q` against `logs/green-copy.cpp`, identical).

**The test is deterministic: no wall-clock timing, sleeps or races.** The seam is
`testmpe::ConsumerProbe::setLogSeam` (`tests/src/plugins/MpeConsumerProbe.h:81-82`), called by
`takeLogSlot()` (`tests/src/plugins/MpeTestConsumer.cpp:403-408`) after the slot is taken and before the
event is stored, and cleared by the fixture before it runs (`exchange`), so the delivery it makes cannot
recurse. `twoDeliveriesThatOverlapAreBothLogged` (`MpePlaybackTest.cpp:460`) installs it, delivers `k60` on
its own thread and lets the seam deliver `k64`; both deliveries run on the test thread — no `std::thread`,
no sleep, no timeout, no timestamp, no wall clock — and the assertion is the log's content
(`probe->logEvents() == "k60 k64"`). The real concurrency the seam models was measured once outside the
test and that instrumentation was reverted (`logs/probe-1.log`: one offset, two thread ids).

**The fix is at the cause and complete.** Every read and write of the two shared counters is atomic: the
index `m_loggedEvents` (`MpeTestConsumer.cpp:411`) is reserved with `fetch_add` (`:405`), read in
`logEvent` (`:365`) and in `recordedEvents()` (`:374`), reset in `clearLog()` (`:260`) and `loadSettings`
(`:311-312`); `m_held` (`:412`) with `fetch_add`/`fetch_sub` (`:395-396`), read at `:305`, reset at `:261`
and `:312`. The readers of that state are the same functions that write it (`saveSettings`/`eventsText`/
`recordedEvents`, `clearLog`, `loadSettings`), all updated together. `ConsumerProbe` has exactly one
implementer (`MpeTestConsumer`, `:166`), so the three new pure virtuals are complete; both test binaries
that load the fixture were rebuilt and pass (`logs/test-12-prove-green.log`). The same window exists for
the probe's per-axis state (`record()`, `:416-422`); no test drives one channel from two threads at once,
so it is listed under Other findings rather than changed here (out of scope).

**No collateral damage.** No `src/` file changed, so no product behaviour, project format, undo step or
control command moves; the fixture is test-only and never installed (`tests/CMakeLists.txt` builds it from
`tests/`, not `plugins/`). The log's contract is unchanged — same event types consume slots (`default:
return`, `:363`), and a stream that never overlaps produces byte-identical `events`/`offsets`/`held`, which
is what all 17 `ArticulationPlaybackTest` slots and the rest of `MpePlaybackTest` assert (logs/green2-art-1.log, logs/green2-mpe-1.log). The readback clamp
(`recordedEvents`, `:372-375`) only shortens a count that could not exceed the array it indexes.

**ALREADY-FIXED / FALSE-POSITIVE:** not this verdict; the defect was real and is now fixed, with the
symptom reproduced on the unmodified branch (`logs/parallel-summary.log`, 7 of 40 runs `EXIT=1`).

## Other findings

* `src/core/AudioEngineProfiler.cpp:49` reads `m_periodTimer.elapsed()` (milliseconds) into a value named
  `m_lastPeriodMicros` and divides it by a period length in microseconds (`:52`), so `cpuLoad()` reads
  1000x low and `AudioEngine::criticalXRuns()` (`src/core/AudioEngine.cpp:817-821`) can never trip on it.
  Not touched here; it matters because `criticalXRuns()` disposes new play handles silently
  (`AudioEngine.cpp:1778-1790`).
* `MpeTestConsumer`'s per-axis probe state (`record()`, `MpeTestConsumer.cpp:416-422`) is written without
  atomics too. Every test that reads it drives one channel at a time, so it is not a defect today, but it
  is the same shape as the bug fixed here.
