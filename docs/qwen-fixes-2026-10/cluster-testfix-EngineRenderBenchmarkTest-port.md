ALREADY-FIXED

# cluster testfix-EngineRenderBenchmarkTest-port — the benchmark's automated pass trusted Stop to rewind; the seek that repairs it is already on this branch

The finding (`Port: train: test EngineRenderBenchmarkTest fails on the train branch`) describes a real
failure, and it is fixed in this tree: commit `89c6287971` adds the explicit seek to tick zero before the
automated measurement, and it is an ancestor of this branch's HEAD `697aa92bb9` (050/m0-train-58). The
test builds and passes here (`test-5-restored-green.log`, EXIT 0, 3 passed). No product or test file is
changed by this report, because the branch already contains both the repaired test and the transport
default under which the test passes whatever the test does.

## The failure is real, and this is its mechanism

- The assertion that failed: `tests/src/core/EngineRenderBenchmarkTest.cpp:163-164`
  `QVERIFY2(automatedPeak < 0.5f * plainPeak, ... "the automated fader did not act ...")`.
- `tests/src/core/EngineRenderBenchmarkTest.cpp:157` stops the transport between the plain and the
  automated measurement, and `:160` plays again. Before the repair the pass simply resumed where `stop()`
  left the head.
- On the train, `stop()` leaves the head where the pass halted: `include/Timeline.h:53` of
  `product/ci/m0-train-57-c3ad2945a7c6` is
  `static constexpr StopBehaviour DefaultStopBehaviour = StopBehaviour::KeepPosition;` (gui-1129), and
  `src/core/Song.cpp:1303-1304` is `case Timeline::StopBehaviour::KeepPosition: break;`.
- The automated pass therefore started near the loop end, where the Linear ramp has reached 1.0
  (`:155` `curve->putValue(loopEnd, 1.0f, false)`), so `automatedPeak` was not half of `plainPeak`.
- The repair (`tests/src/core/EngineRenderBenchmarkTest.cpp:158-159`) names the position: stop, then
  `song->setPlayPos(0, Song::PlayMode::Song)`, then play — the ramp is measured from its 0.2 start.

## Proof that the repair is on this branch (the ALREADY-FIXED evidence)

| Evidence | Command / log | Result |
| --- | --- | --- |
| the repair commit is in this branch's history | `git merge-base --is-ancestor 89c6287971 HEAD` | EXIT 0 (ancestor); the silence repair `d807ed7493` likewise EXIT 0 |
| the repair hunk is present | `sed -n '157,160p' tests/src/core/EngineRenderBenchmarkTest.cpp` | `song->stop();` / `// Stop can keep the previous position...` / `song->setPlayPos(0, Song::PlayMode::Song);` / `song->playSong();` |
| this branch's blob is the repaired one | `git rev-parse HEAD:tests/src/core/EngineRenderBenchmarkTest.cpp` | `fed9ef67e115cc7e72ef79041a6c31106e2ab890` — the post-repair blob of `89c6287971` (`index 513128b75e..fed9ef67e1`) |
| the train tips carry the same repaired blob | `git rev-parse <branch>:tests/src/core/EngineRenderBenchmarkTest.cpp` | `product/ci/m0-train-57-c3ad2945a7c6` and `product/ci/m0-train-57-082602bfeb95` = `fed9ef67e1`; `product/ci/m0-train-56-34b5e30a245f` and `product/ci/m0-train-55-3f0657056de9` = `513128b75e`, the pre-repair blob |
| the test passes on this tree | `ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` in `build/tests` | EXIT 0, `1/1 Passed` (`test-5-restored-green.log`); the binary run prints `ENGINE_BENCH 16 sample tracks, 256-frame periods: plain 36.8 us/period (x157.7 realtime), automated 39.0 us/period (x148.9 realtime)` and `Totals: 3 passed, 0 failed` (`test-2-direct.log`) |

