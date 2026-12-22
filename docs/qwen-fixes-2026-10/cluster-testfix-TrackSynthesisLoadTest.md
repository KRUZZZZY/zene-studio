FIXED

# cluster testfix-TrackSynthesisLoadTest — the case left a second renderer running behind it

## Verdict: REAL (a defect in the test), fixed at the cause

`TrackSynthesisLoadTest::eachInstrumentReportsItsOwnSynthesisLoad` compares two figures that are read
by two separate command calls: `mixer.cpu_load`'s `synthesis_percent` and `track.overview`'s
`synthesis_cpu_percent` (`tests/src/core/TrackSynthesisLoadTest.cpp:196`). Both come from the same
function, `synthesisPercent()` (`src/core/ControlCommandsTrackLooks.cpp:98-101`, used at `:115` and
`:211-214`), which reads `track->synthesisLoad().percent(Engine::audioEngine()->renderedPeriods())`.
The value is a live measurement: `SynthesisLoad::fold()` changes it once per rendered period
(`src/core/RenderDiagnostics.cpp:41-49`). The case called `Engine::init(true)` and then rendered periods
from the test thread, but `Engine::init(true)` had already started the engine's own renderer, and it kept
rendering the same song on its own thread. A period folded between the two reads therefore moved the
second figure away from the first, and the `QCOMPARE` failed — the failure the patrol saw on the train.

The product is correct: two reads taken in different periods may legitimately differ. The test was wrong:
it is the audio thread for the periods it counts, so nothing else may render them. The fix stops the
engine's dummy device in `initTestCase` and pins that premise with an assertion. No product file changed.

## Evidence that this is the reported failure

The train tree's own ctest log holds the failure (`zene-cachyos/build/tests/Testing/Temporary/`, recovered
from `LastTest.log.tmp064d9`, copied to `logs/train-branch-TrackSynthesisLoadTest-failure.log`):

```
340/1034 Test: TrackSynthesisLoadTest
"TrackSynthesisLoadTest" start time: Nov 22 18:55 GMT
QINFO  : TrackSynthesisLoadTest::initTestCase() plugin-scan: 81 file(s), ... 78 plugin(s)
PASS   : TrackSynthesisLoadTest::initTestCase()
FAIL!  : TrackSynthesisLoadTest::eachInstrumentReportsItsOwnSynthesisLoad() Compared doubles are not the same (fuzzy compare)
   Actual   (loudRow.value(QStringLiteral("synthesis_cpu_percent")).toDouble(-1.0)): 1.061981797218323 (0x1.0fde0ap+0)
   Expected (loudPercent)                                                          : 0.9967197775840759 (0x1.fe520ep-1)
   Loc: [ .../zene-cachyos/tests/src/core/TrackSynthesisLoadTest.cpp(190)]
Totals: 5 passed, 1 failed, 0 skipped, 0 blacklisted, 586ms
```

The same assertion failed again in the train's 04:13 GMT run today, values `0.6204615235328674` against
`0.6167438626289368`, read directly from that tree's `LastTest.log` before a later ctest run (05:15)
overwrote the file; that copy is not kept because the overwrite replaced it. Two runs, months apart,
one difference of about one fold step each, are the signature of a period landing between the reads.

On this lane's tree the case passes, because the race window is small when nothing else loads the box
(`logs/test-1.log`, `logs/test-2-verbose.log`, EXIT 0 each; 24 concurrent self-runs also pass). So the
finding is not "the assertion is wrong", it is "the case lets a second renderer run".

## Cause, with the code (file:line)

- `tests/src/core/TrackSynthesisLoadTest.cpp:140` `Engine::init(true);`
- `src/core/Engine.cpp:86` opens the devices, then `:91` `s_audioEngine->startProcessing();`
- `include/AudioEngine.h:789-793` `startProcessing()` → `m_audioDev->startProcessing()`; with
  `renderOnly` the device is `AudioDummy` (`src/core/AudioEngine.cpp:802-804`).
- `include/AudioDummy.h:93-96` `startProcessingImpl()` calls `start()` (it is a `QThread`), and `:103-116`
  `run()` renders a period every real-time period: `while (AudioDevice::isRunning()) { ... audioEngine()->renderNextPeriod(); ... }`.
- `src/core/audio/AudioDevice.cpp:128-135` makes `m_running` true; `include/AudioDevice.h:136` is the flag
  the loop reads; `src/core/audio/AudioDevice.cpp:137-142` clears it and joins the thread.
