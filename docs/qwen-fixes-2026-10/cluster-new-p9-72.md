FIXED

# Cluster new-p9-72: composite state reporting formed a segment's slipped tick in `int`

## Verdict, in two halves

The finding has two claims. One is real and is fixed here; the other is not a defect,
and the evidence for that is below.

1. **REAL (fixed): `resolvedState()` added `beginTick + sourceOffset` in `int`.**
   `src/core/ControlCompSupport.cpp:200-201` (before the fix) read
   `take->sourceFrameAt(TimePos(seg.beginTick + seg.sourceOffset))`. Both fields are
   `int` (`include/TakeLane.h:140-145`) and a loaded slip is any non-negative `int`
   (`readNonNegativeInt`, `src/core/TakeLanePersistence.cpp:82-96`), so a segment may
   carry `INT_MAX`. The model's own paths do that addition in `std::int64_t` and refuse
   a result outside `tick_t` (`addSlipToTick()`, `src/core/TakeLane.cpp:139-146`), and
   `takeAt()`/`resolveSource()` use it (`src/core/TakeLane.cpp:539-550`, `:553-570`), which is why
   an in-range composite never reached the reporter's raw addition. It is reachable
   through a **loaded, overlapping composite**: `loadSettings()` keeps overlapping
   segments apart (`src/core/TakeLane.cpp:421-431`, only contiguous same-lane same-slip
   neighbours merge), and the lookup's own header says so
   (`src/core/TakeLaneLookup.cpp:4-7`). For an overlapping segment, `takeAt()` resolves
   that tick to the FIRST covering segment - a different segment, with a small slip it
   validates - and the reporter then added the ITERATED segment's `INT_MAX` slip to its
   begin tick: signed overflow (UB), and on this build the wrapped negative tick made
   `SampleClip::sourceFrameAt()` return `sourceIn` instead of the frame that plays.

2. **FALSE-POSITIVE: the segment `length` subtraction at `src/core/ControlCompSupport.cpp:170`
   (`seg.endTick - seg.beginTick`) cannot overflow.** Every composite tick is
   non-negative and strictly ordered, so the difference is in `[1, INT_MAX]`:
   - a load drops any segment whose begin/end/slip is negative or unparsable
     (`readNonNegativeInt`, `src/core/TakeLanePersistence.cpp:82-96`) and any whose
     `endTick <= beginTick` (`src/core/TakeLanePersistence.cpp:187-193`);
   - the one authoring write, `selectSegment()`, requires `beginTick >= 0`,
     `endTick > beginTick` and `sourceOffset >= 0` (`TakeLaneModel::canSelect()`,
     `src/core/TakeLane.cpp:378`) and every caller goes through it (the `comp.*`
     handlers after `checkRange()`/`canSelect()`, and `rebuild()`/`fillGaps()`/
     `subtractRange()`, which only derive from existing ticks or a validated span:
     `src/core/TakeLane.cpp:352-419`, `:434-516`).
   The command schema also bounds the tick at `MaxSongLength` = 1,919,808
   (`include/Song.h:81`). Widening that one subtraction would be a change with no
   reachable defect behind it, so it was left as it is.

## The fix

`src/core/ControlCompSupport.cpp:176-209` (`resolvedState()`): the reported frame now
comes from the model's own checked resolution, `TakeLaneModel::resolveSource()`
(`src/core/TakeLane.cpp:539-550`), instead of a local `beginTick + sourceOffset`.
`takeAt()` still answers "which take clip" and `resolveSource()` answers "which source
frame", with the same lookup underneath, so the report and the engine cannot disagree;
a segment whose take and frame the model will not both produce is reported
`unresolved` (null `clip`/`frame`), never guessed at, as the header documents
(`include/ControlCompSupport.h:83-88`). For every composite that could already be
reported (no overflow), the output is byte-identical: `resolve(beginTick)` names the
iterated segment itself, so the slip, the clipped take and the frame are the same
values. Nothing on the audio thread changed: `resolvedState()` runs in the `comp.*`
command handlers, and `resolveSource()` writes only its two out-parameters.

