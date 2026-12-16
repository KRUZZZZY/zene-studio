ALREADY-FIXED

# Cluster 3736: extreme bounce ranges overflow tick subtraction

## The finding, and where it went

The finding's site is `src/core/BounceInPlace.cpp:224`; commit `65ef9cf4d8` (the 0.5.0 W2/W3
train) shows that line exactly:

```cpp
const qint64 wanted = static_cast<qint64>(std::llround((range.end - range.start) * framesPerTick));
```

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so `range.end - range.start` for
`INT32_MIN..INT32_MAX` was signed overflow (in practice it wrapped to -1 tick), and the trim
length came out as one tick's frames instead of `2^32 - 1` ticks' worth.

That expression no longer exists. `git log --oneline -S 'range.end - range.start' --
src/core/BounceInPlace.cpp` lists only `0ee78abed4` (introduced it) and `57980beef4` (folded it
into `framesBetween`). Today the trim length is computed by the shared tick-to-frame function:

- `src/core/BounceInPlace.cpp:399-400` — `next.wantedFrames` =
  `BounceInPlace::framesBetweenTicks(range.start, range.end, ...)`.
- `src/core/BounceInPlace.cpp:331` — the non-tempo-map branch subtracts WIDE:
  `return static_cast<float>(static_cast<qint64>(to) - static_cast<qint64>(from)) * framesPerTick;`
  with the comment “the span is taken wide: INT32_MIN to INT32_MAX is 2^32 - 1 ticks, which a
  tick_t subtraction overflows.”

The wide subtraction landed in `2971bea67e` “fix(new-p16-307): widen tick span before frame
conversion in framesBetweenTicks” (2026-10-27). Proof it is on this branch:
`git merge-base --is-ancestor 2971bea67e HEAD` → EXIT 0.

A regression test for exactly this case already exists:
`tests/src/core/BounceInPlaceTest.cpp:562` `framesBetweenTicksSpansTheWholeTickRange`. It asserts
that `INT32_MIN..INT32_MAX` at `framesPerTick = 100` is positive and equals
`4294967295 * 100` within `1e-6`, that the reverse span is its negation, and that an ordinary span
(`24..120`) is still exactly `96 * 100`.

## Evidence run in this session

All paths are in the worktree; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/3736.r1/logs`.

1. Baseline at HEAD (`8e48d6bd35`, the shipped fix in place):

   ```
   cmake --build build --target BounceInPlaceTest -j4        # logs/build-1.log, EXIT=0
   cd build/tests
   ctest -R BounceInPlaceTest --output-on-failure            # logs/test-1.log,  EXIT=0
   ```

   `1/1 Test #37: BounceInPlaceTest ... Passed`.

2. Proof the existing test catches the defect. `logs/fix.patch` is the inverse of the shipped
   fix (it removes the wide conversion and restores `(to - from) * framesPerTick`), produced with
   `git diff -- src/core/BounceInPlace.cpp > .../logs/fix.patch` → EXIT 0.

   ```
   cmake --build build --target BounceInPlaceTest -j4        # logs/build-2.log, EXIT=0
   cd build/tests
   ctest -R BounceInPlaceTest --output-on-failure            # logs/test-2.log,  EXIT=8
   ```

   `FAIL! : BounceInPlaceTest::framesBetweenTicksSpansTheWholeTickRange() 'forward > 0.0'
   returned FALSE. (-100)` at `tests/src/core/BounceInPlaceTest.cpp(572)`; totals
   `16 passed, 1 failed`.

3. Restore the shipped fix and re-run:

   ```
   git apply -R .../logs/fix.patch                           # logs/apply-reverse.log, EXIT=0
   cmake --build build --target BounceInPlaceTest -j4        # logs/build-3.log, EXIT=0
   cd build/tests
   ctest -R BounceInPlaceTest --output-on-failure            # logs/test-3.log,  EXIT=0
   ```

   `git status --porcelain` is empty after the restore; the product file matches HEAD again.

4. Gates (procedure step 5):

   ```
   python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py \
       /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-3736
   # before the report commit: logs/gates.log,   EXIT=0, 0 changed files
   # after the report commit:  logs/gates-2.log, EXIT=0, 1 changed file
   ```

   Both runs: fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
   check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item),
   file-length PASS (no new item); `RESULT: PASS`. The only file this unit adds is this Markdown
   report, which no gate measures.

