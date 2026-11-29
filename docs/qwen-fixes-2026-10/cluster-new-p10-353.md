FIXED

# cluster new-p10-353 - auditioning a comped lane fades in again after a mid-clip seek

## Verdict and evidence

REAL. The finding names `SamplePlayHandle::snapshotClipEdits` / `snapshotComp` /
`applyComp`, and the code is still the shape it describes. Two different questions are asked
about "is this clip comped", and they disagreed:

- The render snapshot of the fades decided "comped" from the composite's SEGMENTS only:
  `src/core/SamplePlayHandle.cpp:262` (before this fix) -
  `const bool comped = owner != nullptr && !owner->takeLanes().segments().empty();`.
  When that is false and the clip is neutral and the automatic fade is off, the function
  returns at `src/core/SamplePlayHandle.cpp:271` BEFORE computing `m_envelopeStart`
  (`:312-326`), so the member keeps its default 0 (`include/SamplePlayHandle.h:191` - whose own
  comment, `:186-188`, states the contract the gate then breaks: "a pass that begins in the
  middle of a clip has to continue the ramp it interrupted rather than restart it").
- The comp gate's own snapshot asks a wider question: `snapshotComp` returns only when
  there are no segments AND no auditioned lane (`src/core/SamplePlayHandle.cpp:361`), and
  for an auditioned lane it creates ONE full-clip span
  (`src/core/SamplePlayHandle.cpp:370-378`), so `m_comped` is true.
- `applyComp` then measures every frame from `m_envelopeStart + m_frame`
  (`src/core/SamplePlayHandle.cpp:414`) and ramps `min(at - from, to - 1 - at)` over
  `CompRampFrames = 64` (`:426-427`). With `m_envelopeStart` stuck at 0 the ramp is applied at
  the START OF THE PASS, not at the run's edge (the clip's own start), so the first 64 frames
  of a pass that began halfway into the clip are faded in again.

The intended contract is written down four times, and all four include the audition:

| site | predicate |
| --- | --- |
| `src/tracks/SampleTrack.cpp:275` (the schedule that builds the handle) | `!takeModel.segments().empty() \|\| takeModel.auditionLane() >= 0` |
| `src/core/SamplePlayHandle.cpp:361` (`snapshotComp`) | same |
| `src/core/ClipPreFades.cpp:51` (`prefades::comped`) | same |
| `src/core/ClipAudioLoop.cpp:48` (`audioloop::comped`) | same |
| `src/tracks/InstrumentTrack.cpp:918` (note gate) | same |
| `src/core/SamplePlayHandle.cpp:262` (the fade snapshot, before the fix) | segments only |

Measured, on the real `SamplePlayHandle` inside `TakeLaneCompPlaybackTest`, a constant-0.5 take
auditioned on a lane with no comp segments, one period of 512 frames starting at the clip's
midpoint: frame 0 rendered `0.007812` (= 0.5 / 64, the gate ramp) instead of `0.5`
(`logs/test-10-red-final.log`). The identical pass at the clip's own start renders the same
`0.007812`, which is correct there - that is the ramp at the run's edge.

## The fix

`src/core/SamplePlayHandle.cpp:266-268`:

```cpp
const Track* owner = clip->getTrack();
const bool comped = owner != nullptr
	&& (!owner->takeLanes().segments().empty() || owner->takeLanes().auditionLane() >= 0);
```

Two lines of predicate, plus a comment that names the schedule's predicate and `snapshotComp`.
No other product change. It is at the cause because the offset it now reaches
(`m_envelopeStart`, `:312-326`) is the single value that tells the gate where the pass begins;
the segment predicate was the only thing keeping an auditioned, unedited clip on the early
return.

## Regression test

`tests/src/tracks/TakeLaneCompPlaybackTest.cpp`,
`auditionPassStartingMidClipDoesNotFadeIn()` (added, plus two includes).

It builds a take with `makeTake` (constant 0.5), `addLane()`, asserts `segments().size() == 0`,
and renders one 512-frame period of the SAME window `{sourceIn + length/2, sourceOut}` twice:
once with `setAuditionLane(-1)` (no comp at all - the reference) and once with
`setAuditionLane(0)`. Then it renders one period from the clip's own start in both states.

Asserted:

- `arrangement::autoFadeMs() == 0` - the premise. A non-zero automatic fade (ED-177) would take
  the other branch and mask the defect; the test says so instead of passing silently.
