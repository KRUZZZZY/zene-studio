FIXED

# cluster new-p9-476 — seeking computed elapsed time as if the tempo were constant

`setTicks()` set the timeline's elapsed seconds to
`ticks * Engine::framesPerTick() / Engine::audioEngine()->outputSampleRate()`: ONE
frames-per-tick rate applied to the whole song. With an ACTIVE tempo map that is not the
time the map's own integration gives, so a seek past a tempo change reported the wrong
play time. Measured without the round-1 fix: a map of 240 bpm from tick 0 and 120 bpm from
bar 16 (tick 3072), seek to 4608 — the map says 32 s, the old code said 48 s.

Round 2 addresses the two points the review sent back on top of that commit:

| send-back | where it lives now |
|---|---|
| playback advancement did not integrate a tempo change crossed within a block (`src/core/Song.cpp:505` picks the rate, `:600` advanced with it) | `Timeline::incrementTicks()` → `advancedElapsedSeconds()` takes the map's value at the tick the advance reached (`include/Timeline.h:66-76`, `src/core/Timeline.cpp:93-101`), regression `AdvanceElapsedSecondsCrossATempoChange` |
| a seek whose three bounded pin attempts all lost stored the single-rate value (`include/TempoMap.h:355`, old `src/core/Timeline.cpp:61,69`) | `mappedSecondsAt()` (`src/core/Timeline.cpp:46-82`) falls back to ONE `snapshot()` copy, which cannot fail, so the answer stays map-derived; regression `SeekElapsedSecondsSurviveAnExhaustedPin` |

