FIXED

# cluster new-p9-476 — seeking computed elapsed time as if the tempo were constant

`setTicks()` (`include/Timeline.h:57-64`) set the timeline's elapsed seconds to
`ticks * Engine::framesPerTick() / Engine::audioEngine()->outputSampleRate()`: ONE
frames-per-tick rate applied to the whole song. With an ACTIVE tempo map that is not the
time the map's own integration gives, so a seek past a tempo change reported the wrong
play time. Measured on the tree without the fix: a map of 240 bpm from tick 0 and 120 bpm
from bar 16 (tick 3072), seek to tick 4608 — the map says 32 s, the old code said 48 s
(`logs/test-2-red.log`, `logs/test-4-red-4b.log`).

Logs quoted below are files in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-476.r1/logs`.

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
- The finding's second half — "integrate map timing when advancing across blocks too" —
  is already the engine's behaviour and was deliberately not touched:
  `Song::followTempoMap()` runs at the top of every block (`src/core/Song.cpp:505`) and
  sets `Engine::updateFramesPerTickForTempo(bpm)` from the map at the current tick
  (`src/core/Song.cpp:1544-1584`, `src/core/Engine.cpp:161-168`), and
  `Timeline::incrementTicks()` (`include/Timeline.h:66-72`) advances by exactly that
  rate — the map's rate at the tick being advanced, at the block resolution
  `TempoMap::framesPerTickAtTick()` documents for ramps. Replacing that accumulation
  would retime playback and every render that today is byte-identical; it is not the
  defect and was left alone.

## 2. The fix

- `include/Timeline.h:61` — `setTicks()` now sets `m_elapsedSeconds = elapsedSecondsFor(ticks)`.
- `include/Timeline.h:145-152` — declares the private `elapsedSecondsFor(tick_t) const`.
- `src/core/Timeline.cpp:31-72` — defines it. The published tempo map is read through
  `TempoMapPublisher::withRealtimeMap()` (one bounded pin; no allocation, no lock, no
  wait) and `map.secondsAtTick(ticks, song->getTempo())` is the answer when the map is
  active and holds at least one event. Otherwise — no song, an empty map, or an authored
  but switched-off map — it returns `ticks * Engine::framesPerTick() /
  outputSampleRate()` (`singleRateSeconds()`), which is the old expression bit for bit,
  so every project that predates the tempo map keeps the value it has always had.

Why the pinned read rather than `song->tempoMap().map()`: `setTicks()` is reached from
the RENDER thread (`Song::enforceLoop()`, `src/core/Song.cpp:704-720`, called from
`Song::process`) and from the Ableton Link follower's own thread
(`src/core/LinkAudioFollower.cpp:85-91`), while `map()` is the control thread's value
being written (`include/TempoMap.h:331-333`). A read that loses all three pin attempts to
a publication falls back to the single-rate value instead of waiting for the writer.

## 3. The regression test

`tests/src/core/TimelineTest.cpp` — the existing file for the area (cases at lines
167-259, helpers at 37-80):

| case | what it pins |
|---|---|
| `SeekElapsedSecondsFollowTheTempoMap` | 1536 ticks under the map's 240 bpm → 8 s (one rate says 16 s); 4608 ticks → 32 s, equal to `song->secondsAtTick(4608)` (one rate says 48 s) |
| `SeekElapsedSecondsWithoutAnActiveMapAreUnchanged` | no map, and an authored-but-inactive map, give the old single-rate value exactly |
| `SeekElapsedSecondsFollowAMapEdit` | a retimed map is read again (80 s), and clearing the map hands the old arithmetic back |

The mapped cases also assert that the single rate disagrees with the expected value (16 s
and 48 s), so they cannot pass by accident; the no-map case asserts exact equality with
that single rate, which is the collateral-damage claim.

Determinism: the tempo map, the global tempo and the sample rate are injected values;
nothing reads the clock, sleeps or waits on another thread. The map is authored through
`Song::tempoMap().edit()`, which publishes to the same slots the render thread reads.

One case that could not run here: an `AllocationProbe` assertion (zero allocations and
frees across the seek) is impossible in this lane because the probe is linked by a CMake
configure-time scan of each test's source and the build guard refuses to configure the
lane tree — `cmake -S . -B build` → `CONFIGURE_EXIT=97` with *"bunny-guard: configuring is
the parent's job"* (`logs/configure-1.log`), and the build with the include fails to link
with `undefined reference to lmms::test::tlCountAllocations`
(`logs/build-1-red.log`, `BUILD_EXIT=2`). The audio-thread constraint is therefore
covered by the reading in section 5, not by a measurement, and that case was left out.

## 4. Commands and exit codes

```
# RED, the test alone (before any product change)
cmake --build build --target TimelineTest -j4        → BUILD_EXIT=0   (logs/build-2-red.log)
ctest -R '^TimelineTest$' --output-on-failure        → CTEST_EXIT=8   (logs/test-2-red.log)
    FAIL! SeekElapsedSecondsFollowTheTempoMap() ... (a seek inside the first segment: got 16 s, expected 8 s)
    FAIL! SeekElapsedSecondsFollowAMapEdit() ... (the authored map: got 48 s, expected 32 s)
    Totals: 10 passed, 2 failed

