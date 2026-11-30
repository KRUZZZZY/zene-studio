FIXED

# Cluster new-p16-82: an infinite input sample leaves the live meter stuck at full scale

**Verdict: FIXED.** `inputmeter::measure` (`src/core/InputMeter.cpp:94-106`) took `std::max(left,
std::abs(sample))`, so a `+inf` / `-inf` capture sample became the held peak. `InputLevelMeter::tick`
(`src/gui/InputLevelMeter.cpp:73`) computes `m_level = std::max(reading, m_level / fallOff)`; with
`m_level` infinite every later silent reading is `infinity / fallOff`, which is still infinity, so the
bar sat at full scale and the accessible description read infinity dB for good. The measurement now
routes every sample through `magnitude()` (`src/core/InputMeter.cpp:58-67`), which returns a non-finite
magnitude as `0.f` (silence) and every finite magnitude unchanged; the three measurement entry points -
`measure` (`:101-102`), `measureChannels` (`:130`) and `measureStereoChannels` (`:143-144`) - use it, so
no meter cell (`s_left`/`s_right`, `s_live*`, `s_watch*`, `s_channels`) can hold a non-finite value.

Why at the measurement and not in the ballistics: those six atomics are written only by `raise()` /
`raiseChannel()` in the same file, and `raise` is reached only from the three measurement functions, so
the measurement is the single cause for every reader - the live meter (`src/gui/InputLevelMeter.cpp:89`),
the peak watcher (`src/gui/MeterSpeech.cpp:145`), `meter.input`'s `take` and the per-channel readers
(`src/core/InputReadings.cpp:46` -> `src/gui/InputChannelMeters.cpp:79` and `meter.inputs`,
`src/core/ControlCommandsInputMeters.cpp:51`). `InputChannelMeters::follow`
(`src/gui/InputChannelMeters.cpp:52-56`) has the same `level / fallOff` ballistics and is fixed by the
same change; its code is untouched.

NaN was already read as silence by accident (`std::max(0.f, NaN)` returns `0.f`); `magnitude()` makes
that explicit and keeps it, so nothing changes for NaN. A finite peak of any size, including one above
full scale, still passes through unchanged and still latches the clip light (`reading >= 1.f`), so the
guard rejects no legitimate caller.

## Test matrix

| Path | Covering test | Result |
| --- | --- | --- |
| Normal path: finite peaks, all three readers, unchanged | `InputMeterTest::theLiveReadingIsTheMostSinceTheLastRead`, `theLiveReadAndTheTakeAreIndependent`, `theWatcherHasItsOwnIndependentPeakRead`, `aClearInTheObservationWindowDoesNotSwallowTheSample` | pass |
| Failure: `+inf` left, `NaN` right, one finite frame 0.5/0.25 | `InputMeterTest::aNonFiniteSampleIsNotAPeak` | RED without the fix, GREEN with it |
| Failure: a whole period of nothing but non-finite samples | same test, second half (silence, not full scale) | RED without the fix, GREEN with it |
| Failure, wide capture path and stereo-as-channels | same test, `measureChannels` / `measureStereoChannels` + `takeChannels` | RED without the fix, GREEN with it |
| Ballistics / decay: the reported symptom | `MixerMeteringTest::anInfiniteInputFallsBackToSilence` feeds `measure(inf)` through the reading `poll()` uses into a real `InputLevelMeter` and ticks silence | RED without the fix, GREEN with it |
| Exhaustion / reconfiguration: take/live/watch independence, null outputs, no input | the other `InputMeterTest` slots, `InputChannelMeterTest` | pass |
| Audio thread | `InputMeterTest::measuringAllocatesNothing` (its own negative control proves the probe is live) | pass, 0 allocations |
| Supported platforms | `std::isfinite` from `<cmath>` (C++ standard, already included); no Qt API added or changed | build 0 |

`src/core/InputMeter.cpp` runs on the audio thread: the change is one `std::isfinite` test and a
conditional per sample - no allocation, no lock, no logging, no Qt call; the atomics, the compare/exchange
raise and the test seam are untouched.

