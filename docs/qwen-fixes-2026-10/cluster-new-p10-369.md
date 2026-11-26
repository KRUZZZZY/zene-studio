FIXED

# Cluster new-p10-369 — non-finite or excessive frames-per-tick can produce an invalid take length

**Verdict: FIXED.** `framesOfTicks()` in `src/core/SessionAudioRecorder.cpp` rejected only `<= 0`, so a NaN, an
infinity, or a product outside `llround`'s range reached `std::llround` and its unspecified result was cast to
`std::uint64_t`. Measured on this tree before the fix: `targetFrames()` became **9223372036854775808** (2^63) for
such a rate, and the take could then never reach its target, so it stayed `Finishing` for ever instead of ending at
its stop. The function now names no length (0, the recorder's documented "not known yet") for a rate it cannot use,
and still names the exact length for every product the range holds.

## Evidence

* The defect, before this commit — `src/core/SessionAudioRecorder.cpp:40` (historical line from the finding; the
  function was at `src/core/SessionAudioRecorder.cpp:40-44`):
  `if (ticks <= 0 || framesPerTick <= 0.0f) { return 0; }` then
  `return static_cast<std::uint64_t>(std::llround(static_cast<double>(ticks) * static_cast<double>(framesPerTick)));`.
  NaN and infinity both compare false against `<= 0.0f`, and `llround`'s value outside its representable range is
  unspecified (C11 7.12.9.7), not a clamp.
* The two call sites, both audio-thread entry points that take the rate from the caller's `SessionClockContext`
  (`include/SessionScheduler.h:87-98`): `src/core/SessionAudioRecorder.cpp:142`
  (`m_target = framesOfTicks(m_lengthTicks, framesPerTick);` in `slotStarted`) and
  `src/core/SessionAudioRecorder.cpp:158` (`const std::uint64_t span = framesOfTicks(stopTick - m_startTick…,
  m_framesPerTick);` in `slotStopped`). The engine's own caller is
  `src/core/SessionFollow.cpp:233` (`m_audioRecorder.slotStarted(…, ctx.framesPerTick)`).
* The measured consequence (captured in `logs/test-1-red.log`):
  `FAIL!  : SessionAudioRecorderTest::anUnusableFramesPerTickNamesNoTakeLength() Compared values are not the same`
  `   Actual   (fixed.targetFrames()): 9223372036854775808`
  `   Expected (std::uint64_t{0})    : 0`
  With that target, `slotStopped()` left the recorder in `Finishing` (`m_taken >= m_target` can never hold) and
  `push()` (`src/core/SessionAudioRecorder.cpp:181`) could never move it to `Done`.
* The same guard idiom is already the codebase's answer elsewhere: `src/core/ClipAudioLoop.cpp:58-59`
  (`!std::isfinite(frameCount) … >= max` → `return 0`), `src/core/AutomationClip.cpp:1083`,
  `src/core/MidiPlayback.cpp:103`. This fix follows that idiom rather than inventing a cap.
* Reachability, stated honestly: `Song`'s tempo model is bounded `MinTempo 10 … MaxTempo 999`
  (`include/Song.h:78-80`, `src/core/Song.cpp:123`), so today's engine wiring cannot hand the recorder a NaN rate;
  `Engine::framesPerTick()` with a 0 sample rate yields 0, which was and is rejected. The real defect is in the
  function's own contract: a public `noexcept` audio-thread entry point accepts any `float`, and its arithmetic
  produced a garbage take length for values it never checked.

## The fix

`src/core/SessionAudioRecorder.cpp:47-57` (and `#include <limits>` at line 28):

```cpp
std::uint64_t framesOfTicks(tick_t ticks, float framesPerTick) noexcept
{
	constexpr double MaxTarget = static_cast<double>(std::numeric_limits<std::int64_t>::max());
	if (ticks <= 0 || !std::isfinite(framesPerTick) || framesPerTick <= 0.0f) { return 0; }
	const double frames = static_cast<double>(ticks) * static_cast<double>(framesPerTick);
	if (!(frames < MaxTarget)) { return 0; }
	return static_cast<std::uint64_t>(std::llround(frames));
}
```

Why 0 and not a saturated maximum: `0` is the recorder's existing "length not known yet" state, which
`slotStopped()` still fills in from the span (`src/core/SessionAudioRecorder.cpp:160`), and with no unreachable
target the stop's `m_taken >= m_target` test ends an empty take at once instead of hanging it. A saturated
`INT64_MAX` would have kept the hang. The bound is `llround`'s own range, so no legitimate rate is rejected: a
product just under 2^63 still names its length (pinned by
`aRepresentableFramesPerTickStillNamesItsLength`, `tests/src/core/SessionAudioRecorderTest.cpp:205`).

## Test matrix

| Path | What proves it |
|---|---|
| normal path | existing `theTakeSkipsTheRoundTripAndRunsOnToItsSpan`, `aFixedLengthIsGivenItsStopAndAnEarlierStopShortensIt` (10 frames/tick → 960 and 1920 frames) unchanged and green |
| failure (this bug) | `anUnusableFramesPerTickNamesNoTakeLength` — NaN, +infinity and `FLT_MAX`, on the fixed-length start and on the stop's span |
| exhaustion | the same test: the take ends `Done` at its stop with exactly the frames fed (no unbounded take, no ring drop — `framesDropped()` stays 0 in the existing realtime test) |
| reconfiguration | existing `aFixedLengthIsGivenItsStopAndAnEarlierStopShortensIt` (a stop shortens the fixed length) and `eventsForAnotherCellAreIgnoredAndCancelDropsTheTake` |
| audio thread | `theAudioThreadPathDoesNotAllocate` still passes; the fix adds only `std::isfinite` and a double comparison inside `slotStarted`/`slotStopped` — no allocation, lock, I/O or log |
| platform | no Qt API added; `std::isfinite`/`std::llround`/`<limits>` are C++11 and available on the MSVC/Qt5 configurations, and the tree builds with the configured GCC 16 / Qt 6.12 |

## Commands and results (all from this session; logs in `…/new-p10-369.r1/logs/`)

| Step | Exact command | Result |
|---|---|---|
| RED build (test added, product unchanged) | `cd <wt> && cmake --build build --target SessionAudioRecorderTest -- -j4 > …/logs/build-1-red.log 2>&1` | log ends `[100%] Built target SessionAudioRecorderTest`; that run's `echo EXIT` went to the process stdout, not into the log, so no EXIT is claimed for it (the authoritative captured pair is the 4b rows below) |
| RED test | `cd <wt>/build/tests && { ctest -R '^SessionAudioRecorderTest$' --output-on-failure; echo EXIT=$?; } > …/logs/test-1-red.log 2>&1` | **EXIT=8**, `Actual (fixed.targetFrames()): 9223372036854775808` |
| GREEN build | `cd <wt> && { cmake --build build --target zene SessionAudioRecorderTest -- -j4; echo EXIT=$?; } > …/logs/build-2-green.log 2>&1` | **EXIT=0** (`Building … core/SessionAudioRecorder.cpp.o`, `Linking CXX executable ../zene`) |
| GREEN test | same ctest, `> …/logs/test-2-green.log` | **EXIT=0**, `1/1 Test #713: SessionAudioRecorderTest … Passed` |
| family build | `{ cmake --build build --target SessionAudioRecordTest SessionAudioCellPlaybackTest SessionSchedulerTest SessionArrangementRecordTest -- -j4; echo EXIT=$?; } > …/logs/build-3-family.log 2>&1` | **EXIT=0** |
| family ctest | `ctest -R '^(SessionAudioRecorderTest\|SessionAudioRecordTest\|SessionAudioCellPlaybackTest\|SessionSchedulerTest\|SessionArrangementRecordTest)$' --output-on-failure > …/logs/test-3-family.log 2>&1; echo EXIT=$?` | **EXIT=0**, `100% tests passed out of 5` |
| 4b — product patch captured | `git diff -- src/core/SessionAudioRecorder.cpp > …/logs/fix.patch` | **EXIT=0** (33-line patch) |
| 4b — fix reverted | `git apply -R …/logs/fix.patch` | **EXIT=0** |
| 4b — reverted build+test | `{ cmake --build build --target zene SessionAudioRecorderTest -- -j4; echo BUILD_EXIT=$?; cd build/tests && ctest -R '^SessionAudioRecorderTest$' --output-on-failure; echo CTEST_EXIT=$?; } > …/logs/build-test-4b-reverted.log 2>&1` | **BUILD_EXIT=0**, **CTEST_EXIT=8** — `Actual (fixed.targetFrames()): 9223372036854775808`, `0% tests passed, 1 tests failed out of 1` |
| 4b — fix restored | `git apply …/logs/fix.patch` | **EXIT=0** |
| 4b — restored build+test | same command, `> …/logs/build-test-4b-restored.log` | **BUILD_EXIT=0**, **CTEST_EXIT=0** — `1/1 Test #713: SessionAudioRecorderTest … Passed` |
| gates | `{ FEATURE_CHECK_LOG_DIR=…/logs/feature-check python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <wt>; echo EXIT=$?; } > …/logs/gates-1.log 2>&1` | every row PASS (`fork-sources`, `all-sources-reproduce`, `no-upstream-regression`, `check-namespace`, `no-tautology`, `doc-figures`, `complexity`, `file-length`), `RESULT: PASS`, **EXIT=0** |

`<wt>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-369`;
`…` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-369.r1`.

## States the regression test drove (session recorder, in order)

`anUnusableFramesPerTickNamesNoTakeLength` (`tests/src/core/SessionAudioRecorderTest.cpp:168`), for each of NaN,
+infinity and `FLT_MAX`: `Armed` (arm of a 192-tick cell at 48 kHz) → `Recording` with target 0 and 512 frames fed →
`Done` at the stop, target still 0 → `Idle` with a 512-frame take; then a second recorder `Armed` with no fixed
length → `Recording` → `Done` at a 96-tick stop with a 256-frame take and target 0.

## Registration

Both changed files were already registered: `src/core/SessionAudioRecorder.cpp` and
`include/SessionAudioRecorder.h` in `tests/fork-sources.txt`, and `SessionAudioRecorderTest` in
`tests/CMakeLists.txt` (`0.5.0 L02 (WF-055, launcher-rec)`). No new file, no registration edit, no command added,
so the `ControlCommandsSnapshot` canary is untouched.

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted:
  `logs/build-test-4b-reverted.log`, `BUILD_EXIT=0`, `CTEST_EXIT=8`
  (`Actual (fixed.targetFrames()): 9223372036854775808`). Restored: `logs/build-test-4b-restored.log`,
  `BUILD_EXIT=0`, `CTEST_EXIT=0`, `SessionAudioRecorderTest … Passed`. The first RED observation, before the fix
  existed, is `logs/test-1-red.log` (EXIT=8).
* **The test is deterministic.** No clock, sleep, thread or timing assertion: the values are injected straight into
  `slotStarted()`/`slotStopped()` (the `SessionClockContext.framesPerTick` seam the scheduler fills,
  `include/SessionScheduler.h:87-98`) and the frames are fed through the existing `Feeder` helper; the take lengths
  are exact counts (512 / 256 frames). The only thread is the accumulator's drain thread, created by `arm()` and
  joined by `finish()` — the same deterministic pattern the file's existing tests use.
* **The fix is at the cause and complete; callers and siblings checked.** `framesOfTicks` has exactly two callers
  (`slotStarted` line 142, `slotStopped` line 158), both in this file and both keep their meaning: 0 = "length not
  known yet", which `slotStopped`'s `m_target == 0 ? span : min(m_target, span)` still fills in. Its only engine
  caller is `SessionFollow.cpp:233`, which passes `ctx.framesPerTick` through unchanged. The sibling conversions
  were checked and are not the same defect: `SamplerTakeRecorder::arm` takes an explicit `targetFrames` validated
  at the command boundary (`src/core/ControlCommandsSamplerTake.cpp:188-189` checks `seconds` with `std::isfinite`
  and `MaxSeconds`), and the other tick→frame conversions already guard (`ClipAudioLoop.cpp:58-59`,
  `AutomationClip.cpp:1083`, `MidiPlayback.cpp:103`).
* **No collateral damage.** Valid rates are untouched: 10 frames/tick still gives 960/1920 frames (existing tests),
  `1e9` frames/tick still names 192 000 000 000 frames (new guard test), a zero rate still names nothing. No
  header, no saved format, no model, no command and no undo step changed, so old projects load and render exactly
  as before; the only observable change is the published `target_frames` reading
  (`src/core/ControlCommandsSessionAudioRecord.cpp:106`) for a rate that used to produce 2^63.
* **Nothing new runs on the audio thread.** The fix is two comparisons inside two `noexcept` audio-thread
  functions: no allocation, free, lock, wait, I/O or log; `theAudioThreadPathDoesNotAllocate` still passes with 0
  allocations.
* **The ALREADY-FIXED / FALSE-POSITIVE question does not apply.** The verdict is FIXED, and the code cited above
  (`src/core/SessionAudioRecorder.cpp:47-57`) is the fix itself: before it, the same function at
  `src/core/SessionAudioRecorder.cpp:40-44` admitted NaN, infinity and out-of-range products, which
  `logs/test-1-red.log` shows as a 2^63-frame target.
* **Undo and commands.** No control command added or changed and no model mutated, so undo depth is unchanged and
  the command snapshot canary is not moved.

## Other findings

* `SessionAudioRecorder::slotStopped()` can leave the recorder in `Finishing` for ever when the stop's span is 0
  frames while frames were already taken (`m_target` stays 0 and `push()`'s `m_target > 0` test then never fires,
  `src/core/SessionAudioRecorder.cpp:160`, `:181`). It needs a stop line equal to the start line on a take that already
  recorded frames. Not this finding's scope; recording it rather than changing it here.
* `Engine::framesPerTick()` divides by the song tempo (`src/core/Engine.cpp:154`); the tempo model's 10…999 range
  (`include/Song.h:78-80`) is the only thing keeping it finite. A division-by-zero guard there would be a second
  line of defence, in a different file.
