FIXED

# cluster new-p18-17 — `Controller::runningTime()` truncated elapsed time to whole seconds

## The finding and what the code said

`Controller::runningTime()` (declared `include/Controller.h:133`, defined `src/core/Controller.cpp:256`)
is documented as "Get position in seconds" (`src/core/Controller.cpp:255`). Before this change its
whole body was:

```cpp
return runningFrames() / Engine::audioEngine()->outputSampleRate();
```

`runningFrames()` returns `f_cnt_t` = `std::uint64_t` (`include/LmmsTypes.h:43`,
`src/core/Controller.cpp:248`) and `AudioEngine::outputSampleRate()` returns `sample_rate_t` =
`std::uint32_t` (`include/AudioEngine.h:404`, `include/LmmsTypes.h:42`). Both operands are integral,
so C++ performed an integer division and the quotient was rounded DOWN before the implicit
conversion to the `float` return type. At 44,100 Hz and 256 frames per period that is `0.0` for the
first 256 periods and `1.0` until the second second — the symptom the finding describes. The finding
is REAL; its historical line number (`~160`) has moved to 256 on this branch.

In-tree callers of `runningTime()`: none (`grep runningTime` over the worktree matches only
`src/core/Controller.cpp`, `include/Controller.h` and `tests/src/core/ControllerSurfaceTest.cpp`).
The function is public API of the controller surface, so the defect is in the value it hands out,
not in a call site; no caller had to be changed. `Controller::runningFrames()` (used by
`src/gui/widgets/FloatModelEditorBase.cpp:602` as `% (256 * 4)`) is untouched and keeps its exact
integer meaning.

## The fix

`src/core/Controller.cpp:261-262` (with the reason in the comment above it) — convert one operand before dividing, so the quotient keeps its
fraction:

```cpp
return static_cast<float>(static_cast<double>(runningFrames()) /
	static_cast<double>(Engine::audioEngine()->outputSampleRate()));
```

That is the same form the tree's other frames-to-seconds conversions already use:
`src/core/MidiClock.cpp:270-277` (`1000.0 * static_cast<double>(framesPerPeriod) /
static_cast<double>(rate)`) and `src/core/AudioEngine.cpp:1128-1129`
(`static_cast<double>(m_framesPerPeriod) / rate`). Those siblings were checked and needed no change;
they were already correct, and this was the outlier.

No header declaration changed (`static float runningTime();` keeps its signature), so no other
target had to be rebuilt for an ABI change; `ControllerSurfaceTest` is the only consumer of the
value besides external code. Nothing was added to the audio thread: the function makes no
allocation, takes no lock, does no I/O and logs nothing, and it has no render-path caller. No
command, no undo step and no save/load format is touched — old projects load and render exactly as
before.

## Test matrix (written before the edit)

| Path | What is injected / exercised | Result |
| --- | --- | --- |
| Normal path | `s_periods = 1` (one period = 256 frames at 44,100 Hz = 0.005805 s) read through `runningTime()` | `runningTimeIsFractionalWithinTheFirstSecond` |
| Progress / quantization | `s_periods = 1` then `2`; the clock must advance by one period, not by zero | `runningTimeAdvancesByOnePeriodNotByOneSecond` |
| Exhaustion | period count beyond `UINT_MAX` frames (2^32 frames = 97391.55 s), expectation now exact instead of truncating | existing `runningFrameCountDoesNotWrapAtUnsignedIntLimit` |
| Reconfiguration | sample rate and frames-per-period are read from the live engine on every call; no cached seconds value exists, so a device reconfiguration is picked up on the next call | by construction (`src/core/Controller.cpp:261-262`) |
| Audio thread | function has no render-path caller; pure arithmetic on two atomics, no allocation/lock/log | see Self-check |
| Platforms | `std::uint64_t`/`double` arithmetic and `static_cast` only; no Qt-6-only API, no `windows.h`, no `std::filesystem` | builds under the same Qt-shipped test target |

