FIXED

# cluster testfix-EngineRenderBenchmarkTest-port — the automated-fader measurement now pins the transport behaviour and rewinds explicitly (port of `5e0057a06b`)

The finding (`Port: train: test EngineRenderBenchmarkTest fails on the train branch`) is real. The
automated measurement read the master fader wherever `Song::stop()` left the play head: since gui-1129
a stopped transport keeps its position, so the pass resumed part way up the 0.2 → 1.0 automation ramp and
`QVERIFY2(automatedPeak < 0.5f * plainPeak, ...)` failed. This branch still defaults to `BackToStart`
(`include/Timeline.h:157`), so the old test passed here by luck of a default it did not state. The port
of commit `5e0057a06b` (this branch: ported test hunk, product untouched) pins
`Timeline::StopBehaviour::KeepPosition` — the behaviour train-57 made the default — and rewinds with
`timeline.setTicks(0)`, so the assertion is decided by the test's own setup and can fail here.

## The code, and the ported change

- `tests/src/core/EngineRenderBenchmarkTest.cpp:165-169` (after the port):

  ```cpp
  Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
  timeline.setStopBehaviour(Timeline::StopBehaviour::KeepPosition);
  song->stop();
  timeline.setTicks(0);
  song->playSong();
  ```

  with `#include "Timeline.h"` at `:63`. Ported from `5e0057a06b` ("Make EngineRenderBenchmarkTest rewind
  the transport explicitly instead of relying on Stop, which keeps its position by default since
  gui-1129, preserving the audible-automation assertion"), whose test hunk is the same eleven lines on the
  pre-repair blob.
- `Song::setPlayPos(tick_t, PlayMode)` is exactly `getTimeline(playMode).setTicks(ticks)`
  (`include/Song.h:372-375`), so `timeline.setTicks(0)` replaces the earlier
  `song->setPlayPos(0, Song::PlayMode::Song)` (commit `89c6287971`) with identical effect, and names the
  timeline the pin is set on.
- The cause on the train: `Song::stop()` switches on `timeline.stopBehaviour()`; `BackToStart` rewinds
  (`src/core/Song.cpp:1293-1301`), `KeepPosition` is a `break` that leaves the head where the pass halted
  (`src/core/Song.cpp:1303-1304`). Train-57's default is `KeepPosition` (`include/Timeline.h:53` of
  `product/ci/m0-train-57-c3ad2945a7c6`, gui-1129); this branch's is `BackToStart`
  (`include/Timeline.h:157` here). Pinning it makes the case fail the same way on either base.

No product file is changed: gui-1129, `Song::stop()`, `Timeline::setStopBehaviour` and the persisted
`stopbehaviour` attribute (`src/core/Timeline.cpp:116`) stay exactly as they are.

## RED / GREEN, with the step-4b patch cycle (logs in `.../testfix-EngineRenderBenchmarkTest-port.r3/logs/`)

`fix.patch` is the one-line rewind — the hunk whose presence is the fix. It was produced against the
pinned variant staged in the index (`git diff -- tests/src/core/EngineRenderBenchmarkTest.cpp`, exit 0):

