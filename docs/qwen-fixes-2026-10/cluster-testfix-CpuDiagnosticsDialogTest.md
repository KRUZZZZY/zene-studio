FIXED

# cluster testfix-CpuDiagnosticsDialogTest — the case left a second renderer running behind it

## Verdict: REAL (a defect in the test), fixed at the cause

`CpuDiagnosticsDialogTest::theCpuReadoutOpensTheMarksAgentsRead()` makes one render period late on
purpose and then asserts that the newest mark in `mixer.cpu_load`'s `late_periods.marks` is that
period: its tick `240` (`192 + 48`), its position `2.2`, `playing == false`
(`tests/src/gui/CpuDiagnosticsDialogTest.cpp:122-170` on the base tree). The mark is written by
`AudioEngine::noteLatePeriod()` (`src/core/AudioEngine.cpp:1195-1204`), which stamps
`m_periodStartTick` / `m_periodSongPlaying` captured at the start of the period's render
(`src/core/AudioEngine.cpp:1114-1118`). The case called `Engine::init(true)` and then rendered from
the test thread, but `Engine::init(true)` had already started the engine's own renderer, and it kept
rendering the same song on its own thread (`include/AudioDummy.h:104-126`: `while (isRunning()) {
renderNextPeriod(); sleep_until(due); }`). A period that thread renders — or that takes the one late
period the case makes, in the case's own spin or under the bar's load — moves the shared song
position and appends its own mark to the shared `LatePeriodLog`, so the newest mark is no longer the
case's. That is the failure the patrol saw in the promoting bar of `20261212T190550796Z`: it passed
alone (30/30 self-runs here, `logs/run-*.log`, EXIT 0 each) and failed under the bar's load, where a
period lands between the case's seek, its render and its read.

The product is correct: two renderers on one engine legitimately share one log and one position, and
the ring's own reader handles a concurrent write (`src/core/RenderDiagnostics.cpp:80-102`). The test
was wrong: it is the audio thread for the periods it counts, so nothing else may render them. No
product file changed; no assertion was weakened, skipped or retried, and no timeout or tolerance was
widened. The sibling case that proves the same surface already does exactly this
(`tests/src/core/TrackSynthesisLoadTest.cpp:140-145`, `92212b9d71`, cluster
testfix-TrackSynthesisLoadTest), as do `ArticulationPlaybackTest`, `AbletonLinkInteropTest` and
`AudioDeviceDiagnosticsTest`'s own device swaps' callers; this file did not.

## Cause, with the code (file:line)

- `tests/src/gui/CpuDiagnosticsDialogTest.cpp:96` (base) `Engine::init(true);`
- `src/core/Engine.cpp:91` `s_audioEngine->startProcessing();` → `include/AudioEngine.h:789-793`
  `startProcessing()` → `m_audioDev->startProcessing()`; with `renderOnly` the device is `AudioDummy`
  (`src/core/AudioEngine.cpp:802-804`).
- `include/AudioDummy.h:94-97` `startProcessingImpl()` calls `start()` (a `QThread`); `:104-126`
  `run()` renders a period every real-time period.
- `src/core/audio/AudioDevice.cpp:127-135` makes `m_running` true; `include/AudioDevice.h:136` is the
  flag the loop reads; `src/core/audio/AudioDevice.cpp:137-142` `stopProcessing()` clears it and, via
  `stopProcessingThread` (`:158-169`), joins the thread, so after it returns no period can render.
- The failing assertions were `marks.last()` (`tests/src/gui/CpuDiagnosticsDialogTest.cpp:132-136`
  base) and the "newest first" row checks at `:151-155` (base): both assume the case's period is the
  newest mark, which a second renderer's late period breaks.
- Two further device swaps restart that thread: `theDeviceTableShowsTheCommandsDeviceState` swaps in
  the ALSA null PCM and calls `restoreAudioDevice()` (`src/core/AudioEngine.cpp:1506-1519`, which
  calls `startProcessing()`), and `theDeviceTableShowsInputAndOutputAtTheirOwnRates` swaps in the
  split-rate device and restores the same way. `prepareRenderOnlyEngine()` already stopped the
  device for the allocation case (`CpuDiagnosticsDialogTest.cpp:321-324`); its own stop is untouched.