- every frame of the mid-clip auditioned pass equals the ungated reference bit for bit (after
  the fix the gate multiplies by exactly `1.0f`); the reference is checked to be audible
  (`> 0.49`) so a silent render cannot pass it;
- the clip-start pass still ramps (`auditionedStart[0] < 0.05`) and is at the reference level by
  frame 64 - the gate was not dropped, only moved back to the run's edge;
- the sibling path: with an explicit `selectSegment(0, length, 0)` and the audition cleared, the
  mid-clip pass is at unity as well. That path was already correct (its segments already made
  `comped` true) and the fix leaves it alone.

Test matrix:

- normal path: auditioned lane, pass from the clip's start - the 64-frame edge ramp is unchanged
  (asserted), and `auditioningALanePlaysItWholeAndSilencesTheOthers()` still passes.
- failure path: auditioned lane with no segments, pass starting mid-clip - RED `0.007812`,
  GREEN `0.500000`.
- sibling path: a comp with segments, pass starting mid-clip - unity before and after (asserted
  in the same test).
- non-comped path: `aTrackWithNoCompositeRendersUnchanged()` (family) still renders byte-for-byte
  the same; lanes present with nothing selected and nothing auditioned still take the early
  return (`comped` false), so no envelope work is added to that path.
- exhaustion: `MaxCompSpans` and the span table are untouched; `refusesSelectionsBeyondThe
  PlaybackSpanBudget()` / `refusesRebuildAndLaneRemovalBeyondThePlaybackSpanBudget()` pass.
- reconfiguration: `setAuditionLane()` before a handle exists (the audition is snapshotted at
  construction, like the window and the warp); the fix reads the same model field
  `snapshotComp` already read in the same constructor.
- audio thread: `new SamplePlayHandle(...)` runs inside `SampleTrack::play`, so the constructor
  is audio-thread code. The change adds one `int` member read from a model reference already
  held (`auditionLane()`, the same read `snapshotComp` does at `:370`); no allocation, no free,
  no lock, no wait, no log, no Qt call. `applyComp` itself is untouched and stays
  allocation-free. `PlayHandle` construction still allocates exactly what it did before.
- platforms: plain C++20 and Qt-agnostic arithmetic; nothing Qt-6-only, no platform branch.
  Built and tested on this Linux worktree (Qt 6.12.0, GCC 16.2.1).

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p10-353.r1/logs/`. Worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-353`, branch
`bugs/qwen-new-p10-353`, base `3436a808b`.

RED - the new test, product code unchanged (`build-8`/`test-9` were the same test with the fix
in; the committed text was then proven in the final cycle):

```
cmake --build build --target TakeLaneCompPlaybackTest -j4 > logs/build-1.log 2>&1
EXIT=0
cd build/tests && ctest -R TakeLaneCompPlaybackTest --output-on-failure > logs/test-1-red.log 2>&1
EXIT=8
```

`test-1-red.log`:

```
AUDITION_MIDCLIP_EVIDENCE mid: ungated[0]=0.500000 auditioned[0]=0.007812 auditioned[63]=0.500000 auditioned[64]=0.500000 start: ungated[0]=0.500000 auditioned[0]=0.007812 auditioned[64]=0.500000
FAIL!  : TakeLaneCompPlaybackTest::auditionPassStartingMidClipDoesNotFadeIn() 'auditionedMid[i][0] == ungatedMid[i][0] && auditionedMid[i][1] == ungatedMid[i][1]' returned FALSE. (the audition gate altered frame 0 of a pass that began mid-clip: 0.0078125 vs 0.5)
Totals: 20 passed, 1 failed, 0 skipped, 0 blacklisted, 528ms
```

GREEN:

```
cmake --build build --target TakeLaneCompPlaybackTest zene -j4 > logs/build-2.log 2>&1
EXIT=0
cd build/tests && ctest -R TakeLaneCompPlaybackTest --output-on-failure > logs/test-2-green.log 2>&1
EXIT=0
cd build/tests && ctest -V -R TakeLaneCompPlaybackTest > logs/test-3-green-verbose.log 2>&1
EXIT=0
```

`test-3-green-verbose.log`: `auditioned[0]=0.500000`, `PASS : ...auditionPassStartingMidClipDoesNotFadeIn()`,
`Totals: 21 passed, 0 failed`.

