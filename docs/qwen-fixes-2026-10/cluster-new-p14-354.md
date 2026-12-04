NEEDS-CONTEXT

# Cluster new-p14-354 - Frozen-take tick subtraction can overflow

Finding: `src/core/Track.cpp` (Luna patrol "BUG 16", historical lines ~260 and ~1640).

## Verdict

**NEEDS-CONTEXT.** The defect is real (signed-overflow undefined behaviour) and the cause-level fix is in the
commit, but I could not build a regression test that FAILS without it in this tree, which the job requires for
FIXED. Evidence below; the question for the owner is at the end.

## What is real and what is already fixed

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).
- **Source-frame half (the "~1640" location): ALREADY-FIXED on this branch.** `Track::playFrozenTake` maps every
  pass through `Track::frozenTakeSourceFrame` (`src/core/Track.cpp:1587-1592`, called at `:1648` and `:1656`),
  which calls `BounceInPlace::framesBetweenTicks`; that widens before subtracting
  (`src/core/BounceInPlace.cpp:330-331`, cluster new-p16-307, `docs/qwen-fixes-2026-10/cluster-new-p16-307.md`).
  `frozenTakeSilencesSource` (`Track.cpp:1579-1584`) only compares ticks. `static_cast<int>(sourceIn/sourceOut)` at
  `:1681-1682` is safe because the `sourceIn >= sourceOut` refusal at `:1659` and `sourceOut <= buffer size` bound both.
- **Capacity half (the "~260" location): REAL.** `Track::updateFrozenVoiceCapacity` (`src/core/Track.cpp:382-400`)
  computed `m_frozen.endTicks - m_frozen.startTicks` and `loopEnd - loopBegin` in `tick_t`. The guards at `:387-388`
  make each difference positive, but INT32_MIN..INT32_MAX is 2^32 - 1 apart, so the subtraction overflows `int32`
  (UB). The other writers/readers of the endpoints (`Track.cpp:792-794` save, `:1453-1454` install, `:1512` load via
  `parseTick`) only store or compare them; `ControlCommandsRenderBounce.cpp:111` only reports `endTicks`.

## Fix

`src/core/Track.cpp:393-398`: both spans are taken as `std::int64_t` differences before the unsigned conversion.
For every input that did not overflow the value is identical, so the allowance and every saved or loaded project
behave exactly as before. Control-thread code only; nothing on the audio thread changes; no command added.

## Why this is not FIXED: no honest RED

The shipped config (`RelWithDebInfo`, GCC, `build/CMakeCache.txt`) compiles the old code to the *correct* value:
`objdump -d` of the base object shows `sub %esi,%eax` (32-bit) followed by `sub $0x1,%rax; div %rcx`. A 32-bit write
zero-extends, so the optimiser, which may assume no overflow, produces 2^32 - 1 and the observable pass allowance is
right. After the fix the same function does `sub %rsi,%rax; movslq ...; sub %rdx,%rcx`. The wrong value shows only
at -O0 (sign extension), on another compiler, or under UBSan. `Track.cpp` lives in the `lmmsobjs` OBJECT library
(`src/CMakeLists.txt:137`) that every test and `zene` link, so a per-test UBSan copy would duplicate its symbols,
and instrumenting `lmmsobjs` would change the product build. A helper extracted into a new header would make the
red run fail only because the helper is missing, which the review rules reject.

So the test I added, `tests/src/core/FrozenTakeCapacityTest.cpp` (registered in `tests/CMakeLists.txt`,
`tests/all-sources.txt`, `tests/fork-sources.txt`, `tests/upstream-modifications.txt`), is a **characterisation test
that passes both before and after the fix** in this tree. It drives the real path (`Track::freezeTo` with the
song loop set, then `Track::play` with a mute/unmute between passes, counting how many overlapping passes start before
one is refused):

- `shortLoopRaisesTheAllowanceAboveEight`: take 0..4800, loop 0..480, expects 10 passes.
- `fullRangeTakeKeepsTheEightPassAllowance`: take INT32_MIN..INT32_MAX, loop 0..1e9, expects 8.
- `fullRangeLoopKeepsTheEightPassAllowance`: take 0..4800, loop INT32_MIN..INT32_MAX, expects 8.