# GREEN, the fix in place
cmake --build build --target zene TimelineTest TempoMapTest TempoMapPersistenceTest \
      ControlTempoMapCommandsTest -j4                → BUILD_EXIT=0   (logs/build-3-green.log)
ctest -R '^(TimelineTest|TempoMapTest|TempoMapPersistenceTest|ControlTempoMapCommandsTest)$' \
      --output-on-failure                            → CTEST_EXIT=0   (logs/test-3-green.log)
    4/4 tests passed, 100%

# 4b, prove the test catches the bug: product hunks reversed
git diff -- include/Timeline.h src/core/Timeline.cpp > …/logs/fix.patch   → PATCH_EXIT=0 (92 lines)
git apply -R …/logs/fix.patch                        → APPLY_REVERSE_EXIT=0 (logs/apply-reverse.log)
cmake --build build --target TimelineTest -j4        → BUILD_EXIT=0   (logs/build-4-red-4b.log)
ctest -R '^TimelineTest$' --output-on-failure        → CTEST_EXIT=8   (logs/test-4-red-4b.log)
    FAIL! SeekElapsedSecondsFollowTheTempoMap() ... (got 16 s, expected 8 s)
    FAIL! SeekElapsedSecondsFollowAMapEdit() ... (got 48 s, expected 32 s)
    Totals: 10 passed, 2 failed

# 4b, restored
git apply …/logs/fix.patch                           → APPLY_FORWARD_EXIT=0 (logs/apply-forward.log)
cmake --build build --target zene TimelineTest TempoMapTest TempoMapPersistenceTest \
      ControlTempoMapCommandsTest -j4                → BUILD_EXIT=0   (logs/build-5-green-5b.log)
ctest -R '^(TimelineTest|TempoMapTest|TempoMapPersistenceTest|ControlTempoMapCommandsTest)$' \
      --output-on-failure                            → CTEST_EXIT=0   (logs/test-5-green-4b.log)
    4/4 tests passed, 100%

# final state of the tree the commit holds (the last edit was a comment in the test)
cmake --build build --target TimelineTest -j4        → BUILD_EXIT=0   (logs/build-6-final.log)
ctest -R '^TimelineTest$' --output-on-failure        → CTEST_EXIT=0   (logs/test-6-final.log)

# gates
python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> → GATES_EXIT=0 (logs/gates-1.log)
    PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
         no-tautology / doc-figures; PASS complexity, file-length ("no new item in your files")