## Evidence table

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-82.r1/logs/` (numbered files, as written this
session). Builds ran from the worktree, ctest from `build/tests`.

| Check | Exact command | EXIT |
| --- | --- | --- |
| Test inventory, before the fix | `cd build/tests && ctest -N > 01-ctest-list.log 2>&1` | **0** (1057 tests registered; test binaries not built yet) |
| Build, RED (new tests, no fix) | `cmake --build build --target InputMeterTest MixerMeteringTest -j4 > 02-build-red.log 2>&1` | **0** |
| RED, core | `ctest -R '^InputMeterTest$' --output-on-failure > 03-test-red-core.log 2>&1` | **8** - `FAIL! InputMeterTest::aNonFiniteSampleIsNotAPeak 'std::isfinite(left)' returned FALSE` (`InputMeterTest.cpp(204)`) |
| RED, GUI symptom | `./MixerMeteringTest anInfiniteInputFallsBackToSilence > 04-test-red-gui.log 2>&1` | **1** - `FAIL! MixerMeteringTest::anInfiniteInputFallsBackToSilence 'std::isfinite(left)' returned FALSE` (`MixerMeteringTest.cpp(547)`) |
| Build, GREEN | `cmake --build build --target InputMeterTest MixerMeteringTest -j4 > 05-build-green.log 2>&1` | **0** |
| GREEN, core | `ctest -R '^(InputMeterTest\|InputChannelMeterTest)$' --output-on-failure > 06-test-green-core.log 2>&1` | **8**, not a code result: `InputMeterTest ........... Passed`, `InputChannelMeterTest (Not Run)` - that sibling binary was not built in this tree. Built next, run below. |
| Build the unbuilt sibling | `cmake --build build --target InputChannelMeterTest -j4 > 07-build-channelmeter.log 2>&1` | **0** |
| GREEN, core family | `ctest -R '^(InputMeterTest\|InputChannelMeterTest)$' --output-on-failure > 08-test-green-family.log 2>&1` | **0** - 2/2 passed |
| GREEN, GUI family | `ctest -R '^MixerMeteringTest$' --output-on-failure > 09-test-green-gui.log 2>&1` | **0** - 1/1 passed, 2.95 s |
| 4b: save the product patch | `git diff -- src/core/InputMeter.cpp > fix.patch` (in the log folder) | **0** |
| 4b: reverse it | `git apply -R <logs>/fix.patch` | **0** (`git diff --stat` then showed only the two test files) |
| 4b: rebuild reverted | `cmake --build build --target InputMeterTest MixerMeteringTest -j4 > 10-build-nofix.log 2>&1` | **0** |
| 4b: RED with the fix reverted, core | `ctest -R '^InputMeterTest$' --output-on-failure > 11-test-nofix-core.log 2>&1` | **8** - same `std::isfinite(left)` failure |
| 4b: RED with the fix reverted, GUI | `./MixerMeteringTest anInfiniteInputFallsBackToSilence > 12-test-nofix-gui.log 2>&1` | **1** - same `std::isfinite(left)` failure |
| 4b: reapply the fix | `git apply <logs>/fix.patch` | **0** |
| 4b: rebuild reapplied, product and tests | `cmake --build build --target zene InputMeterTest InputChannelMeterTest MixerMeteringTest -j4 > 13-build-green-final.log 2>&1` | **0** |
| 4b: GREEN with the fix reapplied | `ctest -R '^(InputMeterTest\|InputChannelMeterTest\|MixerMeteringTest)$' --output-on-failure > 14-test-green-final.log 2>&1` | **0** - 3/3 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 15-feature-check.log 2>&1` | **0** - `RESULT: PASS`; fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures PASS; complexity and file-length "no new item in your files" |
| GREEN, the named GUI test on its own | `./MixerMeteringTest anInfiniteInputFallsBackToSilence > 17-test-green-gui-slot.log 2>&1` | **0** - `Totals: 3 passed, 0 failed` |
| Pre-submit check, first run | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-82 > 16-submit-check-1.log 2>&1` | **1** - one FAIL: the report had no `Self-check` section; written and committed (`0b40d87b62`) |
| Pre-submit check, after the Self-check | the same command, `18-submit-check-2.log` | **0** - `RESULT: PASS - submit` |

`fix.patch` holds only `src/core/InputMeter.cpp`, so the reverts above never touched the tests: the two
runs that failed did so with the new tests present and the product change absent.

## Registration

`src/core/InputMeter.cpp` (`tests/fork-sources.txt:2099`), `tests/src/core/InputMeterTest.cpp`
(`:2845`) and `tests/src/gui/MixerMeteringTest.cpp` are already registered fork sources, so no manifest
line changed; the `fork-sources` gate above confirms it. `include/InputMeter.h` is unchanged, so no
target needs a header-driven rebuild beyond the ones built above (`zene` included).

## Design choice for review

The finding allowed "ignore or safely clamp". I ignore: a non-finite sample is not a level, and measuring
it as silence matches the sibling fix for the same defect in the strip meters (cluster new-p16-164,
`src/gui/widgets/PeakIndicator.cpp` `updatePeak` and `src/gui/widgets/Fader.cpp`, both of which ignore
non-finite peaks). Clamping to full scale would have been the alternative; the tests pin the chosen
behaviour (`0.5f`, not `1.f`).

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (`git apply -R fix.patch`, then rebuild `10-build-nofix.log` EXIT=0): core
  `11-test-nofix-core.log` EXIT=**8** (`FAIL! InputMeterTest::aNonFiniteSampleIsNotAPeak 'std::isfinite(left)'
  returned FALSE`), GUI `12-test-nofix-gui.log` EXIT=**1** (`FAIL! MixerMeteringTest::anInfiniteInputFallsBackToSilence
  'std::isfinite(left)' returned FALSE`). Reapplied (`git apply fix.patch` EXIT=0, rebuild
  `13-build-green-final.log` EXIT=0): `14-test-green-final.log` EXIT=**0**, 3/3 tests passed
  (`InputMeterTest`, `InputChannelMeterTest`, `MixerMeteringTest`); the single family runs are
  `08-test-green-family.log` EXIT=**0** and `09-test-green-gui.log` EXIT=**0**. The original RED runs, before
  any fix existed, are `03-test-red-core.log` EXIT=**8** and `04-test-red-gui.log` EXIT=**1**.
- **The test is deterministic: no wall-clock timing, sleeps or races.** No `QTest::qWait`, no `QTimer` wait,
  no thread. The core test injects the sample values themselves (`std::numeric_limits<float>::infinity()`,
  `quiet_NaN()` in `nonFinitePeriod()`) into a plain `std::array<SampleFrame, 256>` and reads them back
  through `measure` / `live` / `take` / `watch` / `measureChannels` / `measureStereoChannels` /
  `takeChannels`. The GUI test feeds the same injected period and then calls the public `InputLevelMeter::tick`
  with the value `inputmeter::live` hands `poll()`; it never waits for the 40 ms poll timer, and it asserts
  `level()`, which does not depend on elapsed time (only `held()` does). The only state it reads beyond the
  injected values is the fall-off and hold set through `window.mixer_view` in the test itself.
- **The fix is at the cause and complete.** The six meter cells (`s_left`, `s_right`, `s_liveLeft`,
  `s_liveRight`, `s_watchLeft`, `s_watchRight`) and the 2 x 128 channel cells are written only by `raise()`
  and `raiseChannel()` (`src/core/InputMeter.cpp:69-84`, `:118-121`), which are reached only from `measure`,
  `measureChannels` and `measureStereoChannels` - all three now route through `magnitude()`
  (`:101-102`, `:130`, `:143-144`). Every reader was checked: `src/gui/InputLevelMeter.cpp:89` (live),
  `src/gui/MeterSpeech.cpp:145` (watch), `src/core/InputReadings.cpp:46` -> `src/gui/InputChannelMeters.cpp:79`
  and `src/core/ControlCommandsInputMeters.cpp:51` (channels), and `take` (meter.input). The two ballistics
  that divide by the fall-off, `InputLevelMeter::tick` (`src/gui/InputLevelMeter.cpp:73`) and
  `InputChannelMeters::follow` (`src/gui/InputChannelMeters.cpp:52-56`), now receive finite readings and are
  left unchanged, which keeps the change minimal and the contract of both classes intact.
- **No collateral damage.** No saved data touches this path: no setting, project field or serialised value is
  read or written by the change, so old projects load exactly as before, and `ux` options
  (`ui/mixerview`) are untouched. The guard only rejects values that are not finite; every finite peak,
  including one above full scale, still passes through unchanged and still latches the clip light
  (`MixerMeteringTest::theInputMeterFollowsTheInput`, which ticks `1.f` and expects `clipped()`), and a NaN
  sample still measures as silence exactly as before. The pre-existing `InputMeterTest` slots (finite peaks,
  independent readers, null outputs, no input, the observation-window clear) and `InputChannelMeterTest` all
  pass unchanged (`08-test-green-family.log`), and `measuringAllocatesNothing` still reports 0 allocations.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable, the verdict is FIXED, and the RED runs above
  are the proof that the code on this branch had the defect.

## Other findings

- `InputChannelMeters::follow` and `InputLevelMeter::tick` still divide by the fall-off without a guard of
  their own; they are safe because every reading now comes from `inputmeter`, which cannot hold a
  non-finite peak. A future reader that fills a meter from another source would have to sanitise there.
- The strip meters (`Fader`/`PeakIndicator`) already ignore non-finite peaks (cluster new-p16-164), so the
  mixer's own bars were not affected by this bug.