Logs quoted below are files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-476.r2/logs`.

## 1. Verdict: REAL

- The contract the timeline broke is written beside the value it feeds:
  `include/Song.h:238-243`, `getMilliseconds(PlayMode)` — *"attempts to give the correct
  value even despite mid-song tempo changes"* — returns
  `1000 * getTimeline(playMode).getElapsedSeconds()`. The elapsed seconds are therefore
  the number that has to integrate the map.
- The engine's one tick→seconds conversion is `Song::secondsAtTick()`
  (`src/core/Song.cpp:1536-1539`) → `TempoMap::secondsAtTick()`
  (`src/core/TempoMap.cpp:248-272`), which walks the map's tempo segments through
  `segmentSeconds()`; `docs/TEMPO-MAP.md:3-4` names it as that conversion.
- The two already disagreed on the same tick: `transport.tempo_map_get`
  (`src/core/ControlCommandsTransportMap.cpp:140`) answers `seconds_at_position` through
  `song->secondsAtTick(position)`, while the timeline kept its own constant-rate number.

## 2. What the timeline computes now

Three functions, all in `src/core/Timeline.cpp`:

- `mappedSecondsAt(ticks, &seconds)` (`:46-82`) — the map's answer when the song carries an
  ACTIVE, non-empty map; false otherwise. It reads the PUBLISHED map, never the control
  thread's authoritative `map()`, because it runs on threads that are not the control
  thread: the RENDER thread (`Song::process` advances the timeline, and `Song::enforceLoop`
  wraps the loop there, `src/core/Song.cpp:704-720`) and the Ableton Link follower's own
  thread (`src/core/LinkAudioFollower.cpp:85-91`). Two realtime-safe reads, in order:
  `withRealtimeMap()` (pin, three bounded attempts, no allocation/lock/wait) and, when all
  three attempts lose to a publication, ONE `snapshot()` copy (`include/TempoMap.h:339-347`,
  "exactly one copy attempt, no retry, no wait", a fixed 128-event value type — no heap).
- `elapsedSecondsFor(ticks)` (`:86-91`) — `setTicks()`: the map's value, else the old
  single-rate expression (`singleRateSeconds()`, `:41-44`), bit for bit.
- `advancedElapsedSeconds(increment)` (`:93-101`) — `incrementTicks()`: the map's value at
  the tick the advance reached (so a change crossed by the advance is integrated), else the
  old `m_elapsedSeconds + increment * framesPerTick / rate`, unchanged.

The tick/frame RATE is still chosen once per block by `Song::followTempoMap()`
(`src/core/Song.cpp:1544-1584` → `Engine::updateFramesPerTickForTempo`,
`src/core/Engine.cpp:161-168`). That is the engine's documented block granularity for
rendering (`TempoMap::framesPerTickAtTick()`, which samples a ramp at the block's tick), and
moving it would retime rendered audio and every byte-identical render. The elapsed TIME no
longer inherits that granularity: it is the map's value at every seek and at every advance.

## 3. The regression tests

`tests/src/core/TimelineTest.cpp` — the existing file for the area (helpers at 37-90, cases
at 177-348):

| case | what it pins |
|---|---|
| `SeekElapsedSecondsFollowTheTempoMap` | 1536 ticks under the map's 240 bpm → 8 s (one rate says 16 s); 4608 ticks → 32 s, equal to `song->secondsAtTick(4608)` (one rate says 48 s) |
| `SeekElapsedSecondsWithoutAnActiveMapAreUnchanged` | no map, and an authored-but-inactive map, give the old single-rate value exactly |
| `SeekElapsedSecondsFollowAMapEdit` | a retimed map is read again (80 s), and clearing the map hands the old arithmetic back |
| `AdvanceElapsedSecondsCrossATempoChange` (round 2) | one advance of 200 ticks from 1400 crosses the 1536 change: 16.333333333333332 s, the map's value, where the single rate accumulates 16.666666587193809 s; and the accumulation stays on the map across further advances |
| `SeekElapsedSecondsSurviveAnExhaustedPin` (round 2) | with the pin probe publishing between every pin and its re-check (so `withRealtimeMap()` returns false, asserted), a seek AND an advance still give 32 s, the map's value, not the single rate's 48 s |

The mapped cases also assert that the single rate disagrees with the expected value, so they
cannot pass by accident; the no-map case asserts exact equality with that single rate, which
is the collateral-damage claim.

Determinism: the tempo map, the global tempo and the sample rate are injected values; the
exhaustion case drives the publisher's own seam (`setPinProbeForTest`,
`include/TempoMap.h:377-378`) with a probe that publishes an unchanged map, so every attempt
is guaranteed to lose — no clock, no sleep, no second thread, no ordering assumption.

One case that still cannot run here: an `AllocationProbe` assertion (zero allocations across
the seek/advance) is impossible in this lane, because the probe is linked by a CMake
configure-time scan of each test's source and the build guard refuses to configure the lane
tree — `cmake -S . -B build` → `CONFIGURE_EXIT=97`, *"bunny-guard: configuring is the
parent's job"* (`r1 logs/configure-1.log`), and the build with the include failed to link
(`undefined reference to lmms::test::tlCountAllocations`, `r1 logs/build-1-red.log`,
`BUILD_EXIT=2`). The realtime constraint is covered by the reading in section 5.

## 4. Commands and exit codes

Round 2 (this session, `new-p9-476.r2/logs`):

```
# RED: the two new cases, product code still at the round-1 commit
cmake --build build --target TimelineTest -j4              → BUILD_EXIT=0  (build-1-red.log)
ctest -R '^TimelineTest$' --output-on-failure              → CTEST_EXIT=8  (test-1-red.log)
    FAIL! AdvanceElapsedSecondsCrossATempoChange() ... (got 16.666666587193809 s, expected 16.333333333333332 s)
    FAIL! SeekElapsedSecondsSurviveAnExhaustedPin() ... (got 48 s, expected 32 s)
    Totals: 12 passed, 2 failed

# GREEN: the fix in place
cmake --build build --target zene TimelineTest TempoMapTest TempoMapPersistenceTest \
      ControlTempoMapCommandsTest FreezeRegionRepairTest -j4 → BUILD_EXIT=0  (build-2-green.log)
ctest -R '^(TimelineTest|TempoMapTest|TempoMapPersistenceTest|ControlTempoMapCommandsTest|FreezeRegionRepairTest)$' \
      --output-on-failure                                  → CTEST_EXIT=0  (test-2-green.log)
    5/5 tests passed, 100%

# 4b: product hunks reversed
git diff -- include/Timeline.h src/core/Timeline.cpp > …/logs/fix.patch  → PATCH_EXIT=0 (120 lines)
git apply -R …/logs/fix.patch                              → APPLY_REVERSE_EXIT=0 (apply-reverse.log)
cmake --build build --target TimelineTest -j4              → BUILD_EXIT=0  (build-3-red.log)
ctest -R '^TimelineTest$' --output-on-failure              → CTEST_EXIT=8  (test-3-red.log)
    FAIL! AdvanceElapsedSecondsCrossATempoChange() ... (got 16.666666587193809 s, expected 16.333333333333332 s)
    FAIL! SeekElapsedSecondsSurviveAnExhaustedPin() ... (got 48 s, expected 32 s)
    Totals: 12 passed, 2 failed

