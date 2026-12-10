ALREADY-FIXED

# testfix-AutomationRenderAllocationTest

Cluster: `testfix-AutomationRenderAllocationTest` ("train: test AutomationRenderAllocationTest fails on the train
branch"). Branch `bugs/qwen-testfix-AutomationRenderAllocationTest`, base `050/m0-train-57` =
`005dcb217181ec30a774f9de43400a56337095b6` (the branch head when this job started; `git log --oneline
050/m0-train-57..HEAD` listed no commits).

## Verdict

The failing test the finding names is already repaired on this branch. The base already contains the repair commit
`6e6db606b3` ("fix(train-repair): Fix AutomationRenderAllocationTest warm-up to cross an automation tick when playback
begins partway through one"), and the test passes here on the unchanged tree (3 runs, exit 0 each). I added no product
code and changed no test.

## Evidence

1. The repair is in the base, not waiting for this job:

```
$ git merge-base --is-ancestor 6e6db606b3 050/m0-train-57 && echo "REPAIR_IN_TRAIN57=yes" || echo "REPAIR_IN_TRAIN57=no"
REPAIR_IN_TRAIN57=yes
$ git rev-parse 050/m0-train-57
005dcb217181ec30a774f9de43400a56337095b6
$ git log --oneline 050/m0-train-57..HEAD | wc -l
0
```

2. The repair is the tick-crossing warm-up at `tests/src/core/AutomationRenderAllocationTest.cpp:356-360`:
   `song->getTimeline().setFrameOffset(1.0f);` followed by `warmPeriods = ceil(Engine::framesPerTick() /
   audio->framesPerPeriod()) + 1` real `processNextBuffer()` calls before `project.verifyApplied()`.

3. The documented failure that repair fixed is `docs/automation-render-allocation-train-repair.md:9`: "before edit
   failed (198 of 200 warm-up values missing); after edit passed (1/1)".

4. The test passes on this branch with the tree exactly as committed: `test-1.log` (ctest, 45.67 s, EXIT=0),
   `test-2-direct.log` (the binary itself, 15 passed / 0 failed, 45.9 s, EXIT=0), `out.log` (EXIT=0, 45 s, peak RSS
   246,988 kB). A failure would need a non-zero exit; there is none.

5. Not a timeout and not a resource problem: the test carries no `TIMEOUT` property
   (`ctest -R '^AutomationRenderAllocationTest$' --show-only=json-v1` lists none, `test-6-props.json`), so CTest's
   default 1500 s applies; observed runtime 45-50 s at load average 14-17. Peak RSS 247 MB, so no OOM risk.

## What I ran (verbatim, with exit codes)

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-AutomationRenderAllocationTest.r1/logs`.

| command | EXIT | log |
| --- | --- | --- |
| `CCACHE_DIR="$PWD/build/ccache" CCACHE_TEMPDIR="$PWD/build/ccache" cmake --build build --target zene AutomationRenderAllocationTest -j4` | 0 | `build-1.log` |
| from `build/tests`: `ctest -R '^AutomationRenderAllocationTest$' --output-on-failure` | 0 | `test-1.log` |
| from `build/tests`: `./AutomationRenderAllocationTest` (direct, prints every slot) | 0 | `test-2-direct.log` |
| `/home/kruzzzzy/.config/kads/zene/state/runs/testfix-AutomationRenderAllocationTest.r1/tmp/rss.sh <worktree>/build/tests /home/kruzzzzy/.config/kads/zene/state/runs/testfix-AutomationRenderAllocationTest.r1/logs` (runs the binary, samples `VmHWM` every second) | 0 | `out.log` (`PEAK_VmHWM_KB=246988`) |
| `git diff 6e6db606b3^..6e6db606b3 -- tests/src/core/AutomationRenderAllocationTest.cpp > repair-test-hunk.patch` | 0 | `repair-test-hunk.patch` |
| `git apply -R repair-test-hunk.patch` (put the test back in its pre-repair shape) | 0 | `git status --short` showed ` M tests/src/core/AutomationRenderAllocationTest.cpp` |
| `cmake --build build --target AutomationRenderAllocationTest -j4` (pre-repair test) | 0 | `build-2-red.log` |
| from `build/tests`, three times: `ctest -R '^AutomationRenderAllocationTest$' --output-on-failure --no-tests=error` | 0, 0, 0 | `test-4-red.log`, `test-4-red-2.log`, `test-4-red-3.log` |
| `git apply repair-test-hunk.patch` (restore) | 0 | `git status --short` empty |
| `cmake --build build --target AutomationRenderAllocationTest -j4` | 0 | `build-3-green.log` |
| from `build/tests`: `ctest -R '^AutomationRenderAllocationTest$' --output-on-failure --no-tests=error` | 0 | `test-5-green.log` |
| `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/testfix-AutomationRenderAllocationTest.r1/logs/gates python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (before this report existed) | 0 | `gates-1.log` |
| the same command again, with this report in the tree (`.../logs/gates-2`) | 0 | `gates-2.log` |

`gates-2.log` (unpiped exit code 0, taken with the report present):

```
feature-check kads-testfix-AutomationRenderAllocationTest (base 005dcb217, 1 changed files; ...)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

## Extra check: the repair is not load-bearing on this train either

I reverted the train repair hunk in the working tree (`git apply -R`, EXIT=0), rebuilt (`build-2-red.log`, EXIT=0) and
ran the test three times: EXIT=0 each (`test-4-red.log`, `test-4-red-2.log`, `test-4-red-3.log`). So on
`050/m0-train-57` the pre-repair warm-up no longer misses the tick. The train-57 merges changed the transport's
stop/play phase (commit `89c6287971` in the base records that the transport now retains its position after `stop()`),
which is the most likely reason the old precondition no longer occurs; I did not bisect it. The repair stays as it is
(it is correct and strictly safer); it is simply backed up by the product behaviour now.

This also means there is no configuration of this branch in which I could show a red run: the failing precondition is
not reachable any more, on either shape of the test. That is why the artifact is a `code-reference`, not a
`regression-test`.

## Test matrix (regression target and dependencies confirmed present)

The test binary exercises one product read, `Song::processNextBuffer` -> the automation read, and its scratch
(`AutomationRenderScratch`, `Song::fillAutomatedValues`, `automationScratchOverflows`,
`resizeAutomationScratchForTest`, `automationWriteDrainTimer`). All dependencies exist in the tree; the target builds
and the binary runs (15 passed).

| path | slot | what it pins |
| --- | --- | --- |
| normal, no automation | `aPeriodWithNoAutomationAllocatesNothing` | 8 realtime periods, 0 allocations |
| normal, absolute clip | `aPeriodWithAbsoluteAutomationAllocatesNothing` | value applied, 0 allocations over 8 periods |
| normal, relative clip | `aRelativeClipOffsetsItsModel` | 50 + 25 = 75, and the QMap agrees |
| normal, one read | `theScratchAndTheMapAreTheSameRead` | audio-thread scratch == control-thread `automatedValuesAt` |
| failure (control path) | `anOverflowingReadIsRedoneAndStillAppliesEveryClip` | forced overflow: counted, allocating redo applies every clip |
| failure (render path) | `anOverflowOnTheRenderPathAllocatesNothingAndTheControlThreadGrowsTheScratch` | held tick, 0 allocations in `RealtimeScope`, drain timer grows the scratch, then all 200 apply |
| exhaustion | `aFullScratchDropsAndCountsInsteadOfGrowing` | bounded scratch drops and counts; unbounded grows |
| exhaustion | `targetsAddedToAnExistingClipPastTheCapacityAreAllApplied` | edit path past capacity: no overflow, all applied, 0 allocations |
| reconfiguration (undo / load) | `aClipRestoredFromItsSavedStateIsAppliedInFull` | save -> drop -> `loadSettings` -> `resolveAllIDs` |
| reconfiguration (copy) | `aCopiedClipDoublesItsTargetsAndStillFits` | clip copy doubles targets, scratch still fits |
| reconfiguration (recording) | `afterAutomationRecordingThePeriodsStillFit` | post-recording periods apply every target, 0 allocations |
| audio thread | `startingFrozenTakeDoesNotAllocateOnRealtimePath` | frozen-take pass start: 0 allocations inside `RealtimeScope` |
| cost | `theBookkeepingCostsMicrosecondsPerEdit` | per-edit fast path and one exact recount per doubling (printed, loose bounds) |
| build / platforms | `build-1.log`, `build-3-green.log` | C++20 + Qt 5/6-portable test code; `#ifdef LMMS_RTSAN` scales the cost case down for the `-O0` sanitizer build; builds RelWithDebInfo here |

## Self-check

- **ASK: the regression test fails with your product change reverted and passes with it (exit codes).** No product
  change was made (claim-only closure), so there is nothing to revert. What I could check I did: reverting the
  already-landed repair hunk and rebuilding still passes 3/3 (`test-4-red*.log`, EXIT=0), and restoring it passes
  (`test-5-green.log`, EXIT=0). I report that rather than claim a red run I did not see.
- **ASK: the test is deterministic - no wall-clock timing, sleeps or races (name the seam or injected values).** It
  drives the periods itself (`Engine::audioEngine()->audioDev()->stopProcessing()` in `initTestCase`), so no audio
  thread and no event loop are involved. Injected seam: `Song::getTimeline().setFrameOffset(1.0f)` plus a warm-up of
  `ceil(framesPerTick / framesPerPeriod) + 1` periods instead of trusting one buffer
  (`AutomationRenderAllocationTest.cpp:356-360`); the scratch capacity is forced through
  `Song::resizeAutomationScratchForTest(8)`; the control-thread drain is fired by invoking the `timeout` signal of
  `automationWriteDrainTimer` directly (`Qt::DirectConnection`), not by waiting for a timer. The one wall-clock
  assertion is pre-existing (`theBookkeepingCostsMicrosecondsPerEdit`, bounds 5000 ns and 200 ms) and I did not touch
  it; measured margins in `test-2-direct.log`: 30.8 ns and 1.490 ms, i.e. 160x and 134x. Allocation counts are
  thread-local (`tests/AllocationProbe.h`), so they are not shared with other threads.
- **ASK: the fix is at the cause and complete - every caller and sibling checked.** I changed nothing, so no caller
  or sibling can drift from a change of mine. I read the whole test file and all 15 slots. The tick-crossing warm-up
  (`AutomationRenderAllocationTest.cpp:356-360`) is the only place that depended on the sub-tick phase: `framesPerTick`
  is `sampleRate * 60 * 4 / DefaultTicksPerBar / tempo` (`src/core/Engine.cpp:143-147`, `DefaultTempo = 140` in
  `include/Song.h:79`), i.e. ~394 frames at 44.1 kHz, so one buffer can miss a tick. The other value-verifying slots
  (`targetsAddedToAnExistingClipPastTheCapacityAreAllApplied`, `aClipRestoredFromItsSavedStateIsAppliedInFull`,
  `aCopiedClipDoublesItsTargetsAndStillFits`, `afterAutomationRecordingThePeriodsStillFit`) run 10 periods (4 warm +
  6 counted), which spans several ticks; `theScratchAndTheMapAreTheSameRead` and `aRelativeClipOffsetsItsModel`
  pass an explicit `TimePos`. All of them passed in every run above.
- **ASK: no collateral damage - old projects load, limits do not reject legitimate callers.** No product file, no
  save format, no limit and no test assertion was changed by me. The product paths the test reads were not edited.
- **ASK (ALREADY-FIXED / FALSE-POSITIVE): the code (file:line) that shows it.** The repair is
  `tests/src/core/AutomationRenderAllocationTest.cpp:356-360`, its record is
  `docs/automation-render-allocation-train-repair.md:9`, and it is in the base (see the ancestry command above). The
  test passes on the unchanged branch (`test-1.log`, `test-5-green.log`, EXIT=0).

## Other findings

- The train repair hunk `6e6db606b3` is no longer load-bearing on `050/m0-train-57` (three passes with it reverted).
  I left it in place: it is correct, and it protects the slot if the phase ever comes back. Not a defect, no change.
- `theBookkeepingCostsMicrosecondsPerEdit` builds 20,005 clips and accounts for ~40 s of the ~46 s the binary takes.
  Not a defect, no change.