`src/core/Song.cpp:1293-1301` is the current branch's default, `BackToStart`: `stop()` sets the ticks back
to `playStartPosition()` (saved by `Song::playSong()` at `src/core/Song.cpp:431-434`, called at `:1112`)
and clears it. So on this base `stop()` rewinds by itself and the repair is redundant here — which is why
no test can go RED at this base, and why the verdict is ALREADY-FIXED rather than a new fix (see "Why no
product or test change is committed").

## Controlled experiment: the reported failure reproduced, and the seek shown to remove it

All edits were to the test file only and are reverted; the tree is at HEAD (`git status --porcelain` empty).
The injected default stands in for gui-1129, which is not in this tree (`include/Timeline.h:157` here is
`BackToStart`, not the train's `KeepPosition`). Three edits per state: `#include "Timeline.h"`, one line in
`initTestCase` (`Engine::getSong()->getTimeline(Song::PlayMode::Song).setStopBehaviour(Timeline::StopBehaviour::KeepPosition);`),
and the presence or absence of the seek at `:159`.

| State | Build log / EXIT | Run log / EXIT | Result |
| --- | --- | --- | --- |
| HEAD as committed (no edits) | `build-1.log` EXIT 0; `build-4-restored.log` built the three targets, then `No rule to make target 'StemQualityBench'` EXIT 2 | `test-5-restored-green.log` EXIT 0 | `1/1 Passed` |
| KeepPosition injected, seek removed | `build-2-experiment-red.log` EXIT 0 | `test-3-experiment-red.log` `RUN_EXIT=1` | FAIL, `'automatedPeak < 0.5f * plainPeak' returned FALSE. (the automated fader did not act (peak 0.911604 against 1.48345))`, `Loc: [...EngineRenderBenchmarkTest.cpp(166)]` — the same numbers `89c6287971` records as its "before" run |
| KeepPosition injected, seek restored | `build-3-experiment-green.log` EXIT 0 | `test-4-experiment-green.log` `RUN_EXIT=0` | `Totals: 3 passed, 0 failed`; `ENGINE_BENCH ... plain 37.3 us/period (x155.5 realtime), automated 39.5 us/period (x146.9 realtime)` |
| experiment reverted, rebuilt from HEAD's source | see `build-4-restored.log` | `test-5-restored-green.log` EXIT 0 | green again |

(`test-3-experiment-red.log` line 6 reads `RUN_EXIT=1`; the "EXPORTED" above is a typo for "recorded".)

(`test-3-experiment-red.log` line 6 reads `RUN_EXIT=1`.)

The reproduction matching `89c6287971`'s recorded failure to six significant figures (0.911604 against
1.48345) is what identifies the finding as that exact defect rather than a different one.

## Test matrix (procedure step 3)

| Path | Case / seam | State on this base |
| --- | --- | --- |
| normal path (16 sample tracks audible, plain measurement) | `renderCostPlainAndAutomated` first half; the not-silent guard `tests/src/core/EngineRenderBenchmarkTest.cpp:147` `QVERIFY2(plainPeak > 0.05f, ...)` | PASS (`test-5-restored-green.log`) |
| failure path (the report) | automated pass starts past the ramp when `stop()` keeps the head; assertion `:163-164` | reproduced in the experiment: FAIL (`test-3-experiment-red.log`, EXIT 1) |
| exhaustion / hang | the measurement is bounded (`kPeriods` 2000, 4 periods per peak sample) and a period over 50 ms fails at `:172` ("a hang, not a slowdown"), so a stalled engine cannot pass | unchanged, PASS (36.8 us/period measured) |
| reconfiguration (the two stop behaviours) | the seek at `:159` makes the pass position independent of `stop()`: `BackToStart` (this branch) and `KeepPosition` (train-57) both pass with it | PASS both ways (`test-5-restored-green.log`, `test-4-experiment-green.log`) |
| audio-thread constraints | test-only area; the case drives `renderNextPeriod()` from the test thread with the device's processing thread stopped at `:110`; no product code changed, so no allocation, lock, wait or log is added to the audio path | unchanged |
| supported platforms | no code changed; the experiment used `Timeline::setStopBehaviour`, public in Qt 5 and Qt 6 builds, and C++20 only | builds EXIT 0 |

## Commands and EXIT codes (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-EngineRenderBenchmarkTest-port.r2/logs/`)

| Step | Command | EXIT | Log |
| --- | --- | --- | --- |
| build (baseline) | `cmake --build build --target zene EngineRenderBenchmarkTest -j4` | 0 | `build-1.log` |
| run (baseline, ctest) | `cd build/tests && ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` | 0 | `test-1.log` |
| run (baseline, binary) | `cd build/tests && ./EngineRenderBenchmarkTest` | 0 | `test-2-direct.log` |
| build (experiment RED) | `cmake --build build --target EngineRenderBenchmarkTest -j4` | 0 | `build-2-experiment-red.log` |
| run (experiment RED) | `cd build/tests && ./EngineRenderBenchmarkTest` | 1 | `test-3-experiment-red.log` |
| build (experiment GREEN) | `cmake --build build --target EngineRenderBenchmarkTest -j4` | 0 | `build-3-experiment-green.log` |
| run (experiment GREEN) | `cd build/tests && ./EngineRenderBenchmarkTest` | 0 | `test-4-experiment-green.log` |
| build (experiment reverted) | `cmake --build build --target EngineRenderBenchmarkTest DummyPacingTest PianoRollBenchmarkTest StemQualityBench -j4` | 2 (`No rule to make target 'StemQualityBench'), ctest name with no such target; the three real targets built | `build-4-restored.log` |
| run (reverted, ctest) | `cd build/tests && ctest -R '^EngineRenderBenchmarkTest$' --output-on-failure` | 0 | `test-5-restored-green.log` |
| ctest with the binary absent | `mv EngineRenderBenchmarkTest EngineRenderBenchmarkTest.hidden; ctest -R '^EngineRenderBenchmarkTest$'; mv ... back` | 8 (`316 - EngineRenderBenchmarkTest (Not Run)`) | `test-6-not-run.log`; restored binary in `test-6-binary-restored.log` |
| family | `cd build/tests && ctest -R '^(EngineRenderBenchmarkTest\|DummyPacingTest\|PianoRollBenchmarkTest)$' --output-on-failure` | 0 (3/3) | `test-7-family.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (report present, untracked) | 0 | `gates-2.log` |

## Why no product or test change is committed

- The repair is a test-only hunk and it is already applied; `89c6287971` is in this branch's history and
  this branch's blob equals the train tips' repaired blob (table above). Re-adding it would be a no-op.
- A regression test for it cannot be honest at this base: `stop()` rewinds here (`src/core/Song.cpp:1293-1301`),
  so a test written around the seek passes with the seek reverted — a test that passes without the fix is
  the wrong test. The only way to get a RED here is to change the product's default stop behaviour, which
  is a behaviour change outside this bug (and a second implementation of gui-1129, which the train owns).
- Nothing in the product is changed, so the audio path, undo, the command layer and the
  `ControlCommandsSnapshot` canary cannot move, and no project or saved data changes behaviour.

### Procedure step 4b on this closure

Step 4b reverts the product files a fix touched; this closure changes none, so its patch is empty and
there is nothing to reverse. Run anyway, for the record (`step4b.log`):

| Command | EXIT |
| --- | --- |
| `git diff -- tests/src/core/EngineRenderBenchmarkTest.cpp include/Timeline.h src/core/Song.cpp > .../logs/fix.patch` | 0, `fix.patch` is 0 bytes (`wc -c`) |
| `git apply -R .../logs/fix.patch` | 128, `error: No valid patches in input (allow with "--allow-empty")` |
| `git apply .../logs/fix.patch` | 128, the same message; `git status --porcelain` empty afterwards |

The RED/GREEN equivalent for the one hunk that matters is the controlled experiment above (same seek,
injected transport default): RED `RUN_EXIT=1`, GREEN `RUN_EXIT=0`.

## Registration and gates

No product, header, test or list file changed; only this report is added. `tests/fork-sources.txt` and
`tests/upstream-modifications.txt` therefore need no new entry (this report is a doc, not a source file).
`feature_check.py` with the report present prints (`gates-2.log`):

```
feature-check kads-testfix-EngineRenderBenchmarkTest-port (base 697aa92bb, 1 changed files; ...)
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

with the unpiped `GATE_EXIT=0` in the same log. The earlier run of the same command with no changes at all
(`gates-1.log`) printed the same table with `0 changed files`, `RESULT: PASS`, `GATE_EXIT=0`.

## Self-check

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There
   is no product change, so this item is answered by the controlled experiment: the fix hunk is the seek at
   `tests/src/core/EngineRenderBenchmarkTest.cpp:159`. With the train's transport default injected and that
   hunk removed the case FAILS, `RUN_EXIT=1` (`test-3-experiment-red.log`, the exact message and peaks the
   repair commit recorded: 0.911604 against 1.48345); with the hunk restored under the same injected default
   it PASSES, `RUN_EXIT=0` (`test-4-experiment-green.log`). At this branch's own default the seek is
   redundant (`BackToStart`, `src/core/Song.cpp:1293-1301`), so a RED is impossible without changing product
   behaviour, which is why nothing is committed as a fix.
2. **"The test is deterministic: no wall-clock timing, sleeps or races."** The case judges audio peaks from a
   fixed number of `renderNextPeriod()` calls (`periodPeak()` renders 4 periods, the first two discarded
   because the engine double-buffers its output) with the device's processing thread stopped in
   `initTestCase` (`:110`), so there is no other renderer and no sleep. The injected state of the experiment
   is the transport's stop behaviour, set through `Timeline::setStopBehaviour` — no clock, no thread. The
   only clock in the case is `microsecondsPerPeriod()`, and the gates that could fail on it are opt-in
   (`BenchmarkBaseline.h`: `ZENE_BENCH_BASELINE` / `ZENE_BENCH_WRITE`, unset in ctest) plus the 50 ms hang
   bound at `:172`. Ten-run repeatability was not re-measured here; the case passed on every run this
   session and the numbers are of the same order each time (36.8 / 39.0 / 37.3 / 39.5 us per period).
3. **"The fix is at the cause and complete: every caller and sibling checked."** The cause is the test's
   assumption that `stop()` rewinds; the repair names the position instead, so no caller is left trusting
   the transport. Inside the file the only other `stop()` is the final one at `:167`, with no measurement
   after it; `periodPeak()` and `microsecondsPerPeriod()` are local to this translation unit. Siblings of
   the behaviour: `Song::stop()`'s three cases (`src/core/Song.cpp:1283-1305`), `Timeline::setStopBehaviour`
   (`src/core/Timeline.cpp:73-79`) and the `<timeline stopbehaviour>` persistence (`src/core/Timeline.cpp:116`)
   are untouched, so every project's stored behaviour keeps working.
4. **"No collateral damage: old projects and saved data load as before."** No file in `src/`, `include/` or
   `plugins/` is touched (this report is the only change), so project loading, the `stopbehaviour` attribute,
   the command layer and undo are exactly as they were. No limit or check is added.
5. **"ALREADY-FIXED: the code (file:line) or the intended contract that shows it."** The repair hunk is at
   `tests/src/core/EngineRenderBenchmarkTest.cpp:158-159` and came in `89c6287971`, an ancestor of HEAD
   (`git merge-base --is-ancestor`, EXIT 0), carrying the same blob `fed9ef67e1` as the train tips; the
   failure it removes is `Song::stop()`'s `KeepPosition` case (`src/core/Song.cpp:1303-1304`, default
   `include/Timeline.h:53` of `product/ci/m0-train-57-c3ad2945a7c6`). The test passes on this tree:
   `ctest -R '^EngineRenderBenchmarkTest$'` EXIT 0.

## Other findings (not fixed here)

1. **`ctest` reports an unbuilt test as a failure.** With `build/tests/EngineRenderBenchmarkTest` absent,
   `ctest -R '^EngineRenderBenchmarkTest$'` exits **8** with `316 - EngineRenderBenchmarkTest (Not Run)`
   (`test-6-not-run.log`) — this lane's tree had only `zene` built before this session, so a sweep that runs
   `ctest` there sees every test "fail" without running one. That is a second way the finding's sentence can
   be true on a tree whose test is fine.
2. **The train-56 and train-55 lines still carry the pre-repair test blob** (`513128b75e`), so a lane cut from
   those bases will see this failure again; on the train-57 and train-58 lines it is repaired (`fed9ef67e1`).
   Nothing to do here, recorded so the next patrol does not re-open it as a new defect.
3. **This lane's `build/tests` had no test binaries at all** (only `zene` was built); the first `ctest` in this
   session therefore had to be preceded by building the target (`build-1.log`). Worth knowing before reading a
   "0 tests passed" line as a product failure.