## The fix

`tests/src/gui/CpuDiagnosticsDialogTest.cpp` only (30 insertions, 3 deletions; no product file):

1. `initTestCase` stops the dummy device right after `Engine::init(true)` and pins the premise:
   `QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case")`.
   `stopProcessing()` joins the thread (`src/core/audio/AudioDevice.cpp:137-142`), so from then on
   the only renderer is the test thread's own `renderNextPeriod()`.
2. `theCpuReadoutOpensTheMarksAgentsRead` records `latePeriods().count()` before its render and
   finds its mark by serial (`serial > before`), the seam `TrackSynthesisLoadTest::aLatePeriodIsMarkedAtItsSongPosition`
   already uses (`tests/src/core/TrackSynthesisLoadTest.cpp:214-234`). It still asserts the same
   tick, position `2.2`, `playing == false`, and that the dialog shows that mark newest-first; it no
   longer assumes the ring's newest entry is its own.
3. After each `restoreAudioDevice()` (ALSA branch and split-rate branch) the dummy device is stopped
   again with the same pinned assertion, because restore restarts its thread
   (`src/core/AudioEngine.cpp:1516`).

## Test matrix (procedure step 3)

| Path | Covered by | State on this tree |
| --- | --- | --- |
| normal: the readout's own action opens diagnostics; the late table shows the case's mark at `2.2` newest-first and the synthesis table lists `Lead`; the device tables match `mixer.cpu_load` row for row | `theCpuReadoutOpensTheMarksAgentsRead`, `theDeviceTableShowsTheCommandsDeviceState`, `theDeviceTableShowsInputAndOutputAtTheirOwnRates`, `theReadingColumnFitsEveryLabel` | PASS (`test-9-green.log`, `test-5-verbose-green.log` 7/7) |
| failure (the report): a second renderer behind the case | regression assertion `tests/src/gui/CpuDiagnosticsDialogTest.cpp:106`; mechanism `include/AudioDummy.h:104-126` | RED without the fix: EXIT 8 (`test-8-red.log`); GREEN with it: EXIT 0 (`test-9-green.log`) |
| exhaustion: the ring keeps the newest `Capacity` marks and the whole count; the serial search still finds the case's mark at the head | `TrackSynthesisLoadTest::theRingKeepsTheNewestMarksAndTheWholeCount` (family), this case's serial search | PASS (`test-10-family-final.log` 3/3) |
| reconfiguration: a device swap restores the dummy, which restarts its thread; the case stops it again | the two restore stops + assertions; `prepareRenderOnlyEngine`'s existing stop | PASS (all 7 functions) |
| audio thread: the change runs on the test thread only; it joins the device thread off the render path and adds no allocation, lock, wait or log to any render function | `anOpenWindowAddsNoAllocationToTheRenderThread` (probe armed around the render only) | PASS |
| supported platforms: public API only (`AudioDevice::stopProcessing()`, `isRunning()`, `LatePeriodLog::count()`), no Qt-6-only call, no clock, no sleep | build with the project's flags | build EXIT 0 (`build-8-green.log`) |

## Commands and EXIT codes (logs in `.../testfix-CpuDiagnosticsDialogTest.r1/logs/`)

