FIXED

# cluster testfix-MixerStripFeaturesTest — the VU case fed the needle while the dummy device rendered silence behind it

## Verdict: REAL (a defect in the test), fixed at the cause

`MixerStripFeaturesTest::theStripMenuSetsThatStripsMeterMode` feeds a steady −18 dBFS sine to channel 1
by hand (`mixerstrip::updateMeters`, `tests/src/gui/MixerStripFeaturesTest.cpp:331` on this branch) and then
asserts that the strip fader's peak reads −18 dBFS within 0.2 dB (`:334`). But the case never stopped the
engine's dummy audio device: `guitest::startGui` builds the real `GuiApplication`
(`tests/src/gui/GuiTestApplication.h:55`, `Engine::init(false)` at `src/gui/GuiApplication.cpp:215`), which
opens the devices and starts processing (`src/core/Engine.cpp:86-91`), and `AudioDummy` is a `QThread` whose
`run()` renders a period per real-time period (`include/AudioDummy.h:93-96` start, `:103-123` the paced loop).
Every one of those periods runs the mixer over channel 1's silence buffer and calls
`mixerstrip::updateMeters` (`src/core/Mixer.cpp:906`), which in VU mode runs the needle integrator over zero
samples (`src/core/MixerStrip.cpp:344` → `src/core/StripMeters.cpp:148-154`, the two one-pole stages at
`:90-114`). So silence periods fold into the by-hand feeding in proportion to how long the feeding loop takes
in wall-clock time: alone the loop finishes before a period lands and the needle sits at −18 dB; in the
promoting bar, running beside the rest of the suite, periods land between the by-hand blocks (and between the
last block and the read) and drag it off. The product is correct — two writers feeding one needle must not be
run at once, and the test was the second writer. The fix stops the dummy device in `initTestCase` (joining its
thread, `src/core/audio/AudioDevice.cpp:137-142` and `:158-169`), the same seam
`tests/src/core/ArticulationPlaybackTest.cpp:275` uses, and pins the premise with an assertion. No product
file changed, no tolerance widened, no assertion weakened.

## Evidence that this is the reported failure

The promoting bar's own log (`~/.config/kads/zene/state/runs/train/20261210T032532195Z/bar.log`, lines
4284-4285) holds exactly one failure for this test, and it is the needle assertion:

```
FAIL!  : MixerStripFeaturesTest::theStripMenuSetsThatStripsMeterMode() 'std::abs(20.f * std::log10(strip(1)->fader()->getPeak_L()) + 18.f) < 0.2f' returned FALSE. ()
   Loc: [/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/zene-cachyos/tests/src/gui/MixerStripFeaturesTest.cpp(328)]
Totals: 10 passed, 1 failed, 0 skipped, 0 blacklisted, 2477ms
```

(line 328 there is 334 here, shifted by the six added lines; the assertion text is unchanged.)

On this tree the unmodified test passes alone (`test-1.log`, EXIT 0), as the finding says. The mechanism was
reproduced on demand with a temporary, reverted experiment: with the device left running, the feeding loop
was followed by a wait for the device to complete three periods, and the same assertion failed with the
needle at −18.5166 dB (`test-3-experiment.log`, EXIT 1):

```
QDEBUG : MixerStripFeaturesTest::theStripMenuSetsThatStripsMeterMode() EXPERIMENT periods 238 -> 241 vuL db -18.5166
FAIL!  : MixerStripFeaturesTest::theStripMenuSetsThatStripsMeterMode() 'std::abs(20.f * std::log10(strip(1)->fader()->getPeak_L()) + 18.f) < 0.2f' returned FALSE. ()
```

Three silence periods (1,536 frames at the default period) move the settled needle by half a dB, more than
the 0.2 dB the case allows; in the bar the loop itself stretches, so the periods land inside the feeding as
well as after it.

## The fix

The change is six lines in `tests/src/gui/MixerStripFeaturesTest.cpp` only (registration already present at
`tests/fork-sources.txt:3369`, so no list changed):

```cpp
		// This file is the audio thread for every period it feeds by hand: the dummy device
		// GuiApplication started renders silence periods of its own, and a silence period folded
		// into the VU feeding in theStripMenuSetsThatStripsMeterMode drags the needle off the
		// -18 dBFS reference (the promoting-bar failure at that case's peak assertion).
		Engine::audioEngine()->audioDev()->stopProcessing();
		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
```

`stopProcessing()` clears the running flag and joins the device thread, so from `initTestCase` on, the only
renderer is the test thread's own by-hand feeding and `renderNextPeriod()` calls. The `QVERIFY2` pins that
premise: it fails deterministically if the device is left running again (the regression assertion, proved in
step 4b below). `#include "AudioDevice.h"` was already in the file (`:55`).