# 4b: restored
git apply …/logs/fix.patch                                 → APPLY_FORWARD_EXIT=0 (apply-forward.log)
cmake --build build --target zene TimelineTest TempoMapTest TempoMapPersistenceTest \
      ControlTempoMapCommandsTest FreezeRegionRepairTest -j4 → BUILD_EXIT=0  (build-4-green.log)
ctest -R '^(TimelineTest|TempoMapTest|TempoMapPersistenceTest|ControlTempoMapCommandsTest|FreezeRegionRepairTest)$' \
      --output-on-failure                                  → CTEST_EXIT=0  (test-4-green.log)
    5/5 tests passed, 100%

# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> → GATES_EXIT=0 (gates-1.log)
    PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
         no-tautology / doc-figures; PASS complexity, file-length ("no new item in your files")
```

Round 1 (kept for the seek defect, `new-p9-476.r1/logs`): test alone → `CTEST_EXIT=8`
(16 s vs 8 s; 48 s vs 32 s, `test-2-red.log`); fix in place → `CTEST_EXIT=0`
(`test-3-green.log`); reversed → `CTEST_EXIT=8` (`test-4-red-4b.log`); re-applied →
`CTEST_EXIT=0` (`test-5-green-4b.log`); `feature_check.py` → `GATES_EXIT=0`
(`gates-1.log`).

A full `cmake --build build -j4` is refused in a lane: *"bunny-guard: build a named
target … (full builds are the parent's job)"* → `BUILD_EXIT=97` (r1
`logs/build-5-green-all.log`). Every target named above — `zene` and the five test
binaries in the `ctest -R` family that include `include/Timeline.h` — was rebuilt after the
header change; the remaining test targets are the parent's build.

## 5. Realtime, undo and commands

The two new calls sit on paths that run on the render thread: `setTicks()` (a loop wrap
through `Song::enforceLoop`) and `incrementTicks()` (`src/core/Song.cpp:600`, once per block
that completes a tick). What they add there:

- no allocation and no free — the only state is stack locals and a lambda; the exhaustion
  fallback copies a fixed 128-event value type (`TempoMap`), which is a stack temporary;
- no lock and no wait — `withRealtimeMap()` (`include/TempoMap.h:355-371`) is an atomic pin
  with at most three attempts, and `snapshot()` (`:339-347`) is one copy attempt; the only
  waiting in that protocol is on the WRITER side (`publishRealtime()`, `:385-397`), which is
  the control thread;
- no logging, no I/O, no new signal — `setTicks()` and `incrementTicks()` already emitted
  `positionJumped` / `positionChanged` and still emit exactly those;
- `TempoMap::secondsAtTick()` walks at most `TempoMap::MaxEvents` (128) events of double
  arithmetic.

The race design is sound without TSan (which does not run on this box): the control thread
writes the authoritative map and publishes a copy; readers pin the published slot
atomically, and the stall-safe second read copies the published buffer under a reader count
the writer respects, so a reader never touches memory being written. A lost pin costs one
copy, never a wrong value.

Undo: nothing was added to the journal and no command was added or changed. Elapsed seconds
are not project state (`saveSettings`/`loadSettings`, `src/core/Timeline.cpp:181-221`, are
untouched), so undo stays one honest step and the `ControlCommandsSnapshot` canary does not
move.

## 6. Callers and siblings checked

`setTicks()` callers, all of which want the play time at the tick they jump to and all of
which therefore get the corrected value from the one changed body:
`src/gui/editors/TimeLineWidget.cpp:546,550`; `src/gui/editors/PianoRoll.cpp:910,1501,5059`;
`src/gui/editors/AutomationEditor.cpp:275,280,285`; `src/core/Song.cpp:719` (loop wrap,
render thread), `1286,1290,1297` (stop handling); `src/core/LinkAudioFollower.cpp:89`.

`incrementTicks()` has one caller, `src/core/Song.cpp:600` (the render thread), and one test
caller; both now integrate the map when it is active.

Siblings left consistent:
- `Timeline::getElapsedSeconds()` (`include/Timeline.h:133`) — unchanged;
  `Song::getMilliseconds()` and every consumer of it (`src/gui/widgets/TimeDisplayWidget.cpp:95`,
  `src/gui/shell/TransportReadouts.cpp:419`, `src/gui/WorkspaceWindows.cpp:204`, the Carla
  VST time info) now read the map-aware value, which is the point of the fix.
- `Song::secondsAtTick()` / `Song::tempoAtTick()` — unchanged; they now agree with the
  timeline instead of contradicting it.
- Other readers of the same publisher (`Track::playFrozenTake`, `Song::followTempoMap`) are
  untouched and keep their own exhausted-pin policy; `FreezeRegionRepairTest`, which drives
  that seam, passes (`test-2-green.log`, `test-4-green.log`).

## 7. Files changed

| file | why |
|---|---|
| `include/Timeline.h` | `setTicks()` and `incrementTicks()` take the tempo map's conversion; declare `elapsedSecondsFor()` and `advancedElapsedSeconds()` |
| `src/core/Timeline.cpp` | define both, over `mappedSecondsAt()` (published-map pin, one-copy exhaustion fallback) |
| `tests/src/core/TimelineTest.cpp` | the five regression cases and the pin probe |
| `tests/upstream-modifications.txt` | declares the inherited files this change touches |
| `docs/qwen-fixes-2026-10/cluster-new-p9-476.md` | this report |

## Self-check

**ASK 1 — the regression tests FAIL with the product change reverted and PASS with it.**
Round 2: `git apply -R logs/fix.patch` → `APPLY_REVERSE_EXIT=0`, rebuild `BUILD_EXIT=0`,
`ctest` → `CTEST_EXIT=8`, both new cases failed (16.666666587193809 s vs 16.333333333333332 s;
48 s vs 32 s) — `logs/test-3-red.log`; restored with `git apply logs/fix.patch` →
`APPLY_FORWARD_EXIT=0`, rebuild `BUILD_EXIT=0`, `ctest` → `CTEST_EXIT=0`, 5/5 —
`logs/test-4-green.log`. The same pair was seen before the fix was written
(`logs/test-1-red.log`, `CTEST_EXIT=8`). Round 1's seek pair is in section 4.

**ASK 2 — determinism.** Everything measured is injected: the global tempo
(`Song::setTempo(120)`), the map (`Song::tempoMap().edit()` with tempo events at tick 0 and
1536/3072), the seek and advance positions, and — for the exhaustion case — the publisher's
own pin probe, which publishes an unchanged map between every pin and its re-check so the
three attempts are guaranteed to lose. The expected values are exact arithmetic
(`TimePos::ticksToMilliseconds()` is `(ticks * 1250) / bpm`): 1536 at 120 plus 64 at 240 is
16.333333333333332 s, 3072 at 240 plus 1536 at 120 is 32.0 s. No wall-clock read, no sleep,
no second thread, no ordering assumption; the map is read through the same published slots
the render thread uses.

**ASK 3 — at the cause, complete.** Sections 2 and 6. The two expressions that were wrong are
the only ones changed — the seek's and the advance's — and both now go through the one
`mappedSecondsAt()` so they cannot drift apart. Every caller of `setTicks()` and
`incrementTicks()` was walked, and the other readers of the same publisher were checked and
left alone.

**ASK 4 — no collateral damage.** With no active map both functions return the old
arithmetic: `setTicks()` the same `ticks * framesPerTick / rate` expression, `incrementTicks()`
the same `m_elapsedSeconds + increment * framesPerTick / rate`, so
`SeekElapsedSecondsWithoutAnActiveMapAreUnchanged` and the pre-existing `ElapsedTimeTests`
(exact and millisecond-rounded respectively) still pass. No serialisation was touched, so old
projects load exactly as before and no new data is written. No limit or check was added, so no
other caller can be rejected by one. What does change — and is the fix — is the elapsed time
of a seek or an advance in a project that has an active tempo map.

**ASK 5 — ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED.

## Other findings

- `tests/src/core/TimelineTest.cpp`'s pre-existing `ElapsedTimeTests` still describes the old
  contract in its comments ("based on the current tempo" for a forced set) and compares at
  millisecond resolution. It passes unchanged and was left alone; its wording is now stale
  for the mapped case.
- The lane build guard refuses `cmake -S . -B build` and a target-less `cmake --build build`,
  so a change to a widely included header can only be rebuilt for named targets here
  (section 4).
- `Song::followTempoMap()` still samples the map's tempo once per block, so the tick/frame
  rate inside a block is the block-start rate. That is the engine's documented render
  granularity (ramps are sampled per block), and the elapsed time no longer depends on it;
  changing the rate mid-block would retime rendered audio and is out of this finding's scope.