It would fail without the fix on a build where the wrapped value is used (-O0 or MSVC Debug), but I did not run such
a build and make no claim about it.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-354.r1/logs`)

- RED run, base `Track.cpp`: `cmake --build build --target zene` EXIT=0 (`red-build-zene.log`);
  `cmake --build build --target FrozenTakeCapacityTest -j4` EXIT=0 (`red-build-2.log`; the first try, `red-build.log`,
  failed EXIT=2 on a missing `#include "FrozenTakeCapacityTest.moc"`, which I then added);
  `cd build/tests && ctest -R FrozenTakeCapacityTest --output-on-failure` **EXIT=0, 3 slots passed**
  (`red-test.log`). That is the evidence the test does not distinguish the base from the fix here.
- `green-build.log` / `green-test.log` were taken before my edit applied (the first edit failed on indentation), so
  they are the base again: EXIT=0 / EXIT=0. Ignore them as fix evidence.
- GREEN run, with the fix: `cmake --build build --target zene FrozenTakeCapacityTest FrozenTakeHandoffTest
  FrozenTakeRoundTwoTest -j4` EXIT=0 (`green-build-2.log`); `cd build/tests && ctest -R FrozenTake --output-on-failure`
  EXIT=0, `FrozenTakeHandoffTest`, `FrozenTakeRoundTwoTest`, `FrozenTakeCapacityTest` all passed (`green-test-2.log`).
- Step 4b (reverse/re-apply `fix.patch`) was not run as a separate step: the red run above is the base code, and it
  passed, so the "must FAIL" condition is not met. `fix.patch` holds the product diff.
- Gates: see the Self-check section.

## Question for the owner

Either accept a UBSan/-O0 proof (for example a `-fsanitize=signed-integer-overflow` build of `lmmsobjs` in CI), or
say how a regression test should fail on the RelWithDebInfo tree. Until then this stays NEEDS-CONTEXT.

## Other findings

- `tests/src/core/FrozenTakeHandoffTest.cpp` (557 lines) and `FrozenTakeRoundTwoTest.cpp` (563) are over 500 lines;
  I added no lines to either and put the new test in its own file.

Delegation: Haiku was unavailable this session; one DeepSeek call tried the red build and was blocked (the shim refuses
configure and the log folder is read-only for it), so I ran every build and test myself.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, RESULT: PASS (all eight
rows: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures,
complexity, file-length; `gates-2.log`). The first run, `gates.log`, EXIT=1: the new test and report were not yet
staged, so the manifests did not derive them; staging them fixed it.

## Self-check

- **Test fails with the product change reverted and passes with it?** No, and I do not claim it. Reverted (base):
  `ctest -R FrozenTakeCapacityTest` EXIT=0, 3 passed (`red-test.log`). With the fix: `ctest -R FrozenTake` EXIT=0
  (`green-test-2.log`). The old code is UB, but GCC -O2 emits the correct 32-bit-then-zero-extend value (disassembly above),
  so no behaviour assertion can fail in this tree. This is why the verdict is NEEDS-CONTEXT, not FIXED.
- **Deterministic?** Yes. No sleeps, timers or threads: the test sets the song loop points, installs the take with
  `Track::freezeTo`, and ends each pass by toggling the track's mute model (the take's own pass-latch reset), then counts
  `Track::play` results. Inputs are fixed ticks; the engine is not started (`stopProcessing`, deterministic worker mode).
- **Cause and siblings:** `updateFrozenVoiceCapacity` is the only function that subtracts the take or loop endpoints in
  `tick_t`. Its three callers (`Track.cpp:1461`, `:1551`, `Song.cpp:345`) pass `tick_t` values and are unchanged. The
  frame mapping siblings (`frozenTakeSourceFrame`, `BounceInPlace::framesBetweenTicks`) were already widened
  (new-p16-307); `frozenTakeSilencesSource` and `playFrozenTake` window checks only compare.
- **Collateral damage:** none. The widened difference equals the old one wherever the old one did not overflow, the
  guards at `Track.cpp:387-388` still apply, and no limit or check was added, so saved projects and loaded takes
  (`parseTick`, `Track.cpp:224-234`) behave as before. No audio-thread code, no command, no undo change.
- **ALREADY-FIXED / FALSE-POSITIVE:** not my verdict for the capacity half; for the source-frame half see the
  ALREADY-FIXED evidence above (`Track.cpp:1587-1592`, `BounceInPlace.cpp:330-331`).
