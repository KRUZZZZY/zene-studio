FIXED

# cluster new-p16-221-port — the free-running session clock converted an invalid value to `tick_t`

Port job. The finding ("Port: Free-running clock can convert an invalid value to `tick_t`")
describes the accepted branch `bugs/qwen-new-p16-221` (commit `e935a50a63`). That commit is
**not** an ancestor of this branch (`git merge-base --is-ancestor e935a50a63 HEAD` → false),
and the defect is still in this tree as it stood at the base `e7d694fc07`. This branch
therefore carries the fix and the regression by hand.

## Verdict: REAL

| what | evidence |
|---|---|
| the guard rejects only non-positive values | base `e7d694fc07:src/core/SessionScheduler.cpp:431` — `if( snapshot.framesPerTick <= 0.0f ) { return; }`. NaN passes it (every comparison with NaN is false) and `+inf` passes it too. |
| the conversion is undefined for non-finite / out-of-range values | base `src/core/SessionScheduler.cpp:442-443` — `m_positionTicks = static_cast<tick_t>( m_freeRunFrames / static_cast<double>( snapshot.framesPerTick ) );`. Converting a NaN or a double outside `int32_t`'s range is undefined behaviour (C++20 [conv.fpint]); `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`). |
| observed, not theorised | the new test read `scheduler.positionTicks() == -2147483648` (INT_MIN, the x86-64 `cvttsd2si` result for NaN and for the out-of-range quotient): `logs/04-test-red.log`, `logs/21-test-red2.log`. |
| the value really is produced upstream | `src/core/Song.cpp:476-482` fills the context with `sessionClock.framesPerTick = Engine::framesPerTick();` — no finiteness check — and `Engine::framesPerTick()` is a float division by the song tempo (`src/core/Engine.cpp:143-146`, stored at `:152-155`). |
| the quotient grows without bound | `m_freeRunFrames` accumulates one period's frames for as long as the transport stays stopped (`:441`, `:444`), and only re-syncs when the transport runs (`:438-443`). A smaller `framesPerTick` (faster tempo) reaches `tick_t`'s limit sooner; a tiny positive value reaches it in one period. |

The function is `noexcept` and runs on the audio thread (`Song::processNextBuffer` → `SessionScheduler::processAudio` → `advanceClock`), so an undefined conversion there is not a
hypothetical: the clock is the value every launch decision is made from.

## The fix (`src/core/SessionScheduler.cpp`)

* `:27` — `#include <cmath>` (for `std::isfinite`); `<limits>` was already there.
* `:432-437` — the guard becomes `if( !std::isfinite( snapshot.framesPerTick ) || snapshot.framesPerTick <= 0.0f ) { return; }`: a NaN, infinite, zero or negative rate leaves the clock exactly where it was, which is the behaviour the existing `<= 0` branch already had.
* `:444-449` — the quotient is computed as a `double` and saturates at `std::numeric_limits<tick_t>::max()` before the cast.
* Arithmetic only: nothing allocates, frees, locks, waits or logs on the audio thread; no control command; no header changed, so no declaration/definition pair and no other translation unit's includes are affected.
* Both callers of `advanceClock()` are in the same file — the reset path `src/core/SessionScheduler.cpp:349` (`advanceClock( snapshot, 0 )`) and `processAudio()` at `:474` — and both go through the same guard. The only reader of `framesPerTick` in the engine is `advanceClock` (it is not touched by `drainCommands`, `advanceSlots`, `evaluateSceneFollow` or the launch state machine).

Behaviour outside the bug is unchanged: for a finite, positive `framesPerTick` the guard is
false and the cast produces the same integer as before for every in-range quotient; the
saturated value is the largest representable tick rather than a wrapped negative one.

## Regression tests (`tests/src/core/SessionSchedulerTest.cpp`)

* `:76-90` — `badTempoPeriodKeepsTheFreeRunClock( float )` (file-local helper in the anonymous namespace, CCN 1).
* `:476-486` — `freeRunClockIgnoresANonFiniteFramesPerTick()`: for NaN, `+inf`, `0` and `-4`, one free-run period leaves the position at tick 100, and a following valid period resumes at 104 (the transport-to-free-run re-sync is not poisoned). Deterministic: the context is injected (`clock( tick_t )`, `SessionClockContext`), no wall clock, no threads.
* `:488-497` — `freeRunClockSaturatesAtTheTickLimit()`: `framesPerTick = 1.0e-20f` for one 16-frame period yields `INT32_MAX` instead of the undefined cast.
* No skip, no `QEXPECT_FAIL`, no timing dependency.

## Test matrix