```
@@ -165,6 +165,7 @@ private slots:
  		Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
  		timeline.setStopBehaviour(Timeline::StopBehaviour::KeepPosition);
  		song->stop();
 +		timeline.setTicks(0);
  		song->playSong();
```

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build (ported) | `cmake --build build --target zene EngineRenderBenchmarkTest -j4` | 0 | `build-1-ported.log` |
| run (ported) | `cd build/tests && ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` | 0 | `test-1-ported-green.log` (`1/1 ... Passed 0.81 sec`, `100% tests passed out of 1`) |
| 4b patch | `git diff -- tests/src/core/EngineRenderBenchmarkTest.cpp > logs/fix.patch` | 0 | `fix.patch` (the hunk above) |
| 4b reverse | `git apply -R logs/fix.patch` | 0 | `step4b-apply.log` (`REVERSE_APPLY_EXIT=0`) |
| build (RED) | `cmake --build build --target EngineRenderBenchmarkTest -j4` | 0 | `build-2-4b-red.log` |
| run (RED) | `cd build/tests && ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` | **8** | `test-2-4b-red.log` |
| 4b forward | `git apply logs/fix.patch` | 0 | `step4b-apply.log` (`APPLY_EXIT=0`) |
| build (GREEN) | `cmake --build build --target EngineRenderBenchmarkTest -j4` | 0 | `build-3-4b-green.log` |
| run (GREEN) | `cd build/tests && ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` | 0 | `test-3-4b-green.log` (`Passed 0.83 sec`, `100% tests passed out of 1`) |
| family build | `cmake --build build --target DummyPacingTest PianoRollBenchmarkTest -j4` | 0 | `build-4-family.log` |
| family run | `cd build/tests && ctest -R '^(EngineRenderBenchmarkTest\|DummyPacingTest\|PianoRollBenchmarkTest)$' --output-on-failure` | 0 (3/3) | `test-4-family.log` |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

The RED run's failure is the reported one, from `test-2-4b-red.log`:

```
1/1 Test #316: EngineRenderBenchmarkTest ........***Failed    0.65 sec
FAIL!  : EngineRenderBenchmarkTest::renderCostPlainAndAutomated() 'automatedPeak < 0.5f * plainPeak'
         returned FALSE. (the automated fader did not act (peak 0.911604 against 1.48345))
   Loc: [../../tests/src/core/EngineRenderBenchmarkTest.cpp(171)]
0% tests passed, 1 tests failed out of 1
```

Line 171 is the first line of the `QVERIFY2` in the rewind-less variant (with the rewind it is `:172`);
the peaks are the same numbers the source commit records, so this is the same defect, not a new one.
After the forward apply the file's sha256 is `4a3bcda5bcc083deac18bc6c4df99ea2f47990b991af0464b3b12b4962d2d5d7`,
identical to `logs/ported-EngineRenderBenchmarkTest.cpp` taken from the ported state.

## Test matrix (procedure step 3)

| Path | Case / seam | State on this tree |
| --- | --- | --- |
| normal path (16 sample tracks audible, plain measurement) | `renderCostPlainAndAutomated`, not-silent guard `tests/src/core/EngineRenderBenchmarkTest.cpp:147` | PASS (`test-3-4b-green.log`) |
| failure path (the report) | the automated pass must start at the ramp's 0.2 end; assertion `:172-173` | FAIL without the rewind, EXIT 8 (`test-2-4b-red.log`); PASS with it (`test-3-4b-green.log`) |
| exhaustion / hang | 2000 `renderNextPeriod()` periods per measurement, 4 periods per peak sample, and the 50 ms-per-period bound (`:181`) | PASS, no unbounded wait |
| reconfiguration (both stop behaviours) | the pin forces `KeepPosition` (train-57's default) so `stop()` never decides the measurement; `BackToStart` (this branch's default) is replaced by the pin | PASS with the rewind under `KeepPosition`; the case no longer depends on the branch default |
| audio-thread constraints | test-only change; the case drives `renderNextPeriod()` from the test thread after `initTestCase` stops the device's processing thread (`:110`); no allocation, lock, wait or log is added to the audio path | unchanged |
| supported platforms | C++20, Qt 5 and Qt 6: `Timeline::setStopBehaviour`/`setTicks` and `Song::getTimeline(PlayMode)` are plain public API; no Qt-6-only call | builds EXIT 0 on this box (GCC 16.2.1, Qt 6.12.0) |

## Registration and gates

`tests/src/core/EngineRenderBenchmarkTest.cpp` already exists and is listed in `tests/all-sources.txt`
(line 3052); no list file changes, and no new file is added. `feature_check.py` with the change staged
(`gates-1.log`, unpiped `GATE_EXIT=0`):