Every other case in the file was checked for a use of the device thread: none waits on it (the only
`processEvents` is the menu-proof grab at `:157`); the Input Meters case already called `stopProcessing()`
itself before its by-hand periods (`:424` now; a second call on a finished thread returns at once) and still
passes; the hovered-fader and fader-menu cases read values the test sets itself. The LUFS half of the VU case
reads the same by-hand feeding through `feedMeter` (`src/gui/MixerViewOptions.cpp:456-462`), so it is covered
by the same stop. No assertion, timeout or tolerance was changed, skipped or widened.

## Test matrix (procedure step 3)

| Path | Covered by | State on this tree |
| --- | --- | --- |
| normal: the case's menu choice sets channel 1's mode alone, the −18 dBFS sine settles the needle at 0 VU, the bar reads it, LUFS then reads loudness | `theStripMenuSetsThatStripsMeterMode` | PASS (`test-8-4b-green.log`) |
| failure (the report): silence periods from the dummy thread folded into the feeding | regression assertion at `MixerStripFeaturesTest.cpp:214`; mechanism shown by `test-3-experiment.log` | RED without the stop line: EXIT 8 (`test-7-4b-red.log`); GREEN with it: EXIT 0 (`test-8-4b-green.log`) |
| exhaustion: the feeding loop is bounded by sample count (one second of blocks), the decay loop in the Input Meters case by poll count | `theStripMenuSetsThatStripsMeterMode`, `theInputMetersWindowShowsEachInput` | PASS |
| reconfiguration: a strip whose own mode is VU vs the view default, and the master/other strips | `theStripMenuSetsThatStripsMeterMode`, `theStripMeterModeChoicesReadInWords` | PASS |
| audio thread: test-only change; it joins the device thread off the render path and adds nothing to any render function | whole file; no product file changed (`product-diff.patch`, 0 bytes) | PASS |
| supported platforms: public API only (`AudioDevice::stopProcessing()`, `isRunning()`), no Qt-6-only call, no new file | build with the project's flags | build EXIT 0 (`build-7-4b-green.log`) |

## Commands and EXIT codes (logs in `.../testfix-MixerStripFeaturesTest.r1/logs/`)

| Step | Command (cwd `build/tests` unless shown) | EXIT | Log |
| --- | --- | --- | --- |
| build, baseline | `cmake --build build --target MixerStripFeaturesTest -j4` (repo root) | 0 | build-1.log |
| run, baseline (test unchanged) | `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | 0 | test-1.log |
| RED: premise assertion added, no `stopProcessing()` | build / `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | 0 / **8** | build-2-red.log, test-2-red.log |
| experiment: device left running, three periods waited after the feeding | build / `./MixerStripFeaturesTest theStripMenuSetsThatStripsMeterMode` | 0 / **1** | build-3-experiment.log, test-3-experiment.log |
| GREEN | build / `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | 0 / 0 | build-4-green.log, test-4-green.log |
| family targets built | `cmake --build build --target MixerStripTest StripMeterModeTest MixerMeteringTest MixerModesTest -j4` | 0 | build-5-family.log |
| family | `ctest -R '^(MixerStripFeaturesTest\|MixerStripTest\|StripMeterModeTest\|MixerMeteringTest\|MixerModesTest)$' --output-on-failure` (5/5) | 0 | test-5-family.log |
| determinism | `ctest -R '^MixerStripFeaturesTest$' --repeat until-fail:10` (10/10) | 0 | test-6-repeat10.log |
| 4b reverse | `git apply -R .../logs/fix.patch` | 0 | apply-reverse-4b.log |
| 4b RED | build / `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | 0 / **8** | build-6-4b-red.log, test-7-4b-red.log |
| 4b forward | `git apply .../logs/fix.patch` | 0 | apply-forward-4b.log |
| 4b GREEN | build / `ctest -R '^MixerStripFeaturesTest$' --output-on-failure` | 0 / 0 | build-7-4b-green.log, test-8-4b-green.log |
| product diff | `git diff -- src include plugins > logs/product-diff.patch` (0 bytes) | 0 | product-diff.patch |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`RESULT: PASS`) | gates-1.log |

The procedure's `git diff -- <product files>` is empty by construction: this is a test-only fix, so there is
no product hunk to reverse. `logs/fix.patch` is the red→green diff of the one behavioural line in the test —
the `stopProcessing()` call — with the regression assertion and its comment present in both states:

```diff
--- a/tests/src/gui/MixerStripFeaturesTest.cpp
+++ b/tests/src/gui/MixerStripFeaturesTest.cpp
@@ -210,6 +210,7 @@
 		// GuiApplication started renders silence periods of its own, and a silence period folded
 		// into the VU feeding in theStripMenuSetsThatStripsMeterMode drags the needle off the
 		// -18 dBFS reference (the promoting-bar failure at that case's peak assertion).
+		Engine::audioEngine()->audioDev()->stopProcessing();
 		QVERIFY2(!Engine::audioEngine()->audioDev()->isRunning(), "the dummy device rendered periods behind this case");
 		ControlRegistry::setReady(true);
```

The 4b RED prints exactly the assertion the fix exists for (`test-7-4b-red.log`, EXIT 8):