The clock is INJECTED through `RunningFrameCountProbeController::setPeriods()` (the seam the
existing frame-width test already uses, `tests/src/core/ControllerSurfaceTest.cpp:126-129`), so the
tests carry no wall-clock timing, no sleeps and no races.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-17.r1/logs`.

### 1. Baseline before any edit

```
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-1-baseline.log 2>&1   EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure > logs/test-1-baseline.log 2>&1   EXIT=8
```

That baseline run already fails ONE slot, `TemplatesSaveListReadAndApply` (`saveTemplate()`
returns FALSE), before any change of mine — see "Other findings".

### 2. RED — new test, product code untouched

```
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-2-red.log 2>&1          EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure > logs/test-2-red.log 2>&1   EXIT=8
```

```
FAIL!  : ControllerSurfaceTest::runningTimeIsFractionalWithinTheFirstSecond() 'onePeriod > 0.0f' returned FALSE. (a period of 256 frames at 44100 Hz answers 0 s)
FAIL!  : ControllerSurfaceTest::runningTimeAdvancesByOnePeriodNotByOneSecond() 'std::fabs((second - first) - step) <= step * 1e-5f' returned FALSE. (a period advanced the clock by 0 s, expected 0.00580499 s)
```

### 3. GREEN — fix applied

```
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-3-green.log 2>&1         EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure > logs/test-3-green.log 2>&1   EXIT=8
```

```
PASS   : ControllerSurfaceTest::runningTimeIsFractionalWithinTheFirstSecond()
PASS   : ControllerSurfaceTest::runningTimeAdvancesByOnePeriodNotByOneSecond()
Totals: 18 passed, 1 failed, 0 skipped, 0 blacklisted, 508ms
```

The single remaining failure is the pre-existing `TemplatesSaveListReadAndApply` (same slot, same
line, same message as the baseline). The ctest family exit is 8 only because of it; the two new
slots are green. To get an exit code that is not polluted by that unrelated environment failure,
both proof runs below also invoke the two slots directly from `build/tests`.

### 4b. Proof that the test catches the bug (product hunks reverted)

```
git diff -- src/core/Controller.cpp > logs/fix.patch                             EXIT=0
git apply -R logs/fix.patch                                                     EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-4-reverted.log 2>&1   BUILD_EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure > logs/test-4-reverted.log 2>&1   CTEST_EXIT=8
git apply logs/fix.patch                                                        EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-5-restored.log 2>&1   BUILD_EXIT=0
cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure > logs/test-5-restored.log 2>&1   CTEST_EXIT=8
```

`test-4-reverted.log` shows both new slots failing with the fix reverted; `test-5-restored.log`
shows both passing (and only the pre-existing failure left).

The same cycle, run per slot so the exit code is the slots' own:

```
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond \
    runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-6-slots-green.log 2>&1   GREEN_EXIT=0
git apply -R logs/fix.patch                                                          REVERT_EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-6-red.log 2>&1    BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond \
    runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-7-slots-red.log 2>&1     RED_EXIT=2
git apply logs/fix.patch                                                             RESTORE_EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-7-green.log 2>&1  BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond \
    runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-8-slots-green.log 2>&1   GREEN2_EXIT=0
```

`test-7-slots-red.log`: `Totals: 2 passed, 2 failed, 0 skipped, 0 blacklisted, 491ms` — the two
failures are the two new slots, with the messages quoted under RED.
`test-8-slots-green.log`: `Totals: 4 passed, 0 failed, 0 skipped, 0 blacklisted, 497ms`.

Each new slot on its own, so each has its own exit code (same cycle, one run per slot):

```
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond > logs/test-9-slot1-green.log 2>&1    SLOT1_GREEN_EXIT=0
cd build/tests && ./ControllerSurfaceTest runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-10-slot2-green.log 2>&1    SLOT2_GREEN_EXIT=0
git apply -R logs/fix.patch                                                                                                  REVERT_EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-8-red.log 2>&1                                            BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond > logs/test-11-slot1-red.log 2>&1       SLOT1_RED_EXIT=1
cd build/tests && ./ControllerSurfaceTest runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-12-slot2-red.log 2>&1      SLOT2_RED_EXIT=1
git apply logs/fix.patch                                                                                                     RESTORE_EXIT=0
cmake --build build --target ControllerSurfaceTest -j4 > logs/build-9-restored.log 2>&1                                       BUILD_EXIT=0
cd build/tests && ./ControllerSurfaceTest runningTimeIsFractionalWithinTheFirstSecond \
    runningTimeAdvancesByOnePeriodNotByOneSecond > logs/test-13-both-restored.log 2>&1                                        BOTH_EXIT=0
```

`test-11-slot1-red.log` fails only `runningTimeIsFractionalWithinTheFirstSecond` (`Totals: 2
passed, 1 failed`); `test-12-slot2-red.log` fails only
`runningTimeAdvancesByOnePeriodNotByOneSecond` (`Totals: 2 passed, 1 failed`);
`test-13-both-restored.log` is `Totals: 4 passed, 0 failed`.

### 5. Gates

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1   GATES_EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1   GATES_EXIT=0
```

`gates-1` ran with the product fix, the test and the ledger line staged in the working tree (3
changed files); `gates-2` ran again after this report was written (4 changed files). Both tables are
identical:

```
feature-check kads-new-p18-17 (base 34b5e30a2, 3 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
GATES_EXIT=0
```

