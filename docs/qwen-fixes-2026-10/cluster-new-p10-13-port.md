FIXED

# Cluster new-p10-13-port: pre-fade frame calculations narrow large unsigned frame counts to `int`

## Verdict and evidence

REAL on base `6eb5ab5b31` (the tree already contains the new-p10-12 widening of
`endFrame`/`clampedTick`/`spanStart`/`spanEnd`, but not this fix). Before the fix,
`src/core/ClipPreFades.cpp` narrowed wide counts at three sites:

| Pre-fix site | Code | Defect |
| --- | --- | --- |
| `src/core/ClipPreFades.cpp:84-85` (now `:104-105`) | `static_cast<int>(std::floor(hidden / framesPerTick))` in `tailTicks` | `hidden / framesPerTick` is a wide tick count; converting it to `int` before clamping is undefined behaviour past `INT_MAX` ticks (on this build it reads as a negative bound, erasing the pre-fade-out). |
| `src/core/ClipPreFades.cpp:104-105` (now `:124-125`) | `static_cast<int>(std::floor(static_cast<double>(sourceIn) / framesPerTick))` in `leadTicks` | Same narrowing, and the result is the upper bound of `std::clamp`, so an overflowed `INT_MIN` bound makes `leadTicks` itself negative. |
| `src/core/ClipPreFades.cpp:149-150` (now `:169-170`) | `setStartFrame(static_cast<int>(window.sourceIn))`, `setEndFrame(static_cast<int>(window.sourceOut))` | `Sample`'s setters take `int` (`include/Sample.h:142-143`); a `f_cnt_t` (`std::uint64_t`, `include/LmmsTypes.h:43`) window index past `INT_MAX` wraps to a negative frame. |

Reachability: `clipFramesPerTick()` is the clip's source frames per tick; a 1 Hz
source at maximum tempo (`MaxTempo`) makes a small 3,000,000-frame buffer span
well over `INT_MAX` ticks. The regression test builds that real clip through
`SampleClip::replaceSample` and calls `prefades::leadTicks/spanStart/spanEnd`.

## Fix (product code)

`src/core/ClipPreFades.cpp` only (fork-new file already registered in
`tests/fork-sources.txt`; no header change, so no caller signature moves):

- `ticksForFrames(double frames, double framesPerTick)` (`:62-68`) floors the
  wide tick count, returns 0 for non-positive/NaN, saturates at `INT_MAX`, and
  only then casts to `int`. Used by `tailTicks` (`:104-105`, hidden audio is now
  `double(sampleSize) - double(atEnd)`) and by `leadTicks` (`:124`).
- `sampleFrame(f_cnt_t)` (`:72-75`) clips to `INT_MAX` before the `int` cast,
  used for both `setStartFrame`/`setEndFrame` calls in `snapshotPreFades`
  (`:169-170`).

For every count inside `int` range both helpers return exactly the old value
(`floor(hidden / framesPerTick)` clamped, and the frame itself), so ordinary
clips and old projects are unchanged. Past the range the authored pre-fade
ticks (stored as `int`, `include/ClipEdits.h:151-152`) are kept by saturation
instead of being erased by a wrapped bound. Callers/consumers checked:
`spanStart`/`spanEnd` (`:128-136`), `window()` (`:138-152`, already 64-bit and
clamped to buffer size), the pre-fade span fields in `snapshotPreFades`
(`:160-166`), and the W3 engine's read-back of `leadTicks`. Realtime: the new
helpers are pure arithmetic called from scheduling/snapshot code; they add no
allocation, lock, wait, log or Qt call. No control command, undo step or project
attribute changes.

## Regression test

New `tests/src/core/ClipPreFadeWideTest.cpp` (registered in
`tests/CMakeLists.txt`, `tests/fork-sources.txt`, `tests/all-sources.txt`),
driving public pre-existing calls only.

| Test slot | Path | Pre-fix | With fix |
| --- | --- | --- | --- |
| `leadTicksPastIntMaxDoNotNarrow` | hidden audio before the in-point spans > `INT_MAX` ticks (2.9M-frame 1 Hz buffer at `MaxTempo`), authored pre-fade 100 ticks | FAIL: `prefades::leadTicks` = `-2147483648` | PASS: 100, span start `start - 100` |
| `tailTicksPastIntMaxDoNotNarrow` | hidden audio after the clip's end spans > `INT_MAX` ticks, authored pre-fade-out 100 ticks | FAIL: `spanEnd` = 1000 instead of 1100 | PASS: 1100 |
| `ordinaryLeadTicksAreUnchanged` | lead below `INT_MAX` ticks | PASS: 100 | PASS: 100 |