Step 4b - the committed test text, product change reversed and restored (`fix.patch` is
`git diff -- src/core/SamplePlayHandle.cpp`):

```
git diff -- src/core/SamplePlayHandle.cpp > logs/fix.patch                  GIT_DIFF_EXIT=0
git apply -R logs/fix.patch                                                 GIT_APPLY_R_EXIT=0
cmake --build build --target TakeLaneCompPlaybackTest -j4 > logs/build-9-red-final.log 2>&1
BUILD_EXIT=0
cd build/tests && ctest -V -R TakeLaneCompPlaybackTest > logs/test-10-red-final.log 2>&1
CTEST_EXIT=8
git apply logs/fix.patch                                                    GIT_APPLY_EXIT=0
cmake --build build --target TakeLaneCompPlaybackTest zene -j4 > logs/build-10-green-final.log 2>&1
BUILD_EXIT=0
cd build/tests && ctest -V -R TakeLaneCompPlaybackTest > logs/test-11-green-final.log 2>&1
CTEST_EXIT=0
```

(`logs/fix-cycle-final.log` holds the three git exit codes; the build logs carry their own
`BUILD_EXIT=` line.)

`test-10-red-final.log`: `AUDITION_MIDCLIP_EVIDENCE ... auditioned[0]=0.007812 ...`,
`FAIL! : ...auditionPassStartingMidClipDoesNotFadeIn()`, `Totals: 20 passed, 1 failed`,
`CTEST_EXIT=8`.
`test-11-green-final.log`: `auditioned[0]=0.500000`, `PASS : ...auditionPassStartingMidClipDoesNotFadeIn()`,
`Totals: 21 passed, 0 failed`, `CTEST_EXIT=0`.

Family (`ctest -R` family around the changed render path):

```
cmake --build build --target zene TakeLaneCompPlaybackTest TakeLaneCompTest TakeLaneTest
  TakeLanesPanelTest SampleClipWarpTest SampleClipWarpEditTest SampleClipWindowTest
  SampleClipTransientRepeatTest SampleClipTransientRepeatSafetyTest SampleClipSourceSwapTest
  SampleClipMuteCursorTest SampleClipStretchTest SampleClipRubberBandTest
  SampleClipWarpModesTest SampleClipWarpModeMenuTest W3EngineTest AudioEditingTest
  FrozenTakeHandoffTest FrozenTakeRoundTwoTest MidiCompLaneGuiTest -j4
  > logs/build-11-family-final.log 2>&1
BUILD_EXIT=0
cd build/tests && ctest -R '^(TakeLaneCompPlaybackTest|TakeLaneCompTest|TakeLaneTest|TakeLanesPanelTest|
  SampleClipWarpTest|SampleClipWarpEditTest|SampleClipWindowTest|SampleClipTransientRepeatTest|
  SampleClipTransientRepeatSafetyTest|SampleClipSourceSwapTest|SampleClipMuteCursorTest|
  SampleClipStretchTest|SampleClipRubberBandTest|SampleClipWarpModesTest|SampleClipWarpModeMenuTest|
  W3EngineTest|AudioEditingTest|FrozenTakeHandoffTest|FrozenTakeRoundTwoTest|MidiCompLaneGuiTest)$'
  --output-on-failure > logs/test-12-family-final.log 2>&1
CTEST_EXIT=0
```

`test-12-family-final.log`: `100% tests passed out of 20`.

Gates:

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1
EXIT=0
```

`gates-2.log`:

```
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

Registration: `src/core/SamplePlayHandle.cpp` is an inherited file and gained a
cluster-specific reason in `tests/upstream-modifications.txt` (last line). The test file lives
in an existing, already-registered test source; no new product file was added, so
`tests/fork-sources.txt` is unchanged.

## Self-check

Answers to every ASK item printed by
`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p10-353`
(`logs/submit-0-preview.log`, and the final run):