```
feature-check kads-testfix-EngineRenderBenchmarkTest-port (base 697aa92bb, 2 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** The
   fix is test-side, so the revert is `git apply -R logs/fix.patch`, which removes the one-line rewind
   from the pinned variant: `ctest -R '^EngineRenderBenchmarkTest$'` then exits **8** with
   `'automatedPeak < 0.5f * plainPeak' returned FALSE ... (peak 0.911604 against 1.48345)` at
   `EngineRenderBenchmarkTest.cpp(171)` (`test-2-4b-red.log`); after `git apply logs/fix.patch` it exits
   **0** (`test-3-4b-green.log`). Builds in both states exit 0 (`build-2-4b-red.log`,
   `build-3-4b-green.log`), and `step4b-apply.log` holds `REVERSE_APPLY_EXIT=0` and `APPLY_EXIT=0`. The
   ported state before the cycle also passed: `test-1-ported-green.log`, EXIT 0.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The case is a fixed number of
   `renderNextPeriod()` calls (`periodPeak()` renders 4 periods and discards the first two because the
   engine double-buffers; `microsecondsPerPeriod()` renders 50 warm-up periods and then 2000) driven from
   the test thread with the device's processing thread stopped at `:110`, so no other renderer and no
   sleep. The state that decides the outcome is injected by the test itself, not by a clock or a thread:
   `timeline.setStopBehaviour(KeepPosition)` and `timeline.setTicks(0)`. The only clock is the reported
   cost; the gates on it are opt-in (`BenchmarkBaseline.h`: `ZENE_BENCH_BASELINE` / `ZENE_BENCH_WRITE`,
   unset under ctest) plus the 50 ms hang bound. Two runs of the binary this session gave the same
   verdicts (PASS before and after the cycle, FAIL with the rewind removed).
3. **"The fix is at the cause and complete: every caller and sibling checked."** The cause is that the
   measurement inherited its start position from a transport default; the test now states the behaviour
   (the pin) and the position (the rewind). The replacement is exact: `Song::setPlayPos(tick_t, PlayMode)`
   is `getTimeline(playMode).setTicks(ticks)` (`include/Song.h:372-375`), so the earlier seek and
   `timeline.setTicks(0)` do the same thing on the same timeline object. Inside the file the only other
   `stop()` is the final one at `:176`, after the last measurement, and `periodPeak()` /
   `microsecondsPerPeriod()` are local helpers. Siblings of the behaviour are untouched: `Song::stop()`'s
   three cases (`src/core/Song.cpp:1283-1305`), `Timeline::setStopBehaviour` (`src/core/Timeline.cpp:73-79`)
   and the saved `stopbehaviour` attribute (`src/core/Timeline.cpp:116`).
4. **"No collateral damage: old projects and saved data load as before."** No file under `src/`,
   `include/` or `plugins/` is touched, so project loading, the `stopbehaviour` attribute, the command
   layer, undo and the audio path are byte-for-byte as they were; no limit or check is added. The test
   file itself only gains the pin and the explicit rewind.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE ..."** Not claimed — the verdict is `FIXED`. The
   previous round's verdict was ALREADY-FIXED because that repair (the bare seek) could not fail at this
   base; the port removes that weakness by pinning `KeepPosition`, which is what this RED shows.

## Other findings

- The earlier repair on this branch (`89c6287971`, a bare `song->setPlayPos(0, Song::PlayMode::Song)`)
  made the case pass here but could not make it fail here, because this base's `BackToStart` default
  rewound on its own (`src/core/Song.cpp:1293-1301`). Pinning the behaviour is what turns the assertion
  into a check that holds on both train lines — worth remembering for the other tests gui-1129 touched.
- `ctest` reports a test whose binary was never built as a failure (`***Not Run`, exit 8), so a lane's
  `build/tests` with only `zene` built reports every test as failing without running one. Observed in the
  previous round, not re-run here.
- The benchmark's only timing gates remain opt-in (`BenchmarkBaseline.h`); the 50 ms bound is a hang guard,
  not a performance assertion.