| Step | Command (cwd `build/tests` unless shown) | EXIT | Log |
| --- | --- | --- | --- |
| build, baseline | `cd <worktree> && cmake --build build --target CpuDiagnosticsDialogTest -j4` | 0 | build-1.log |
| run, baseline (test unchanged) | `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | 0 | test-1.log |
| same, 30 self-runs | `QT_QPA_PLATFORM=offscreen ./CpuDiagnosticsDialogTest` ×30 | 0 each | run-1.log … run-30.log |
| RED: assertion added, no `stopProcessing()` | build / direct run | 0 / 1 | build-2-red.log, test-2-redassert.log |
| GREEN (first form) | build / `ctest -R '^CpuDiagnosticsDialogTest$'` | 0 / 0 | build-3-green1.log, test-3-green1.log |
| GREEN (final text) | build / `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | 0 / 0 | build-4-green.log, test-4-green.log; verbose 7/7 test-5-verbose-green.log |
| determinism | `ctest -R '^CpuDiagnosticsDialogTest$' --repeat until-fail:30` (30/30) | 0 | test-6-repeat30.log |
| family (built first) | `cmake --build build --target TrackSynthesisLoadTest AudioDeviceDiagnosticsTest CpuDiagnosticsDialogTest -j4` | 0 | build-5-family.log |
| family | `ctest -R '^(CpuDiagnosticsDialogTest\|TrackSynthesisLoadTest\|AudioDeviceDiagnosticsTest)$'` (3/3) | 0 | test-7-family.log, test-10-family-final.log |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | apply-reverse.log |
| 4b RED | build / `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | 0 / **8** | build-7-red.log, test-8-red.log |
| 4b forward | `git apply .../logs/fix.patch` | 0 | apply-forward.log |
| 4b GREEN | build / `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` | 0 / 0 | build-8-green.log, test-9-green.log |
| family + repeat, final | `ctest -R '^(CpuDiagnosticsDialogTest\|TrackSynthesisLoadTest\|AudioDeviceDiagnosticsTest)$'`; `ctest -R '^CpuDiagnosticsDialogTest$' --repeat until-fail:10` | 0 / 0 | test-10-family-final.log, test-11-repeat10-final.log |
| product diff | `git diff -- src include plugins > logs/product-diff.patch` (0 bytes) | 0 | product-diff.patch |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-1-feature-check.log |

The procedure's `git diff -- <product files>` is empty by construction: this is a test-only fix, so
there is no product hunk to reverse. `logs/fix.patch` is the red→green diff of the three
`stopProcessing()` calls (and their two restore assertions) in the one test file, with the regression
assertions present in both states — the same construction the sibling
`cluster-testfix-TrackSynthesisLoadTest` used. (An earlier whole-file `fix.patch` attempt reversed the
assertions as well and therefore reverted to the original passing-alone test, EXIT 0 in
`test-8-base-passing-alone.log`; it was discarded and replaced by the stops-only patch above, whose
RED/GREEN pair is the one recorded here.)

The 4b RED prints exactly the assertion the fix exists for (`logs/test-8-red.log`):

```
FAIL!  : CpuDiagnosticsDialogTest::initTestCase() '!Engine::audioEngine()->audioDev()->isRunning()' returned FALSE. (the dummy device rendered periods behind this case)
   Loc: [../../tests/src/gui/CpuDiagnosticsDialogTest.cpp(106)]