- **The regression test FAILS with your product change reverted and PASSES with it (exit
  codes).** Reverted with `git apply -R logs/fix.patch` (`GIT_APPLY_R_EXIT=0`), rebuilt
  (`logs/build-9-red-final.log`, `BUILD_EXIT=0`), `ctest -V -R TakeLaneCompPlaybackTest`
  -> `CTEST_EXIT=8` with
  `auditioned[0]=0.007812` and `FAIL! : ...auditionPassStartingMidClipDoesNotFadeIn()`
  (`logs/test-10-red-final.log`). Restored with `git apply logs/fix.patch`
  (`GIT_APPLY_EXIT=0`), rebuilt (`logs/build-10-green-final.log`, `BUILD_EXIT=0`), same ctest
  -> `CTEST_EXIT=0` with `auditioned[0]=0.500000` and `Totals: 21 passed, 0 failed`
  (`logs/test-11-green-final.log`).
- **The test is deterministic: no wall-clock timing, sleeps or races.** It is one thread and one
  period per handle. The injected values are: the take's constant level (0.5 from `makeTake`),
  the fixed window `{sourceIn + length/2, sourceOut}`, and the model states
  `auditionLane = -1 / 0` plus one `selectSegment(0, length, 0)`. Nothing waits: the handles are
  constructed directly (`SamplePlayHandle handle(clip, window)`), `handle.play()` is called once,
  and the assertion is on the rendered samples. No timer, no `QTest::qWait`, no thread, no
  wall-clock input. The one environment input is documented and asserted rather than assumed:
  `arrangement::autoFadeMs() == 0` (its default; a non-zero value would take the other branch and
  the test says so instead of passing).
- **The fix is at the cause and complete: every caller and sibling was checked.** The only
  caller of `snapshotClipEdits` is the clip-window constructor
  (`src/core/SamplePlayHandle.cpp:225`). The four sibling "is the comp engaged" predicates were
  read this session and all four already include the audition:
  `src/tracks/SampleTrack.cpp:275`, `src/core/SamplePlayHandle.cpp:361`,
  `src/core/ClipPreFades.cpp:51`, `src/core/ClipAudioLoop.cpp:48`,
  `src/tracks/InstrumentTrack.cpp:918`. After the fix all five sites agree, so the handle the
  schedule builds is gated by the same definition the schedule used to build it. The wider type
  the value flows into is `m_envelopeStart` (a `f_cnt_t`); the other members the early return
  used to skip (`m_clipFrames`, `m_outputFramesPerTick`, the fade lengths) are inert for a
  neutral clip whose automatic fade is off: `needsClipEdits()` stays false, so
  `applyClipEdits()` is not entered, and `m_preFaded` cannot be set for a comped clip
  (`prefades::engaged` requires `!comped`).
- **No collateral damage.** No serialization, project-loading, command or undo code was touched
  (`git diff --stat`: `src/core/SamplePlayHandle.cpp`, the test, the registration ledger). A clip
  with no composite and no audition still takes the early return (bit-identical render, held by
  `aTrackWithNoCompositeRendersUnchanged`), and a segmented comp still takes the offset it always
  took (asserted in the new test). No limit or check was added, so nothing can start rejecting
  callers: `MaxCompSpans` is untouched and the budget tests pass. Undo: no command, no journal
  entry, no `ControlRegistry` change (the `ControlCommandsSnapshot` canary is not moved).
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not applicable
  - the verdict is FIXED, and the evidence that it was REAL is the RED log above plus
  `src/core/SamplePlayHandle.cpp:262` (before the fix) against
  `src/tracks/SampleTrack.cpp:275` / `src/core/SamplePlayHandle.cpp:361`.

## Other findings

Not fixed here, out of scope for one bug:

1. Five copies of the "comp is engaged" predicate (`SampleTrack.cpp:275`,
   `SamplePlayHandle.cpp:361`, `ClipPreFades.cpp:51`, `ClipAudioLoop.cpp:48`,
   `InstrumentTrack.cpp:918`, plus the one this fix corrected). They drifted once already; a
   single shared helper would remove the class of defect.
2. `tests/upstream-modifications.txt` lists the fork-authored
   `tests/src/tracks/TakeLaneCompPlaybackTest.cpp` in the upstream-divergence ledger. That ledger
   is for files upstream has; a fork-new test in it is a false statement, though the
   `fork-sources` gate stays green because the file is also in `tests/all-sources.txt`.
3. `snapshotComp`'s audition span is `(endPosition - startPosition) * framesPerTick` with no clamp
   to the clip window, unlike the segmented path. For a clip shorter than its declared length the
   span reaches past the audio; `applyComp` only scales already-rendered frames, so nothing leaves
   the source buffer, but the gate's edge can then sit beyond the render.