Test matrix: normal path is the ordinary slot; failure/exhaustion is the >`INT_MAX`
slot (saturates, no undefined narrowing); reconfiguration is the per-test
`cleanup()` restoring `DefaultTempo` plus a fresh clip per slot; audio-thread
constraints are unchanged by the fix (pure arithmetic, no allocation/lock/log);
the test is deterministic (explicit 3M-frame buffer/window, tempo set to
`MaxTempo`, processing stopped; no clock, sleep, thread, file or render).
Platforms: only standard C++20 (`<limits>`, `<algorithm>`, `<cmath>`) and
existing Qt/Test macros, no Qt-6-only API. The `snapshotPreFades` setter
saturation needs a > `INT_MAX`-frame source (about 17 GiB), so it is pinned by
the shared saturation helper and not executed by a test; the executed lead/tail
sites cover the same defect class.

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-13-port.r2/logs`.

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| Build (first invocation, before new target rule existed) | `cmake --build build --target zene ClipPreFadeWideTest -j4` | 2 (`No rule to make target 'ClipPreFadeWideTest'`; zene built and reconfigured) | `build-1.log` |
| Build RED test target | `cmake --build build --target ClipPreFadeWideTest -j4` | 0 | `build-2.log` |
| RED before fix | `ctest -R "^ClipPreFadeWideTest$" --output-on-failure` (from `build/tests`) | 8 (2 failed: lead `-2147483648` vs 100; spanEnd 1000 vs 1100) | `test-1-red.log` |
| Build GREEN (product fix) | `cmake --build build --target zene ClipPreFadeWideTest -j4` | 0 | `build-3-green.log` |
| GREEN after fix | `ctest -R "^ClipPreFadeWideTest$" --output-on-failure` | 0 (1/1 passed) | `test-2-green.log` |
| Build family targets | `cmake --build build --target ClipOffsetFadeTest ClipOffsetFadePairTest ClipFadesRenderTest W3EngineTest ClipEditsTest -j4` | 0 | `build-4-family.log` |
| Run family | `ctest -R "^(ClipPreFadeWideTest\|ClipOffsetFadeTest\|ClipOffsetFadePairTest\|ClipFadesRenderTest\|W3EngineTest\|ClipEditsTest)$" --output-on-failure` | 0 (6/6 passed) | `test-3-family.log` |
| Export product patch | `git diff -- src/core/ClipPreFades.cpp > .../logs/fix.patch` | 0 | `fix.patch` |
| Step 4b revert product | `git apply -R .../logs/fix.patch` | 0 | — |
| Rebuild RED with product reverted | `cmake --build build --target ClipPreFadeWideTest -j4` | 0 | `build-5-revert-red.log` |
| Run test RED with product reverted | `ctest -R "^ClipPreFadeWideTest$" --output-on-failure` | 8 (same 2 failures) | `test-4-revert-red.log` |
| Step 4b restore product | `git apply .../logs/fix.patch` | 0 | — |
| Rebuild GREEN | `cmake --build build --target zene ClipPreFadeWideTest -j4` | 0 | `build-6-restore-green.log` |
| Run test GREEN | `ctest -R "^ClipPreFadeWideTest$" --output-on-failure` | 0 (1/1 passed) | `test-5-restore-green.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-13-port` | 0; all 8 rows PASS | `gate-1.log` |
| Gates after adding this report | same `feature_check.py` command | 0; all 8 rows PASS | `gate-2.log` |

## Self-check

- **Test fails without fix, passes with it (step 4b).** `git apply -R fix.patch`
  EXIT=0, rebuild EXIT=0 (`build-5-revert-red.log`), `ctest` EXIT=8
  (`test-4-revert-red.log`) with `leadTicks` actual `-2147483648` vs expected
  `100` and `spanEnd` actual `1000` vs expected `1100`. Restore `git apply
  fix.patch` EXIT=0, rebuild EXIT=0 (`build-6-restore-green.log`), `ctest` EXIT=0
  (`test-5-restore-green.log`, 1/1 passed).
- **Deterministic, no weakened tests.** Explicit buffer/window values and tempo;
  no wall-clock timing, sleep, race, skip, `QSKIP` or `QEXPECT_FAIL`. Precondition
  `QVERIFY2`s assert the lead/tail tick count is past/below `INT_MAX` using the
  clip's own `clipFramesPerTick()`.
- **Cause and completeness.** The three narrowing casts named by the finding are
  replaced at `src/core/ClipPreFades.cpp:62-75,104-105,124,169-170`; every
  consumer stays in its existing `int` tick domain, `window()` is already wide,
  and `Sample`'s `int` storage is a separate systemic limitation listed below.
- **No collateral damage.** In-range counts are bit-identical (ordinary slot and
  the 6-test family pass); no save/load format, project attribute, command or
  undo semantics changed. Saturation applies only past `INT_MAX`, where the old
  code had undefined/wrapped results.
- **Realtime/undo/commands.** No new allocation, lock, wait, log or Qt call on
  the audio path; no control command or undo step added.
- **Registration and gates.** `tests/src/core/ClipPreFadeWideTest.cpp` is listed
  in `tests/fork-sources.txt`, `tests/all-sources.txt` and `tests/CMakeLists.txt`;
  `src/core/ClipPreFades.cpp` is already fork-new in `tests/fork-sources.txt`.
  `gate-1.log` EXIT=0 with all eight rows PASS (complexity and file-length: no
  new item in our files).
- **Port context.** This is the port of the new-p10-13 pre-fade narrowing fix to
  the current train base; the newer base's new-p10-12 changes are preserved and
  the regression test was rerun against this tree as RED/GREEN evidence above.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is
  FIXED, with the pre-fix expressions (`src/core/ClipPreFades.cpp` before this
  change: `tailTicks` `:84-85`, `leadTicks` `:104-105`, `snapshotPreFades`
  `:149-150`) and the executed RED failures cited above.

## Other findings

- `Sample` stores start/end/loop frames as `int` (`include/Sample.h:164-167`) and
  other sites narrow wide windows into it: `SampleClip::installWindow`
  (`src/core/SampleClip.cpp`), `SamplePlayHandle` (`src/core/SamplePlayHandle.cpp`),
  `snapshotAudioLoop` (`src/core/ClipAudioLoop.cpp`) and `Sample::setBuffer`
  (`include/Sample.h:156-158`). Widening `Sample`'s storage is a separate change
  and is not made here.
- The first build invocation returned EXIT=2 because the newly added test target
  is not in the top-level Makefile until CMake regenerate completes; the very next
  invocation built it (EXIT=0). This is a build-system behavior, not a product
  failure.