- The failing comparison is `tests/src/core/TrackSynthesisLoadTest.cpp:196`; the reads happen at `:168`
  (`mixer.cpu_load`) and `:190` (`track.overview`).

The same seam is already handled by the sibling cases that drive the engine themselves:
`tests/src/core/ArticulationPlaybackTest.cpp:275` and `tests/src/core/AbletonLinkInteropTest.cpp:196-199`
("This test IS the audio thread (file header): the dummy device must not render the same song
concurrently"). This file did not do it.

### The controlled experiment that reproduces the mechanism

With the device left running and the case waiting for its thread to complete two periods between the two
reads (a temporary, reverted edit), the case fails exactly as the train's log does
(`logs/test-7-experiment3.log`, EXIT 1):

```
QDEBUG : TrackSynthesisLoadTest::eachInstrumentReportsItsOwnSynthesisLoad() EXPERIMENT periods 43 -> 45 spins 66431 running true song true
FAIL!  : TrackSynthesisLoadTest::eachInstrumentReportsItsOwnSynthesisLoad() Compared doubles are not the same (fuzzy compare)
   Actual   (loudRow.value(QStringLiteral("synthesis_cpu_percent")).toDouble(-1.0)): 0.7009347677230835 (0x1.66e0ecp-1)
   Expected (loudPercent)                                                          : 0.6365747451782227 (0x1.45ed2p-1)
```

An earlier form of the same experiment waited for **one** period and still passed
(`logs/test-6-experiment2.log`: `periods 44 -> 45`): `renderedPeriods()` is incremented at the start of a
period and `fold()` runs after the Instruments stage, so only the second period guarantees the fold is in.
That is also why the failure is rare in the train: it needs the read to land after a completed fold.

## The fix

`tests/src/core/TrackSynthesisLoadTest.cpp` only (6 lines added; no product file):

```cpp
		Engine::init(true);
		// This case is the audio thread for every period it counts: Engine::init() starts the dummy
		// device, whose own thread renders the same song, and a period it folds between two reads
		// moves the figures apart (the train's failure: the two reports of one track disagreed).
		Engine::audioEngine()->audioDev()->stopProcessing();
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
```

`stopProcessing()` (`src/core/audio/AudioDevice.cpp:137-142`) clears the flag and joins the thread, so
from `initTestCase` on the only renderer is the test thread's own `renderNextPeriod()`. The `QVERIFY2`
pins that premise: it fails deterministically if the device is left running again (that is the regression
assertion, proved in step 4b below). `#include "AudioDevice.h"` was added for the complete type.

## Test matrix (procedure step 3)

| Path | Covered by | State on this tree |
| --- | --- | --- |
| normal: three real tripleoscillator tracks on one channel, two playing, one silent; both reports agree, the silent one is 0, the shared channel figure is not the track's | `eachInstrumentReportsItsOwnSynthesisLoad` | PASS (`test-8-family.log`) |
| failure (the report): a period folded between the two reads | regression assertion `TrackSynthesisLoadTest.cpp:145`; mechanism shown by `test-7-experiment3.log` | RED without the fix: EXIT 8 (`test-12-4b-red-final.log`); GREEN with it: EXIT 0 (`test-13-4b-green-final.log`) |
| exhaustion: 200 silent periods decay the figure below 1 %; the ring keeps the newest `Capacity` marks and the whole count (`Capacity + 5` recorded) | `eachInstrumentReportsItsOwnSynthesisLoad`, `theRingKeepsTheNewestMarksAndTheWholeCount` | PASS |
| reconfiguration: a case that failed while playing leaves the song rolling, so each pass stops and seeks first; the late mark is at the tick the case set | `playFrom()`, `aLatePeriodIsMarkedAtItsSongPosition` | PASS |
| audio thread: the change runs on the test thread only; it starts/stops the device off the render path, adds no allocation, lock, wait or log to any render function; the probe case still counts zero allocations in a rendered period | `aSteadyPeriodWithTheMetersAllocatesNothing` | PASS |
| supported platforms: public API only (`AudioDevice::stopProcessing()`, `isRunning()`), no Qt-6-only call, no clock, no sleep | build with the project's flags | build EXIT 0 (`build-11-4b-green-final.log`) |

## Commands and EXIT codes (logs in `.../testfix-TrackSynthesisLoadTest.r1/logs/`)

| Step | Command (cwd `build/tests` unless shown) | EXIT | Log |
| --- | --- | --- | --- |
| build, baseline | `cd <worktree> && cmake --build build --target TrackSynthesisLoadTest -j4` | 0 | build-1.log |
| run, baseline (test unchanged) | `ctest -R '^TrackSynthesisLoadTest$' --output-on-failure` | 0 | test-1.log |
| same, case by case | `ctest -R '^TrackSynthesisLoadTest$' -V` (6 passed) | 0 | test-2-verbose.log |
| RED: assertion added, no `stopProcessing()` | build / `ctest -R '^TrackSynthesisLoadTest$' --output-on-failure` | 0 / **8** | build-2-red.log, test-3-red.log |
| experiment, one period waited | build / `./TrackSynthesisLoadTest` | 0 / 0 | build-4-experiment.log, test-5-experiment-fold.log |
| experiment, instrumented, one period | build / `./TrackSynthesisLoadTest` | 0 / 0 | build-5-experiment2.log, test-6-experiment2.log |
| experiment, two periods waited (reproduces the train) | build / `./TrackSynthesisLoadTest` | 0 / **1** | build-6-experiment3.log, test-7-experiment3.log |
| GREEN | build / `ctest -R '^TrackSynthesisLoadTest$'` | 0 / 0 | build-3-green.log, test-4-green.log |
| family (built first) | `cmake --build build --target TrackSynthesisLoadTest TrackKeyNamesLoadTest ArticulationPlaybackTest AutomationRenderAllocationTest SessionPlaybackRenderTest -j4` | 0 | build-7-family.log |
| family | `ctest -R '^(TrackSynthesisLoadTest\|TrackKeyNamesLoadTest\|ArticulationPlaybackTest\|AutomationRenderAllocationTest\|SessionPlaybackRenderTest)$'` (5/5) | 0 | test-8-family.log |
| determinism | `ctest -R '^TrackSynthesisLoadTest$' --repeat until-fail:10` (10/10) | 0 | test-9-repeat10.log |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | apply-reverse-final.log |
| 4b RED | build / `ctest -R '^TrackSynthesisLoadTest$'` | 0 / **8** | build-10-4b-red-final.log, test-12-4b-red-final.log |
| 4b forward | `git apply .../logs/fix.patch` | 0 | apply-forward-final.log |
| 4b GREEN | build / `ctest -R '^TrackSynthesisLoadTest$'` | 0 / 0 | build-11-4b-green-final.log, test-13-4b-green-final.log |
| product diff | `git diff -- src include plugins > logs/product-diff.patch` (0 bytes) | 0 | product-diff.patch |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | gate-1-feature-check.log |

An earlier identical 4b cycle (`build-8-4b-red.log` / `test-10-4b-red.log`, EXIT 8;
`build-9-4b-green.log` / `test-11-4b-green.log`, EXIT 0) ran before a comment-only style edit; the cycle
recorded above is the one on the final text.

The procedure's `git diff -- <product files>` is empty by construction: this is a test-only fix, so there
is no product hunk to reverse. `logs/fix.patch` is the red→green diff of the one behavioural line in the
test — the `stopProcessing()` call — with the regression assertion present in both states:

```diff
--- a/tests/src/core/TrackSynthesisLoadTest.cpp
+++ b/tests/src/core/TrackSynthesisLoadTest.cpp
@@ -141,6 +141,7 @@
 		// This case is the audio thread for every period it counts: Engine::init() starts the dummy
 		// device, whose own thread renders the same song, and a period it folds between two reads
 		// moves the figures apart (the train's failure: the two reports of one track disagreed).
+		Engine::audioEngine()->audioDev()->stopProcessing();
 		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
 		NotePlayHandleManager::init();
 		ControlRegistry::setReady(true);
```

The 4b RED prints exactly the assertion the fix exists for (`logs/test-12-4b-red-final.log`):

```
FAIL!  : TrackSynthesisLoadTest::initTestCase() '!Engine::audioEngine()->audioDev()->isRunning()' returned FALSE. (the dummy device rendered periods behind this case)
   Loc: [../../tests/src/core/TrackSynthesisLoadTest.cpp(144)]
Totals: 1 passed, 1 failed, 0 skipped, 0 blacklisted, 566ms
```

## Self-check

1. **The regression test FAILS with the change reverted and PASSES with it.** `git apply -R logs/fix.patch`
   (EXIT 0, `apply-reverse-final.log`) removes the one behavioural line; build EXIT 0
   (`build-10-4b-red-final.log`), `ctest -R '^TrackSynthesisLoadTest$'` EXIT **8**
   (`test-12-4b-red-final.log`, the assertion above); `git apply logs/fix.patch` (EXIT 0,
   `apply-forward-final.log`), build EXIT 0 (`build-11-4b-green-final.log`), ctest EXIT **0**
   (`test-13-4b-green-final.log`). The same pair held one cycle earlier (`test-10-4b-red.log` EXIT 8,
   `test-11-4b-green.log` EXIT 0).
2. **Deterministic: no wall-clock timing, sleeps or races.** The premise is a state query, not a
   measurement: `AudioDevice::isRunning()` (`include/AudioDevice.h:136`) right after
   `AudioDevice::stopProcessing()` (`src/core/audio/AudioDevice.cpp:137-142`), which joins the device
   thread. After that the only renderer is the test thread's own `renderNextPeriod()`, the same seam
   `ArticulationPlaybackTest.cpp:275` and `AbletonLinkInteropTest.cpp:199` use. `--repeat until-fail:10`
   passes 10/10 (`test-9-repeat10.log`).
3. **At the cause and complete: every caller and sibling checked.** The cause is the missing stop for the
   renderer `Engine::init()` starts; the fixed case and every other case in this file (they share the same
   `initTestCase`) now run with one renderer. The two sibling cases that drive the engine directly already
   stop it (`ArticulationPlaybackTest.cpp:275`, `AbletonLinkInteropTest.cpp:196-199`), so the convention is
   theirs, not new. No product caller or command handler changed, so there is no second path to keep
   consistent. The five render-driven cases of this file all pass (`test-8-family.log`).
4. **No collateral damage.** No product file changed at all (`git diff -- src include plugins` is empty,
   `product-diff.patch` 0 bytes), so projects, saved data, the command registry and
   `ControlCommandsSnapshot` are untouched; no limit or check was added that another caller could exceed.
   The test-only change cannot affect a build without the `tripleoscillator` module: the file's
   pre-existing `QSKIP` for that build (`TrackSynthesisLoadTest.cpp:158`) is unchanged and was not added
   here.
5. **ALREADY-FIXED / FALSE-POSITIVE not claimed.** The code that shows the cause is the dummy device's own
   thread (`include/AudioDummy.h:103-116`, started by `src/core/Engine.cpp:91`), and the failing comparison
   is `tests/src/core/TrackSynthesisLoadTest.cpp:196`; the mechanism is reproduced on demand
   (`test-7-experiment3.log`, EXIT 1) and removed by the one-line fix.
6. **Every acceptance criterion proven by a test I ran.** The three criteria of `Q050-074.1` are carried by
   the cases in this file and all pass: `eachInstrumentReportsItsOwnSynthesisLoad` (per-track figures,
   both reports, decay), `aLatePeriodIsMarkedAtItsSongPosition` (the late mark and the command), and
   `aSteadyPeriodWithTheMetersAllocatesNothing` (no allocation in a rendered period); `test-8-family.log`
   EXIT 0.
7. **One undo step / no new command.** No command, undo step or reversibility class is added or changed; no
   file under `ControlCommands*` or `ControlReversibilityTable` is touched.
8. **Nothing added runs on the audio thread.** The change runs in `initTestCase` on the test thread and
   only joins the device thread; no render-path function changed. The allocation case still measures zero.
9. **Registration and gates.** No new file, so no `tests/fork-sources.txt` entry is needed (the file is
   already listed there from the feature's own commit); no inherited file changed, so
   `tests/upstream-modifications.txt` is untouched. `feature_check.py` prints `RESULT: PASS`, EXIT 0
   (`gate-1-feature-check.log`), complexity and file-length included ("no new item in your files").

## Other findings (not fixed here)

1. **The train's `Testing/Temporary/LastTest.log` is overwritten by every ctest run.** The failure the
   patrol reported was only recoverable from the retained `LastTest.log.tmp064d9`; a later 05:15 run had
   replaced the 04:13 file. Whoever triages the train needs the temp files, not `LastTest.log`.
2. **Any test that calls `Engine::init(true)` and then drives `renderNextPeriod()` itself has two
   renderers** unless it calls `audioDev()->stopProcessing()`. This file was one; the two siblings named
   above are not. A helper in the test library would prevent the next copy.
