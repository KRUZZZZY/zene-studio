FIXED

# Cluster new-p14-354 - Frozen-take tick subtraction can overflow

Finding: `src/core/Track.cpp` (Luna patrol "BUG 16", historical lines ~260 and ~1640).

## Verdict

**FIXED.** The capacity half is real signed-overflow undefined behaviour and is fixed at the cause; the
source-frame half was already fixed on this branch. Round 2 adds a regression that fails on the original code and
passes with the fix in the configured RelWithDebInfo/GCC build (round 1's behavioural slots passed both ways).

## What is real and what is already fixed

- `tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).
- **Source-frame half (the "~1640" location): ALREADY-FIXED on this branch.** `Track::playFrozenTake` maps every pass
  through `Track::frozenTakeSourceFrame` (`src/core/Track.cpp:1591-1596`, called at `:1652` and `:1660`), which calls
  `BounceInPlace::framesBetweenTicks`; that widens before subtracting (`src/core/BounceInPlace.cpp:330-331`, cluster
  new-p16-307). `frozenTakeSilencesSource` (`Track.cpp:1583-1588`) and the window checks at `:1613-1615` only compare ticks.
  `static_cast<int>(sourceIn/sourceOut)` at `:1685-1686` is safe: `sourceIn >= sourceOut` is refused at `:1663` and
  `sourceOut` is bounded by the buffer size.
- **Capacity half (the "~260" location): REAL.** `Track::updateFrozenVoiceCapacity` (`src/core/Track.cpp:382-404`)
  subtracted `m_frozen.endTicks - m_frozen.startTicks` and `loopEnd - loopBegin` in `tick_t`. The guards at `:387-388`
  make each difference positive, but INT32_MIN..INT32_MAX is 2^32 - 1 apart, so the subtraction overflows int32 (UB).
  Other users of the endpoints (`Track.cpp:798` save, `:1370-1372`, `ControlCommands*.cpp`) only store, compare or report.

## Fix (commit 720253e829, unchanged in round 2)

`src/core/Track.cpp:393-398`: both spans are taken as `std::int64_t` differences before the unsigned conversion. For
every input that did not overflow the value is identical, so the allowance and every saved or loaded project behave as
before. Control-thread code only; nothing on the audio thread changes; no command added.

## Why a playback assertion cannot see it, and what the regression does instead

GCC -O2 compiles the old code to the correct value (`sub %esi,%eax` then a zero-extending 64-bit `sub $1`), so no
assertion on the pass allowance can fail on the base here; round 1's three behavioural slots passed both ways and were
sent back for that. The undefined behaviour is nevertheless in the object code once instrumented, so the new slot
asks the compiler:

- `tests/CMakeLists.txt` adds the OBJECT library `TrackSpanUbsanProbe`. It compiles the product's own
  `src/core/Track.cpp` (not a copy) with the lmmsobjs includes, definitions and options plus
  `-O2 -fsanitize=signed-integer-overflow`. It is a dependency of `FrozenTakeCapacityTest`, so building the test
  rebuilds it from the current `Track.cpp` (a reverted product file therefore reverts the probe too). It is registered
  only on Linux with GCC/Clang and GNU `objdump` present; it is not linked into any binary.
- `FrozenTakeCapacityTest::capacitySpansNeedNoSignedTickSubtraction` runs
  `objdump -dr --disassemble=_ZN4lmms5Track25updateFrozenVoiceCapacityEbii` on that object and requires the function
  to be present and to reference no `__ubsan_handle_*` symbol. Each take or loop span still taken as a `tick_t`
  subtraction leaves one `__ubsan_handle_sub_overflow` call (the base has two: the take span and the loop span); the
  widened int64 differences of sign-extended int32 operands cannot overflow, so the checks fold away (the fix has none).
  No timing, sleeps, threads or helper added by the fix; the test builds and runs against the base.
- The three round 1 slots stay as behaviour guards (10 passes for a 4800-tick take under a 480-tick loop; 8 for the
  INT32_MIN..INT32_MAX take and for the INT32_MIN..INT32_MAX loop).

Before wiring it into CMake I confirmed the same thing by hand: Track.cpp (fix) and Track.cpp (base, `git show
HEAD~1:...`) compiled with the probe flags into `logs/probe/`; the fix disassembly has no `ubsan`, the base has two
`R_X86_64_PLT32 __ubsan_handle_sub_overflow` relocations.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-354.r2/logs`)