5. Pre-submit check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
   <worktree> 3736` → `logs/submit.log`, EXIT=0, `RESULT: PASS - submit` (no FAIL rows).

No product file is changed by this unit: the defect was fixed on this line on 2026-10-27, and the
only change here is this report.

## Callers and siblings checked

- `src/core/BounceInPlace.cpp:397-398` — the trim window's start frame uses the same
  `framesBetweenTicks`, so a negative start cannot wrap into a bogus positive frame either.
- `src/core/Track.cpp:1587-1592` — `Track::frozenTakeSourceFrame` (frozen-take playback, the
  reachable path the fix's commit names) calls the same function; `Track.cpp:1646-1657` maps both
  ends of the take through it and notes the widened branch.
- `src/core/ClipConsolidate.cpp:190` — the same tick-span pattern outside bounce is already taken
  wide (`static_cast<double>(end) - start`, with its own comment).
- `src/core/ControlBounceSupport.cpp:78-85` — command callers already refuse `start < 0`,
  `end <= start` and `end > MaxSongLength`, so the direct-API path is the only one that can reach
  the extremes, and it is the path the test drives.
- `src/core/BounceInPlace.cpp:549-551` — `trimWav` still refuses a negative start frame or frame
  count, so a range that begins before tick 0 is refused rather than silently trimmed.
- `src/core/BounceInPlace.cpp:339-350` — the inverse (`ticksAfterFrames`) saturates at the tick
  range (cluster new-p16-308), so the result's end tick cannot come back negative.

## Self-check

1. **Regression test FAILS with the product change reverted and PASSES with it.** With the wide
   subtraction removed (`logs/fix.patch` applied), `ctest -R BounceInPlaceTest` exits 8 and
   `framesBetweenTicksSpansTheWholeTickRange` fails at
   `tests/src/core/BounceInPlaceTest.cpp:572` with `forward = -100` (`logs/test-2.log`). With the
   shipped line restored, the same command exits 0 (`logs/test-3.log`); it also exits 0 at HEAD
   before any temporary edit (`logs/test-1.log`).
2. **Deterministic.** No clock, sleep, timer or thread: the test's inputs are
   `std::numeric_limits<tick_t>::min()/max()`, `framesPerTick = 100.0f`, an inactive `TempoMap`,
   `globalTempo = 120`, `sampleRate = 44100`, and it compares exact/relative values. The reverse
   run above gives the same single failure every time it is applied.
3. **At the cause and complete.** The overflow was the subtraction inside
   `framesBetweenTicks`, and that is where the fix is (`src/core/BounceInPlace.cpp:331`), shared by
   the trim window and frozen-take playback. Siblings listed above are consistent: the one other
   tick-span site (`ClipConsolidate.cpp:190`) is already wide, the command front end refuses
   out-of-range values, and `trimWav` refuses a negative window rather than copying it.
4. **No collateral damage.** This unit changes no product code and no data format: the saved file,
   the command schema and the render arguments are untouched. For in-range ticks the wide
   conversion returns the same value bit for bit, which the test itself asserts for `24..120`, and
   the other 14 cases in `BounceInPlaceTest` (plus `initTestCase` and `cleanupTestCase`; including
   `finishedRenderRangeIsUnchangedForOrdinaryAudio` and
   `finishedRenderKeepsItsRangeInsideTheTickRange`) pass in `logs/test-3.log`. No new limit or
   check is added, so no other caller is narrowed.
5. **ALREADY-FIXED evidence.** `src/core/BounceInPlace.cpp:331` holds the wide subtraction;
   `src/core/BounceInPlace.cpp:399-400` is the trim length that used to be the overflowing
   expression; `include/LmmsTypes.h:35` is `using tick_t = std::int32_t;`; the fix commit is
   `2971bea67e`, an ancestor of HEAD (`git merge-base --is-ancestor 2971bea67e HEAD`, EXIT 0);
   `tests/src/core/BounceInPlaceTest.cpp:562` is its regression test, shown red then green above.

Realtime: `framesBetweenTicks` is arithmetic only — no allocation, lock, wait, logging or I/O.
`prepareRenderTracks` calls it on the caller thread before the child render starts, and
`Track::frozenTakeSourceFrame` is `noexcept` playback arithmetic; this unit adds no code to either
path.

## Other findings

Not investigated and not changed here (outside this cluster):

- `src/core/ControlCommandsRange.cpp:184` casts a clip's `end - start` tick span to `int` for a
  fade length.
- `src/core/AutomationClipTransforms.cpp:261` computes `static_cast<double>(end - start)` with the
  subtraction still in the narrow tick type.