```
FAIL!  : MixerStripFeaturesTest::initTestCase() '!Engine::audioEngine()->audioDev()->isRunning()' returned FALSE. (the dummy device rendered periods behind this case)
   Loc: [../../tests/src/gui/MixerStripFeaturesTest.cpp(213)]
Totals: 1 passed, 1 failed, 0 skipped, 0 blacklisted, 3753ms
```

(line 213 there is 214 in the fixed file, the stop line being absent in the RED state.)

## Self-check

1. **The regression test FAILS with the change reverted and PASSES with it.** The change is test-only (no
   product file), so "reverted" means `git apply -R logs/fix.patch` (EXIT 0, `apply-reverse-4b.log`), which
   removes the one behavioural line: build EXIT 0 (`build-6-4b-red.log`), `ctest -R
   '^MixerStripFeaturesTest$'` EXIT **8** (`test-7-4b-red.log`, the assertion above); `git apply
   logs/fix.patch` (EXIT 0, `apply-forward-4b.log`), build EXIT 0 (`build-7-4b-green.log`), ctest EXIT **0**
   (`test-8-4b-green.log`). The same pair held for the initial RED/GREEN (`test-2-red.log` EXIT 8,
   `test-4-green.log` EXIT 0), and the mechanism itself was reproduced (`test-3-experiment.log` EXIT 1, the
   bar's own assertion at −18.5166 dB).
2. **Deterministic: no wall-clock timing, sleeps or races.** The premise is a state query, not a measurement:
   `AudioDevice::isRunning()` right after `AudioDevice::stopProcessing()`, which joins the device thread
   (`src/core/audio/AudioDevice.cpp:137-142`, `:158-169`). After that the test thread is the only renderer,
   the VU feeding is a fixed count of sample blocks (`:331`), and the needle arithmetic is frame-count based
   (`src/core/StripMeters.cpp:100-114`). No sleep, no `QTRY`, no widened tolerance. `--repeat
   until-fail:10` passes 10/10 (`test-6-repeat10.log`).
3. **At the cause and complete: every caller and sibling checked.** The cause is the second renderer
   `Engine::init` starts; stopping it in `initTestCase` covers every case in the file, including the LUFS
   half of the VU case, which reads the same by-hand feeding (`src/gui/MixerViewOptions.cpp:456-462`). The
   one sibling that rendered by hand and stopped the device itself (`theInputMetersWindowShowsEachInput`,
   stop at `:424`) still passes, and its now-redundant stop is harmless on a finished thread. The sibling
   files that drive the engine the same way already stop the device
   (`tests/src/core/ArticulationPlaybackTest.cpp:275`), and the family passes 5/5 (`test-5-family.log`).
   No product caller changed, so there is no second path to keep consistent.
4. **No collateral damage.** No product file changed at all (`git diff -- src include plugins` is empty,
   `product-diff.patch` 0 bytes), so old projects, saved data, the command registry and the
   `ControlCommandsSnapshot` canary are untouched; no limit or check was added that any caller could exceed —
   the added assertion runs once, in this test's own setup. Undo is untouched (no command added, no step
   changed) and nothing new runs on the audio thread: the change runs on the test thread in `initTestCase`
   and only joins the device thread.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed — the verdict is `FIXED`. The behaviour that made the bar's
   run fail is the dummy device's own thread (`include/AudioDummy.h:103-123`, started by
   `src/core/Engine.cpp:91` through `src/gui/GuiApplication.cpp:215`) folding silence periods into the
   by-hand VU feeding (`src/core/Mixer.cpp:906` → `src/core/StripMeters.cpp:148-154`); the bar's log
   (`20261210T032532195Z/bar.log:4284-4285`) and the controlled experiment (`test-3-experiment.log`) show the
   same assertion failing, and the one-line stop removes it.

Registration: the file is already a fork source (`tests/fork-sources.txt:3369`), so no list changed. Gates:
`feature_check.py` prints `RESULT: PASS`, EXIT 0 (`gates-1.log`) — every row, complexity and file-length
included ("no new item in your files"). No skip, `QEXPECT_FAIL` or weakened assertion was added; the file's
pre-existing `QSKIP` for a build without the console module is unchanged.

## Other findings (not fixed here)

- Any GUI test built on `guitest::startGui` that feeds meters or renders periods by hand has the same second
  renderer unless it stops the dummy device; this file's Input Meters case already did, this fix makes the
  whole file do it in `initTestCase`. A stop inside `startGui` itself would prevent the next copy — that
  changes the shared test harness for every GUI test, so it is left to its owner.
- `theConsoleSectionEditsItsChannel` proves drag coalescing with the undo window set to 400 ms and three
  back-to-back model edits (`control.set_undo_coalescing`, `ControlUndoCoalescing.cpp:53-54` compares against
  `QElapsedTimer`). It passed in the promoting bar and is not the reported failure; making it clock-free
  would need an injected-clock seam on `UndoCoalescer`, which is product surface beyond this fix.