- `fix.patch` = `git diff HEAD~1 HEAD -- src/core/Track.cpp` (the product change only; the fix was committed in round 1).
- GREEN, fix present: `cmake --build build --target FrozenTakeCapacityTest -j4` EXIT=0 (`green-build-4.log`);
  `cd build/tests && ctest -R '^FrozenTakeCapacityTest$' --output-on-failure` EXIT=0, 1/1 passed (`green-test-4.log`);
  running the binary showed 6 passed (initTestCase, the four slots, cleanupTestCase), 0 failed.
- RED, `git apply -R fix.patch` (EXIT=0), then `cmake --build build --target FrozenTakeCapacityTest -j4` EXIT=0
  (`red-build-3.log`); `ctest -R '^FrozenTakeCapacityTest$' --output-on-failure` **EXIT=8, 0 of 1 passed**
  (`red-test-3.log`): `FAIL! : FrozenTakeCapacityTest::capacitySpansNeedNoSignedTickSubtraction()
  '!listing.contains(QStringLiteral("__ubsan_handle_"))' returned FALSE`; the other slots passed.
- GREEN again, `git apply fix.patch` (EXIT=0), then `cmake --build build --target zene FrozenTakeCapacityTest
  FrozenTakeHandoffTest FrozenTakeRoundTwoTest -j4` EXIT=0 (`green-build-5.log`); `ctest -R '^FrozenTake'
  --output-on-failure` EXIT=0, 3/3 passed (`green-test-5.log`).
- Gates and completion check: see the Gates and Self-check sections.

## Other findings

- `tests/src/core/FrozenTakeHandoffTest.cpp` (557 lines) and `FrozenTakeRoundTwoTest.cpp` (563) are over 500 lines; I
  added no lines to either.

Delegation: Haiku ran every build and ctest run (four starts: one hit a CMake mistake of mine - the probe had AUTOMOC on
and produced two objects - then the green, red and family-green runs); I read each log line I cite. DeepSeek was not used.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` EXIT=0, RESULT: PASS (all eight rows:
fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity,
file-length; `gates-3.log`).

## Self-check

- **Test fails with the product change reverted and passes with it?** Yes: reverted `ctest -R '^FrozenTakeCapacityTest$'`
  EXIT=8 (`red-test-3.log`, FAIL at `FrozenTakeCapacityTest.cpp` `capacitySpansNeedNoSignedTickSubtraction`); with the fix
  EXIT=0 (`green-test-4.log`, `green-test-5.log`).
- **Test calls only code that exists on the base?** Yes: it reads the object compiled from `src/core/Track.cpp` itself; the red
  build exited 0 and the red run failed on its behaviour assertion, not on a missing symbol.
- **Deterministic?** Yes: no sleeps, timers, threads or clocks; the objdump slot reads a compiled object, and the three
  behaviour slots use fixed ticks with the engine stopped (deterministic worker mode).
- **Cause and siblings:** `updateFrozenVoiceCapacity` is the only function that subtracts the take or loop endpoints in
  `tick_t`; its callers pass `tick_t` and are unchanged; the frame-mapping siblings were already widened (new-p16-307).
- **Collateral damage:** none. The widened difference equals the old one wherever the old one did not overflow; no limit or
  check added, so saved projects and loaded takes behave as before. No audio-thread code, no command, no undo change.
  The probe object library is not linked into any binary and is only configured on Linux with GCC/Clang and objdump.
- **Skips:** none (the objdump slot is compiled out by `#ifdef` where the probe is not configured; no QSKIP).