| path | case | covered by |
|---|---|---|
| normal | transport running → clock follows the transport; stopped with a valid rate → 4 ticks per 16-frame period | existing `sessionClockFollowsTheTransport`, `sessionClockFreeRunsWhileTheTransportIsStopped` (still pass) |
| failure | NaN, `+inf`, `0`, negative `framesPerTick` → the period is ignored, the clock keeps its tick | new `freeRunClockIgnoresANonFiniteFramesPerTick` |
| reconfiguration | transport → free-run re-sync across an ignored period (100 → 104), i.e. the resync state `m_wasRunning` survives a rejected period | new `freeRunClockIgnoresANonFiniteFramesPerTick` |
| exhaustion | free-run frames beyond `tick_t`'s range saturate | new `freeRunClockSaturatesAtTheTickLimit` |
| audio thread | `processAudio` allocates nothing, with launches in flight (unchanged by this fix, re-run) | existing `audioThreadPathDoesNotAllocate`, `controlThreadPathDoesNotAllocate` (still pass) |
| platform | `<cmath>` / `<limits>` only, no Qt API, no `windows.h`; C++20 standard, builds on GCC/Clang/MSVC; Qt 5/Qt 6 unaffected (no Qt type added) | builds in the log folder below |

## Commands and exit codes

All logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-221-port.r2/logs/`.
Builds and tests were run in the background and waited on; the `EXIT=` line at the end of
each log is the command's own exit code (never piped).

| # | step | command | log | EXIT |
|---|---|---|---|---|
| 1 | baseline build | `cmake --build build --target SessionSchedulerTest SessionSchedulerRenderTest -j4` | `01-build-baseline.log` | 0 |
| 2 | baseline test | `cd build/tests && ctest -R SessionScheduler --output-on-failure` | `02-test-baseline.log` | 0 (2/2) |
| 3 | RED build (test only, product untouched) | `cmake --build build --target SessionSchedulerTest -j4` | `03-build-red.log` | 0 |
| 4 | RED test | `cd build/tests && ctest -R SessionSchedulerTest --output-on-failure` | `04-test-red.log` | 8 (25 passed, 2 failed) |
| 5 | GREEN build | `cmake --build build --target zene SessionSchedulerTest SessionSchedulerRenderTest -j4` | `05-build-green.log` | 0 |
| 6 | GREEN test | `cd build/tests && ctest -R SessionScheduler --output-on-failure` | `06-test-green.log` | 0 (2/2) |
| 7 | GREEN, named | `cd build/tests && ./SessionSchedulerTest freeRunClockIgnoresANonFiniteFramesPerTick freeRunClockSaturatesAtTheTickLimit` | `07-test-green-named.log` | 0 |
| 8 | step 4b: save the product diff | `git diff -- src/core/SessionScheduler.cpp > logs/fix.patch` | `08-revert.log` (`SAVE_DIFF`) | 0 |
| 9 | step 4b: revert the product change | `git apply -R logs/fix.patch` | `08-revert.log` (`APPLY_REVERSE`) | 0 |
| 10 | rebuild reverted | `cmake --build build --target zene SessionSchedulerTest SessionSchedulerRenderTest -j4` | `09-build-reverted.log` | 0 |
| 11 | RED, named (same command as 7) | `./SessionSchedulerTest freeRunClockIgnoresANonFiniteFramesPerTick freeRunClockSaturatesAtTheTickLimit` | `10-test-red-named.log` | 2 |
| 12 | restore the fix | `git apply logs/fix.patch` | `11-reapply.log` (`APPLY_FORWARD`) | 0 |
| 13 | rebuild restored | `cmake --build build --target zene SessionSchedulerTest SessionSchedulerRenderTest -j4` | `12-build-restored.log` | 0 |
| 14 | GREEN, named + family | named run, then `ctest -R SessionScheduler --output-on-failure` | `13-test-green-restored.log` | 0 / 0 |
| 15 | neighbours build | `cmake --build build --target SessionTransitionsTest SessionFollowTest -j4` | `14-build-neighbours.log` | 0 |
| 16 | neighbours test | `ctest -R '^Session(Transitions\|Follow)Test$' --output-on-failure` | `15-test-neighbours.log` | 0 (2/2) |
| 17 | gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-221-port` | `16-gates.log` | 0 (all PASS) |
| 18 | rebuild after moving the helper out of `private slots:` | `cmake --build build --target SessionSchedulerTest -j4` | `17-build-green2.log` | 0 |
| 19 | GREEN, named, final test file | `./SessionSchedulerTest ...` | `18-test-green2.log` | 0 |
| 20 | final 4b: save diff | `git diff -- src/core/SessionScheduler.cpp > logs/fix.patch` | `19-patch.log` (`SAVE_DIFF`) | 0 |
| 21 | final 4b: revert | `git apply -R logs/fix.patch` | `19-patch.log` (`APPLY_REVERSE`) | 0 |
| 22 | final 4b: rebuild reverted | `cmake --build build --target SessionSchedulerTest -j4` | `20-build-red2.log` | 0 |
| 23 | final 4b: RED, named | `./SessionSchedulerTest freeRunClockIgnoresANonFiniteFramesPerTick freeRunClockSaturatesAtTheTickLimit` | `21-test-red2.log` | 2 (2 passed = init/cleanup, 2 failed) |
| 24 | final 4b: restore | `git apply logs/fix.patch` | `22-reapply2.log` (`APPLY_FORWARD`) | 0 |
| 25 | final 4b: rebuild restored | `cmake --build build --target zene SessionSchedulerTest SessionSchedulerRenderTest -j4` | `23-build-green3.log` | 0 |
| 26 | final 4b: GREEN family | `cd build/tests && ctest -R SessionScheduler --output-on-failure` | `24-test-green3.log` | 0 (2/2) |
| 27 | neighbours rebuilt + rerun | build, then `ctest -R '^Session(Transitions\|Follow)Test$'` | `25-build-neighbours2.log`, `26-test-neighbours2.log` | 0 / 0 |
| 28 | gates (final tree) | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-221-port` | `27-gates-final.log` | 0 (all PASS) |
| 29 | final 4b: GREEN, named | `./SessionSchedulerTest freeRunClockIgnoresANonFiniteFramesPerTick freeRunClockSaturatesAtTheTickLimit` | `28-test-green-final.log` | 0 |

The RED and GREEN pair for the manifest is step 23 (`red_exit` 2) and step 29
(`green_exit` 0), same command, same test file, only the product change differing.

RED output (step 23):

```
FAIL!  : SessionSchedulerTest::freeRunClockIgnoresANonFiniteFramesPerTick() Compared values are not the same
   Actual   (scheduler.positionTicks()): -2147483648
   Expected (tick_t( 100 ))            : 100
