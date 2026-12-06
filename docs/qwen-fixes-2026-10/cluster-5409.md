FIXED

# Cluster 5409: `TempoMap::tickAtSeconds` overflowed and invoked undefined conversion behaviour

## Decision: REAL

The finding names `src/core/TempoMap.cpp:306` (historical). Before this commit the inverse was
(`src/core/TempoMap.cpp:294-310` at the branch's HEAD):

```cpp
tick_t TempoMap::tickAtSeconds(double seconds, int globalTempo) const
{
	if (seconds <= 0.0) { return 0; }
	...
	const tick_t estimate = cursor + static_cast<tick_t>(segmentTicks(bpm, slope, seconds - elapsed));
	if (estimate > 0 && secondsAtTick(estimate, globalTempo) > seconds) { return estimate - 1; }
	if (secondsAtTick(estimate + 1, globalTempo) <= seconds) { return estimate + 1; }
	return estimate;
}
```

Three facts make that undefined rather than merely wrong:

- `include/LmmsTypes.h:35` — `using tick_t = std::int32_t;`. The conversion at `:306` is only
  defined for values in `[INT32_MIN, INT32_MAX]`.
- `:296` `if (seconds <= 0.0)` cannot reject NaN or `+inf`: both comparisons are false, so a
  non-finite duration reaches `segmentForSeconds()` (whose `*elapsed + segment > seconds` test
  is also false for NaN) and comes back as `segmentTicks()` = NaN or inf. C++ [conv.fpint]
  leaves a floating-integral conversion whose truncated value is out of range *undefined*.
- `:308` `secondsAtTick(estimate + 1, ...)` adds one to a `tick_t`; at `estimate == INT32_MAX`
  that addition is signed overflow, also undefined behaviour.

This was measured, not only read. With the regression test added and no product change, the RED
run (`logs/test-1-red.log`) reported:

```
FAIL!  : TempoMapTest::aNonFiniteOrHugeDurationCannotOverflowTheInverse() Compared values are not the same
   Actual   (map.tickAtSeconds(std::numeric_limits<double>::quiet_NaN(), kGlobalTempo())): -2147482880
   Expected (0)                                                                          : 0
   Loc: [../../tests/src/core/TempoMapTest.cpp(415)]
```

`-2147482880` is `INT32_MIN + 768`: the out-of-range double converted to `INT32_MIN` (x86
`cvttsd2si`'s invalid result), added to the last event's tick and returned as if it were a
position. On the branch as cut, the defect was live - this is not ALREADY-FIXED (the `git diff`
of this commit replaces those exact lines) and not FALSE-POSITIVE (undefined in the standard,
observed producing a wrapped negative tick).

Reachability, all through typed public API:

- `TempoMap::tickAtFrame(f_cnt_t, ...)` (`src/core/TempoMap.cpp:336`): `f_cnt_t` is
  `std::uint64_t` (`include/LmmsTypes.h:41`), so `UINT64_MAX` is 4.2e14 s at 48 kHz - far past
  the last tick.
- Any duration past ~1.5e7 s at 180 bpm (the tick where the map's own time ends), and a user
  can type one: `musicaltime::lengthFromText("999999999s", ..., Format::Time)` reaches
  `MusicalTime::timeFrom()` -> `Song::tempoMap().map().tickAtSeconds()`.

## The fix

`src/core/TempoMap.cpp:295-321` - two rules at the cause, in the one function that converts:

```cpp
	// A non-finite duration is not a duration: no tick's elapsed time compares
	// <= NaN and no tick is an infinite distance away, so there is nothing to
	// invert - and converting it below would be undefined. Refused the same way
	// a non-positive duration already is.
	if (!std::isfinite(seconds) || seconds <= 0.0) { return 0; }
	...
	const double remaining = segmentTicks(bpm, slope, seconds - elapsed);
	const tick_t lastTick = std::numeric_limits<tick_t>::max();
	if (!(remaining < static_cast<double>(lastTick - cursor))) { return lastTick; }
	const tick_t estimate = cursor + static_cast<tick_t>(remaining);
```

- non-finite -> 0, the answer the existing non-positive branch already gives (the finding's
  "reject non-finite input");
- a finite duration at or past the last tick -> `INT32_MAX`. That is literally the header's
  contract (`include/TempoMap.h:222`: "the largest tick whose elapsed time is <= seconds");
  once the duration is past `secondsAtTick(INT32_MAX)`, the largest such tick *is* `INT32_MAX`.
  Returning there also means the neighbour probe below is only reached with
  `estimate <= INT32_MAX - 1`, so `estimate + 1` cannot overflow - the second half of the
  finding, closed by construction rather than by a second check;
- `#include <limits>` added (`<cmath>` already present for `std::isfinite`). No allocation, no
  lock, no logging, no Qt call: the function stays scalar arithmetic on the audio-safe side.

Callers and siblings (`grep` for `tickAtSeconds`, all six call sites in the tree):

| site | what it passes | after the fix |
|---|---|---|
| `src/core/TempoMap.cpp:336` `tickAtFrame` | `frame / sampleRate`, up to 4.2e14 s | inherits both rules, tested |
| `src/core/BounceInPlace.cpp:224` | `secondsAtTick(start) + frames/rate` | saturates instead of UB |
| `src/core/ControlCommandsVideoRender.cpp:122` | `start + index/fps` | unchanged in range |
| `src/core/VideoReference.cpp:126` | `max(0, clip offset + seconds)` | unchanged in range |
| `src/core/MusicalTime.cpp:231` | a typed time | see the caller guard below |
| `src/gui/SampleRangeFields.cpp:92` | `secondsAtTick(origin) + seconds` | unchanged in range |

The one caller whose *observable* answer would otherwise change is `MusicalTime::timeFrom()`
(`src/core/MusicalTime.cpp:227-238`). It exists to refuse a time it cannot place, and it did
that by testing `tick < 0` - which only worked because the old conversion wrapped negative.
With a total inverse, a typed time past the timeline would come back as the saturated last tick
and read as a legal, enormous length. It now bounds the instant explicitly before inverting,
the way the other units already bound themselves (`src/core/MusicalTime.cpp:196`, `:205`):

```cpp
	const double instant = secondsAt(origin) + seconds + HalfMs;
	if (!std::isfinite(instant) || instant - HalfMs > secondsAt(MaxTick)) { return false; }
```

`MaxTick` is `std::numeric_limits<tick_t>::max()` (`src/core/MusicalTime.cpp:45`). Typing
`999999999s` is still refused (it was refused before: the wrapped negative made `timeFrom`
return false), typing `0:08.250` is unchanged, and the helper's no-song branch is now provably
in range as well because this is its only caller.

No header changed, so no rebuild cascade; `zene` was relinked with both product files
(`logs/build-3-green.log`: `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/MusicalTime.cpp.o`,
`Linking CXX executable ../zene`, `Built target zene`).

## The regression test

`tests/src/core/TempoMapTest.cpp:399-455`,
`TempoMapTest::aNonFiniteOrHugeDurationCannotOverflowTheInverse` - the existing test file for the
area. All three changed files are already registered, so no list file changed: the product files
are fork sources (`tests/fork-sources.txt:2329` `src/core/TempoMap.cpp`, `:2206`
`src/core/MusicalTime.cpp`) and the test file is an inherited file already recorded with its
reason (`tests/upstream-modifications.txt:4972`).

| matrix row | assertion |
|---|---|
| normal path | `tickAtSeconds(secondsAtTick(768)) == 768`; the empty map inverts 1000 exactly |
| failure (non-finite) | NaN, `+inf`, `-inf` -> 0, on the three-event map and on the empty one |
| exhaustion | 1e12 s -> `INT32_MAX`; the inverse of `secondsAtTick(INT32_MAX)`, and one second past it, -> `INT32_MAX` |
| sibling entry point | `tickAtFrame(UINT64_MAX, rate, tempo)` -> `INT32_MAX` |
| reconfiguration | the empty (global-tempo) map and the event map, i.e. both branches of the closed form |
| caller consistency | a typed time past the timeline is refused; an ordinary typed time still parses |
| audio thread | the change is scalar arithmetic in a pure function - no alloc, lock, wait, I/O or log; `tickAtSeconds` has no audio-thread caller (the render path reads `framesPerTickAtTick`/`Engine::framesPerTick`) |
| supported platforms | `std::isfinite` + `std::numeric_limits` only, no Qt API, so Qt 5.15 / MSVC / macOS compile it unchanged |

Deterministic: injected doubles and ticks only - no clock, no sleep, no thread, no seam needed.

## Commands and exit codes

RED (test added, no product change):

```
cmake --build build --target TempoMapTest -j4 > logs/build-1-red.log 2>&1                          EXIT=0
cd build/tests && ctest -R '^TempoMapTest$' --output-on-failure > logs/test-1-red.log 2>&1         EXIT=8
```

GREEN, and the family:

```
cmake --build build --target zene TempoMapTest TempoMapPersistenceTest ControlTempoMapCommandsTest RecordingPassTest -j4 > logs/build-3-green.log 2>&1   EXIT=0
cmake --build build --target TempoMapPanelTest -j4 > logs/build-4-panel.log 2>&1                    EXIT=0
cd build/tests && ctest -R 'TempoMap|RecordingPass' --output-on-failure > logs/test-4-green-family.log 2>&1   EXIT=0
```

`logs/test-3-green.log` is the same family run before `TempoMapPanelTest` had been built: it
exited 8 with `TempoMapPanelTest ... ***Not Run` and `Unable to find executable`, which is the
missing binary, not a test failure; building that target and re-running gave
`logs/test-4-green-family.log` EXIT=0, 6/6 passed.

4b (product hunks reversed, then restored):

```
git diff -- src/core/TempoMap.cpp src/core/MusicalTime.cpp > logs/fix.patch    EXIT=0
git apply -R logs/fix.patch                                                    EXIT=0
cmake --build build --target TempoMapTest -j4 > logs/build-5-reversed.log 2>&1 EXIT=0
cd build/tests && ctest -R '^TempoMapTest$' --output-on-failure > logs/test-5-reversed.log 2>&1   EXIT=8
git apply logs/fix.patch                                                       EXIT=0
cmake --build build --target TempoMapTest -j4 > logs/build-6-restored.log 2>&1 EXIT=0
cd build/tests && ctest -R '^TempoMapTest$' --output-on-failure > logs/test-6-restored.log 2>&1   EXIT=0
```

The reversed run fails at the same assertion, same value:

```
FAIL!  : TempoMapTest::aNonFiniteOrHugeDurationCannotOverflowTheInverse() Compared values are not the same
   Actual   (map.tickAtSeconds(std::numeric_limits<double>::quiet_NaN(), kGlobalTempo())): -2147482880
   Expected (0)                                                                          : 0
   Loc: [../../tests/src/core/TempoMapTest.cpp(416)]
```

(line 416 rather than 415 because the test file's `#include <limits>` landed above it.)

Gates:

```
FEATURE_CHECK_LOG_DIR=logs/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1-feature-check.log 2>&1   EXIT=0
```

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `logs/build-5-reversed.log` EXIT=0, `logs/test-5-reversed.log` EXIT=8 with the assertion above.
  Restored: `logs/build-6-restored.log` EXIT=0, `logs/test-6-restored.log` EXIT=0. The first RED
  run, before any product edit, is `logs/test-1-red.log` EXIT=8.
- **Deterministic.** Every input is injected: `quiet_NaN()`, `+/-infinity()`, `1e12`,
  `secondsAtTick(INT32_MAX)`, `atLastTick + 1.0`, `numeric_limits<f_cnt_t>::max()`, and the
  strings `"999999999s"` / `"0:08.250"`. No clock, sleep, thread, timeout or ordering between
  threads is involved.
- **Fix at the cause and complete.** The conversion, its saturation and the increment all live
  in `TempoMap::tickAtSeconds`; `tickAtFrame` is the only other entry point into it and is
  tested. All six callers were read (table above); the one that depended on the old wrapped
  answer, `MusicalTime::timeFrom`, bounds its input explicitly and is asserted in the test.
- **No collateral damage.** No project-file, save/load or control-command path is touched (not
  one line of `ControlCommands*`, `Song*`, `*Undo*`). `TempoMapPersistenceTest` (a project with
  no map loads and re-saves byte-identically), `ControlTempoMapCommandsTest`,
  `ControlTempoMapPersistence`, `TempoMapPanelTest` and `RecordingPassTest` (which owns
  `theTimeFormatReadsAndTypesMusicalTime`, `tests/src/core/RecordingPassTest.cpp:302`) all pass,
  `logs/test-4-green-family.log` EXIT=0. The only new limit - "a typed instant past the last
  tick is refused" - rejects nothing a position can be: `INT32_MAX` is the last tick, and the
  guard accepts every instant up to it.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed. The evidence for REAL is the pre-commit code
  quoted above plus the observed `-2147482880`.
- **Realtime, undo and commands.** No audio-path file, no control command, no undo step and no
  new allocation: the changed function takes a `double` and returns a `tick_t`, and the new
  code is `std::isfinite` plus two integer comparisons.

## Other findings

- `src/gui/SampleRangeFields.cpp:91` (`tickOfFrame`, the no-song branch) repeats the same
  conversion, `static_cast<tick_t>(seconds * TicksPerSecondWithoutSong)`, with no range check.
  Same class of defect in a different function and a GUI file: not changed here (it needs the
  GUI harness and its own regression). Proposed one-line follow-up when that file is next
  touched.
- `src/core/MusicalTime.cpp:116` (`tickAtSeconds`, the no-song branch) is the same pattern. It
  is bounded today through its only caller (`timeFrom`'s new guard) but carries no guard of its
  own; a defensive clamp there is a reasonable follow-up, not part of this fix.