No control commands, headers or command schemas were added or changed.

## Regression test

`tests/src/core/TakeLaneCompTest.cpp:486-548`,
`TakeLaneCompTest::theStateReportDoesNotOverflowALoadedSlipsTick` (the composite half's
existing test file, which already drives `control::resolvedState`-adjacent helpers and
builds real `SampleTrack`/`SampleClip` takes over real WAVs).

It loads a composite the authoring path cannot paint - lane 0 `[0, length)` slip 0, and
an overlapping lane 1 segment `[length/2, length/2+10)` with `slip = INT_MAX` - then
asserts that both entries are `bound`, name clip 0, and that the overlapping segment's
`frame` equals the frame playback reads there
(`model.resolveSource(track->getClips(), begin, ...)` == `clips[0]->sourceFrameAt(TimePos(begin))`).
Without the fix the entry reports `0` (the wrapped negative tick), with it `44100`.

Deterministic: fixed tick values from the clip's own length, a hand-built `takelanes`
DOM element, no timers, sleeps, threads or wall-clock reads. The expected value is
derived from the same clip's `sourceFrameAt()`, not a hardcoded frame.

Test matrix:
- normal path - in-range slip, gapless composite: existing
  `aSlippedTickResolvesToTheSlippedFrame` and `resolutionFollowsTheSelection` (same
  file), `RecordToolsTest::splittingPassesCompsOnlyWhatTheLastPassCovers`
  (`tests/src/core/RecordToolsTestParts1.h:197-200`) assert the same report is `bound`.
- failure path - loaded overlapping composite with an out-of-range slip: the new test.
- exhaustion - unchanged and not involved: the per-lane span budget
  (`MaxCompositeSpansPerLane`) is neither touched nor reported.
- reconfiguration - the authoring refusal is untouched and still covered:
  `TakeLaneTest::canSelectRejectsSlipsOutsideTheTickRange`,
  `TakeLaneCompTest::anInvalidSelectionIsRefusedAndWritesNothing`.
- audio thread - no render-path code changed; `resolveSource()`/`takeAt()` allocate
  nothing, take no lock and log nothing.
- platforms - only `QJsonArray`, `QDomDocument` and `std::numeric_limits` are used (Qt5
  and Qt6, no Qt6-only API).

## Commands run this session (worktree, `logs` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-72.r1/logs`)

RED (test only, product code untouched):
- `cmake --build build --target TakeLaneCompTest -j4 > logs/build-1.log 2>&1` - EXIT=0
- `cd build/tests && ctest -R TakeLaneCompTest --output-on-failure > logs/test-red-1.log 2>&1` - EXIT=8
  `FAIL! : theStateReportDoesNotOverflowALoadedSlipsTick` - Actual `0`, Expected `44100`,
  `Totals: 19 passed, 1 failed`.

GREEN:
- `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-2.log 2>&1` - EXIT=0
- `cd build/tests && ctest -R TakeLaneCompTest --output-on-failure > logs/test-green-1.log 2>&1` - EXIT=0
- `cmake --build build --target TakeLaneTest TakeLaneCompPlaybackTest TakeLanesPanelTest RecordToolsTest -j4 > logs/build-3.log 2>&1` - EXIT=0
- `cd build/tests && ctest -R TakeLane --output-on-failure > logs/test-family-1.log 2>&1` - EXIT=0
  (`TakeLaneCompTest`, `TakeLaneTest`, `TakeLanesPanelTest`, `TakeLaneCompPlaybackTest`: 4/4 passed)
- `cmake --build build --target RecordingPassTest ClipConsolidateTest -j4 > logs/build-4.log 2>&1` - EXIT=0
- `cd build/tests && ctest -R "RecordToolsTest|RecordingPassTest|ClipConsolidateTest" --output-on-failure > logs/test-family-2.log 2>&1` - EXIT=0
  (3/3 passed; `RecordToolsTest` is the other tester of `control::resolvedState`)