`tests/upstream-modifications.txt` gained one line naming this cluster for the inherited
`src/core/Controller.cpp` (the file already had a reason line; the new line records this one). No
new product file, so `tests/fork-sources.txt` is unchanged; the changed test file is already
registered (`tests/all-sources.txt`).

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
See step 4b: reverted, the two slots run `RED_EXIT=2` together and `SLOT1_RED_EXIT=1` /
`SLOT2_RED_EXIT=1` one at a time (each log names its own failing slot); restored,
`GREEN2_EXIT=0`, `SLOT1_GREEN_EXIT=0`, `SLOT2_GREEN_EXIT=0`, `BOTH_EXIT=0`. The ctest-level cycle shows the same: `test-4-reverted.log` EXIT=8 with the two new
failures, `test-5-restored.log` EXIT=8 with only the pre-existing template failure. The product hunk
is `src/core/Controller.cpp` only (`logs/fix.patch` holds exactly that diff).

**2. The test is deterministic.** The clock is injected, not waited for: the tests call
`RunningFrameCountProbeController::setPeriods(n)` (public seam over the static atomic `s_periods`,
`tests/src/core/ControllerSurfaceTest.cpp:126-129`) and read `Controller::runningTime()`
synchronously; no timers, sleeps, threads or wall-clock reads are involved. The expected values are
computed from `AudioEngine::framesPerPeriod()` and `outputSampleRate()` with an explicit relative
tolerance of `1e-5`, which is far tighter than one period (0.0058 s vs a truncating 0.0).
Note on the pre-existing expectation in `runningFrameCountDoesNotWrapAtUnsignedIntLimit`: it
computed its expected seconds with the same integer division, i.e. it mirrored the bug; it now
divides in double like the product code. `QCOMPARE` on floats is `qFuzzyCompare` (relative 1e-5), so
that slot alone could not see the truncation at 97391 s — which is exactly why the new tests assert
with an explicit tolerance instead of `QCOMPARE`.

**3. The fix is at the cause and complete; every caller and sibling checked.** The cause is the
integer division inside `runningTime()` itself; the fix is there and nowhere else. Callers: none
in-tree (grep `runningTime` over the worktree: `src/core/Controller.cpp:256`, `include/Controller.h:133`,
`tests/src/core/ControllerSurfaceTest.cpp:191`, `:220`, `:242`, `:244`). Siblings doing the same
frames-to-seconds conversion were read and are already correct —
`src/core/MidiClock.cpp:270-277`, `src/core/AudioEngine.cpp:1128-1129`,
`src/gui/instrument/LfoGraph.cpp:89` (sample count from seconds, float math). `runningFrames()`
and its `% (256 * 4)` consumer in `src/gui/widgets/FloatModelEditorBase.cpp:602` are untouched.

**4. No collateral damage.** Nothing persistent is written or parsed by this change: no `Song`,
project, preset or cache format is touched, so old projects load and render exactly as before.
The fix adds no limit and no check, so no caller that legitimately reads a large elapsed time is
rejected — the frame-width case beyond `UINT_MAX` still answers the exact same frames and its
seconds value is now the true quotient instead of a truncated one. The only behaviour that changes
is the sub-second fraction of `runningTime()`.

**5. Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so item 5 needs no code citation beyond
the ones above: the truncating expression was present at `src/core/Controller.cpp:258` in this
branch's HEAD before the change and is shown failing in `test-2-red.log` / `test-7-slots-red.log`.

**Realtime / undo.** `Controller::runningTime()` has no render-path caller; it is two atomic reads
and a `double` division, with no allocation, lock, wait, log or signal. No command was added or
changed (the `ControlCommandsSnapshot` canary is untouched: `git status` lists only
`src/core/Controller.cpp`, `tests/src/core/ControllerSurfaceTest.cpp`,
`tests/upstream-modifications.txt` and this report). Undo is unaffected.

**Portability.** The change uses only `<cstdint>`-typed values, `double` and `static_cast`; no Qt
API at all, so the Qt 5.15 / MSVC / macOS builds see the same code. The tests use `std::fabs`
(`<cmath>`), `QStringLiteral` and `QVERIFY2`, all available in both Qt majors this tree supports.

## Other findings

1. Pre-existing, unrelated failure in the same ctest binary:
   `ControllerSurfaceTest::TemplatesSaveListReadAndApply` fails with `'surface.saveTemplate(kTemplate)'
   returned FALSE` at `tests/src/core/ControllerSurfaceTest.cpp:549` both before my change
   (`logs/test-1-baseline.log`) and after it (`logs/test-3-green.log`, `logs/test-5-restored.log`),
   so it is not collateral damage from this fix. It looks environment dependent: this run's
   `XDG_CONFIG_HOME` (`.../new-p18-17.r1/tmp/xd`) does not exist, and `saveTemplate()` writes under
   `ConfigManager::userPresetsDir()/controller-templates/` (`src/core/ControllerSurface.cpp:99-115`).
   Not fixed here — out of this cluster's scope.
2. `QCOMPARE` on two floats is `qFuzzyCompare`, which is relative to the operand magnitude and
   therefore hides truncation of large values (97391.0 vs 97391.55 passes). The existing
   frame-width slot was relying on that; new assertions in this file use explicit tolerances.