Totals: 1 passed, 1 failed, 0 skipped, 0 blacklisted, 587ms
```

`ctest` reports that as EXIT 8.

## Self-check

1. **The regression test FAILS with the change reverted and PASSES with it.** `git apply -R logs/fix.patch`
   (EXIT 0, `apply-reverse.log`) removes the three `stopProcessing()` calls, leaving the assertions;
   build EXIT 0 (`build-7-red.log`), `ctest -R '^CpuDiagnosticsDialogTest$' --output-on-failure` EXIT
   **8** (`test-8-red.log`, the assertion above); `git apply logs/fix.patch` (EXIT 0,
   `apply-forward.log`), build EXIT 0 (`build-8-green.log`), ctest EXIT **0** (`test-9-green.log`).
2. **Deterministic: no wall-clock timing, sleeps or races.** The premise is a state query, not a
   measurement: `AudioDevice::isRunning()` (`include/AudioDevice.h:136`) right after
   `AudioDevice::stopProcessing()` (`src/core/audio/AudioDevice.cpp:137-142`), which joins the device
   thread. After that the only renderer is the test thread's own `renderNextPeriod()`; the late mark
   is found by serial after a recorded count. `--repeat until-fail:30` passes 30/30
   (`test-6-repeat30.log`), and `--repeat until-fail:10` passes 10/10 on the final text
   (`test-11-repeat10-final.log`). No timeout or tolerance was widened; the one pre-existing `QSKIP`
   (the ALSA null PCM not opening, `tests/src/gui/CpuDiagnosticsDialogTest.cpp:207`) is unchanged, not
   added here.
3. **At the cause and complete: every caller and sibling checked.** The cause is the missing stop for
   the renderer `Engine::init()` starts, plus the two restores that restart it. All three stops are
   in; `prepareRenderOnlyEngine()`'s existing stop for the allocation case is untouched. The two
   sibling cases that prove the same surface (`TrackSynthesisLoadTest`, `AudioDeviceDiagnosticsTest`)
   already stop the device the same way and pass in the family run (`test-10-family-final.log` 3/3).
   No product caller or command handler changed, so there is no second path to keep consistent.
4. **No collateral damage.** No product file changed at all (`git diff -- src include plugins` is
   empty, `product-diff.patch` 0 bytes), so projects, saved data, the command registry and
   `ControlCommandsSnapshot` are untouched; no limit or check was added that another caller could
   exceed. The test-only change cannot affect a build without the ALSA null PCM: the file's
   pre-existing `QSKIP` for that build is unchanged and was not strengthened or weakened here.
5. **ALREADY-FIXED / FALSE-POSITIVE not claimed.** The code that shows the cause is the dummy device's
   own thread (`include/AudioDummy.h:104-126`, started by `src/core/Engine.cpp:91`), and the failing
   assumptions were `marks.last()` and the newest-first rows
   (`tests/src/gui/CpuDiagnosticsDialogTest.cpp:132-136,151-155` on the base tree). The mechanism is
   removed by the three stops and pinned by the assertions.
6. **Every acceptance criterion proven by a test I ran.** The criteria of Q050-074.1/074.2 and
   gui-1203 are carried by the five cases in this file and all pass: the late mark at its song
   position through the readout's own action, the device tables (Dummy, ALSA null, split-rate), the
   Reading column fitting every label, and no allocation with the window open. Verbose run 7/7
   (`test-5-verbose-green.log`, EXIT 0); family 3/3 (`test-10-family-final.log`, EXIT 0).
7. **One undo step / no new command.** No command, undo step or reversibility class is added or
   changed; no file under `ControlCommands*` or `ControlReversibilityTable` is touched. The count
   `git diff --stat` shows the single test file.
8. **Nothing added runs on the audio thread.** The changes run in `initTestCase` and at the ends of
   two device-swap cases on the test thread and only join the device thread; no render-path function
   changed. The allocation case still measures zero (`anOpenWindowAddsNoAllocationToTheRenderThread`,
   PASS in `test-5-verbose-green.log`). Local TSan does not run on this box; the race reasoning is
   by design: `stopProcessing()` is the documented join (`src/core/audio/AudioDevice.cpp:137-142`),
   after which exactly one thread calls `renderNextPeriod()`.
9. **Registration and gates.** No new file, so no `tests/fork-sources.txt` entry is needed (the file
   is already listed there from the feature's own commit); no inherited file changed, so
   `tests/upstream-modifications.txt` is untouched. `feature_check.py` prints `RESULT: PASS`, EXIT 0
   (`gate-1-feature-check.log`).

## Other findings

- The ALSA branch of `theDeviceTableShowsTheCommandsDeviceState` sets
  `ConfigManager`'s `audioalsa/device` to `null` and never restores the previous value
  (`tests/src/gui/CpuDiagnosticsDialogTest.cpp:204`); `AudioDeviceDiagnosticsTest` has the same
  pattern. It is per-process test state and did not fail here, so it was left alone.
- `tests/src/core/TrackSynthesisLoadTest.cpp:158` and this file's ALSA branch use `QSKIP` for
  environment-dependent cases (missing plugin module / ALSA null PCM). Those skips predate this job
  and were not added, removed or relied on here; on this tree both cases run (7/7, 0 skipped).