4b (prove the test catches the bug):
- `git diff -- src/core/ControlCompSupport.cpp > logs/fix.patch` - EXIT=0
- `git apply -R logs/fix.patch` - EXIT=0
- `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-5-reverted.log 2>&1` - BUILD_EXIT=0
- `cd build/tests && ctest -R TakeLaneCompTest --output-on-failure > logs/test-red-2-reverted.log 2>&1` - TEST_EXIT=8
  (`FAIL! : theStateReportDoesNotOverflowALoadedSlipsTick`, Actual `0`, Expected `44100`)
- `git apply logs/fix.patch` - EXIT=0
- `cmake --build build --target zene TakeLaneCompTest -j4 > logs/build-6-reapplied.log 2>&1` - BUILD_EXIT=0
- `cd build/tests && ctest -R TakeLaneCompTest --output-on-failure > logs/test-green-2-reapplied.log 2>&1` - TEST_EXIT=0

Gates:
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` - EXIT=0
  `fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length` all PASS, `RESULT: PASS`.

## Self-check

- **The regression test fails with the product change reverted and passes with it.**
  4b above, end to end: reverted `ctest -R TakeLaneCompTest` gave EXIT=8 with
  `Actual 0` vs `Expected 44100` (`logs/test-red-2-reverted.log`), reapplied gave EXIT=0
  (`logs/test-green-2-reapplied.log`). The first RED run before the fix
  (`logs/test-red-1.log`, EXIT=8) shows the same single failure with the other 19 tests
  passing.
- **The test is deterministic.** It injects every value: a hand-built `takelanes` DOM
  element (ticks 0, `length`, `length/2`, `length/2+10`, `slip` = `INT_MAX`), a real WAV
  fixture written into the test's own `QTemporaryDir`, and the expected frame computed
  from the same clip's `sourceFrameAt()`. No sleeps, timers, threads or wall-clock
  reads; no dependence on event-loop ordering.
- **The fix is at the cause and complete.** The unguarded addition is gone from the
  reporter; the value comes from the model's single checked path. Sibling sites checked:
  `takeAt()` and `resolveSource()` already add the slip in `std::int64_t` with a range
  check (`src/core/TakeLane.cpp:139-146`, `:539-550`, `:553-570`), `resolve()` does no arithmetic
  (`:528-536`), `segmentState()`'s `length` cannot overflow (see verdict 2), and
  `ControlCommandsCompGroup.cpp:164`'s `beginTick + 1` / `endTick - 1` are bounded by
  the same non-negative ordered ticks. `git diff` touches one product file.
  The earlier cluster-1762 report's claim that "every site that adds a slip to a tick
  goes through `addSlipToTick`" was incomplete - this reporter was the fourth site; it
  now holds (see Other findings).
- **No collateral damage.** No load/save code, schema, limit or refusal was changed; a
  segment still loads exactly as before, including one with an out-of-range slip
  (`canSelect()` still refuses to author one, a load still stores it). For every
  composite that could be reported before the fix the JSON is unchanged
  (`resolve(beginTick)` names the iterated segment itself), which the passing
  `TakeLane`, `RecordToolsTest`, `RecordingPassTest` and `ClipConsolidateTest` runs
  cover. Nothing was added on the audio thread.
- **ALREADY-FIXED / FALSE-POSITIVE item.** The verdict is FIXED, so the item does not
  apply; the false-positive half of the finding is nevertheless evidenced above
  (`src/core/ControlCompSupport.cpp:170` with `src/core/TakeLane.cpp:378` and
  `src/core/TakeLanePersistence.cpp:82-96,187-193`).

## Other findings (not fixed here)

- `src/core/CompSlip.cpp:147-155` (the narrowing on `:153`): `openReaders()` narrows
  `sourceIn + TimePos(slip).frames(...)` with `static_cast<int>`. For a loaded
  out-of-range slip the sum exceeds `int` and the reader would start from a truncated
  frame. Out of this unit's scope (render path, different defect) - worth its own
  cluster.
- `docs/qwen-fixes-2026-10/cluster-1762.md` states that every slip-plus-tick addition
  goes through `addSlipToTick()`; that was not true of this reporter. The claim is now
  true; the historical report was left as written.