FAIL!  : SessionSchedulerTest::freeRunClockSaturatesAtTheTickLimit() Compared values are not the same
   Actual   (scheduler.positionTicks())         : -2147483648
   Expected (std::numeric_limits<tick_t>::max()): 2147483647
Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 1ms
EXIT=2
```

## Registration

No new files. `src/core/SessionScheduler.cpp` is in `tests/fork-sources.txt:2303` and
`tests/src/core/SessionSchedulerTest.cpp` in `tests/fork-sources.txt:3101`; both are fork
files, so `tests/upstream-modifications.txt` is untouched. The `fork-sources` gate passed
(`logs/27-gates-final.log`, exit 0).

## Self-check

* **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Step 23: `git apply -R logs/fix.patch`, rebuild exit 0, named run exit **2** with both new
  tests failing (`21-test-red2.log`). Step 29: `git apply logs/fix.patch`, rebuild exit 0,
  named run exit **0** (`28-test-green-final.log`). Step 26: the whole `-R SessionScheduler`
  family exit 0 (2/2, `24-test-green3.log`).
* **The test is deterministic.** It injects the clock: a `SessionClockContext` with
  `transportRunning`, `positionTicks` and `framesPerTick` set by the test (`clock( 100 )`,
  `framesPerTick = NaN / inf / 0 / -4 / 1.0e-20f`), one `processAudio( ctx, 16 )` call per
  step. No sleeps, no wall clock, no threads, no production-timing seam. The existing
  `sessionClockFreeRunsWhileTheTransportIsStopped` uses the same style.
* **The fix is at the cause and complete.** The cause is the unchecked conversion in
  `advanceClock` (`src/core/SessionScheduler.cpp:434-449`); the value is never converted
  again elsewhere (`framesPerTick` has exactly three readers, all in this function). Both
  callers (`:349`, `:474`) are guarded. The wider type the value flows into is
  `m_positionTicks` (`tick_t`), and the saturated value is back in that type's domain. The
  launch side that consumes `positionTicks` was checked: `launchTickAt()` clamps at/below 0
  and the Repeat retrigger guard was fixed separately (commits `677c8460b9`, `5a8e1e5979`),
  so a saturated position cannot wrap there.
* **No collateral damage.** The guard only rejects non-finite and non-positive rates, which
  previously produced undefined behaviour; every finite positive rate takes exactly the old
  path, and no project-file, save or load code is touched (the scheduler state is not
  persisted). Existing callers that legitimately exceed `INT32_MAX` do not exist: the
  saturated value is the domain's maximum. The baseline run (`02-test-baseline.log`) and the
  neighbour run (`26-test-neighbours2.log`) are green.
* **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so the last ASK does not apply; the
  evidence that it was not fixed is the base-version code at
  `e7d694fc07:src/core/SessionScheduler.cpp:431,442-443` and the RED runs above.

## Other findings

* `launchTickAt()` (`src/core/SessionScheduler.cpp:68`) computes
  `( ctx.positionTicks + quantum - 1 ) / quantum * quantum` in `tick_t`; a position near
  `INT_MAX` overflows there. It is pre-existing (the transport already publishes positions
  up to `tick_t`'s maximum through `Song::processNextBuffer`) and is not part of this
  finding, so it is not changed here.
* The same defect was fixed on the accepted branch `bugs/qwen-new-p16-221` (`e935a50a63`,
  report `docs/qwen-fixes-2026-10/cluster-new-p16-221.md`): this port duplicates the fix and
  the regression because that commit is not an ancestor of this branch.