```

A full `cmake --build build -j4` is refused in a lane: *"bunny-guard: build a named
target … (full builds are the parent's job)"* → `BUILD_EXIT=97`
(`logs/build-5-green-all.log`). Every target named above — `zene` and all four test
binaries in the `ctest -R` family that include `include/Timeline.h` — was rebuilt after
the header change; the remaining test targets are the parent's build.

## 5. Realtime, undo and commands

`setTicks()` is reached from the render thread (`Song::enforceLoop`, `Song.cpp:719`,
inside `Song::process`). What the fix adds there:

- no allocation and no free — the only state is stack locals and a lambda;
- no lock and no wait — `withRealtimeMap()` (`include/TempoMap.h:349-371`) is an atomic
  pin with at most three attempts; the only waiting in that protocol is on the WRITER
  side (`publishRealtime()`, line 385-397), which is the control thread;
- no logging, no I/O, no new signal — `setTicks()` already emitted `positionJumped` /
  `positionChanged` before this change and still emits exactly those;
- `TempoMap::secondsAtTick()` walks at most `TempoMap::MaxEvents` (128) events of double
  arithmetic.

The race design is sound without TSan (which does not run on this box): the control
thread writes the authoritative map and publishes a copy; readers pin the published slot
atomically and the writer waits for the idle slot, so a reader never touches memory being
written.

Undo: nothing was added to the journal and no command was added or changed. Elapsed
seconds are not project state (`saveSettings`/`loadSettings` in
`src/core/Timeline.cpp:152-193` are untouched), so undo stays one honest step and the
`ControlCommandsSnapshot` canary does not move.

## 6. Callers and siblings checked

`setTicks()` callers, all of which want the play time at the tick they jump to and all of
which therefore get the corrected value from the one changed body:
`src/gui/editors/TimeLineWidget.cpp:546,550`; `src/gui/editors/PianoRoll.cpp:910,1501,5059`;
`src/gui/editors/AutomationEditor.cpp:275,280,285`; `src/core/Song.cpp:719` (loop wrap,
render thread), `1286,1290,1297` (stop handling); `src/core/LinkAudioFollower.cpp:89`.

Siblings left consistent:
- `Timeline::incrementTicks()` — unchanged, already map-driven (section 1).
- `Timeline::getElapsedSeconds()` (`include/Timeline.h:129`) — unchanged;
  `Song::getMilliseconds()` and every consumer of it (`src/gui/widgets/TimeDisplayWidget.cpp:95`,
  `src/gui/shell/TransportReadouts.cpp:419`, `src/gui/WorkspaceWindows.cpp:204`, the Carla
  VST time info) now read the map-aware value, which is the point of the fix.
- `Song::secondsAtTick()` / `Song::tempoAtTick()` — unchanged; they now agree with the
  timeline instead of contradicting it.

## 7. Files changed

| file | why |
|---|---|
| `include/Timeline.h` | `setTicks()` takes the tempo map's conversion; declares `elapsedSecondsFor()` |
| `src/core/Timeline.cpp` | defines `elapsedSecondsFor()` (published-map pin, single-rate fallback) |
| `tests/src/core/TimelineTest.cpp` | the regression cases |
| `tests/upstream-modifications.txt` | declares the two inherited product files (both were already listed; one line each added for this change) |
| `docs/qwen-fixes-2026-10/cluster-new-p9-476.md` | this report |

## Self-check

**ASK 1 — the regression test FAILS with the product change reverted and PASSES with it.**
Reverted: `git apply -R logs/fix.patch` → `APPLY_REVERSE_EXIT=0`, rebuild
`BUILD_EXIT=0`, `ctest` → `CTEST_EXIT=8`, two cases failed (16 s vs 8 s; 48 s vs 32 s) —
`logs/test-4-red-4b.log`. Restored: `git apply logs/fix.patch` → `APPLY_FORWARD_EXIT=0`,
rebuild `BUILD_EXIT=0`, `ctest` → `CTEST_EXIT=0`, 4/4 — `logs/test-5-green-4b.log`. The
same pair was observed on the untouched tree before the fix shipped
(`logs/test-2-red.log`, `CTEST_EXIT=8`).

**ASK 2 — determinism.** The test injects everything it measures: the global tempo
(`Song::setTempo(120)`), the map (`Song::tempoMap().edit()` with tempo events at tick 0 and
3072), and the seek positions. The expectations are exact arithmetic
(`TimePos::ticksToMilliseconds()` is `(ticks * 1250) / bpm`): 1536 ticks at 240 bpm is
8.0 s, 3072 at 240 plus 1536 at 120 is 32.0 s, 3072 at 60 plus 1536 at 120 is 80.0 s. No
wall-clock read, no sleep, no second thread, no ordering assumption; the map is read
through the same published slot the render thread would pin.

**ASK 3 — at the cause, complete.** Section 1-2 and 6. The change is the one expression
that was wrong, at the function the finding names; every caller of `setTicks()` and every
sibling that produces elapsed seconds was walked (section 6) and stays consistent.

**ASK 4 — no collateral damage.** With no active map the value is the old expression bit
for bit, asserted by `SeekElapsedSecondsWithoutAnActiveMapAreUnchanged` (exact `==`, not a
fuzzy compare) for both "no map" and "authored but switched off". No serialisation was
touched, so old projects load exactly as before and no new data is written. No limit or
check was added, so no other caller can be rejected by one. What does change — and is the
fix — is the elapsed time of a seek in a project that has an active tempo map.

**ASK 5 — ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
FIXED.

## Other findings

- `tests/src/core/TimelineTest.cpp`'s existing `ElapsedTimeTests` still describes the old
  contract in its comments ("based on the current tempo" for a forced set) and compares
  at millisecond resolution. It passes unchanged and was left alone; its wording is now
  stale for the mapped case.
- The lane build guard refuses `cmake -S . -B build` and a target-less
  `cmake --build build`, so a change to a widely included header can only be rebuilt for
  named targets here (section 4).
