FIXED

# Cluster new-p9-560 — A marker near the tick limit got a span that ended before it started

Finding: `src/gui/ArrangerLandmarks.cpp` (Luna patrol, "BUG 4", historical lines 46 and 56):
`tick + ticksPerBar()` and the song-end multiplication overflow signed `tick_t`, so a marker near
`INT32_MAX` with no later marker could get an end before its start and a zoom to it did nothing.

## Verdict and evidence

**FIXED** — both sums are now computed in `std::int64_t` and the end is capped at the largest
representable tick.

Before the fix, at `HEAD 34b5e30a24`:

- `src/gui/ArrangerLandmarks.cpp:42-44` — `songEnd()` returned
  `static_cast<tick_t>(std::max<bar_t>(1, length())) * TimePos::ticksPerBar()`: an `int` product.
- `src/gui/ArrangerLandmarks.cpp:54` — `nextMarkerAfter()` returned
  `std::max(songEnd(), tick + TimePos::ticksPerBar())`: `tick + 192` in `tick_t`.

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`), so for a marker at `INT32_MAX - 5` with no
later marker the sum wrapped to a negative value and `std::max` then chose the song end, which is
smaller than the marker's start. Both callers refuse a span whose end is not past its start
(`src/gui/ArrangerNavigator.cpp:386`, `src/gui/ArrangerRulerLanes.cpp:502`), so the zoom was a
silent no-op.

Reachability:

- A marker keeps its tick, only negatives clamped, when a project is loaded
  (`src/core/ProjectMarkers.cpp:202`) and when it is added (`:124`), so a saved marker at
  `INT32_MAX - 5` is representable data, not a malformed file.
- The arranger's song can be long enough for its whole-song span to reach the limit: a clip one bar
  short of `INT32_MAX` makes `Song::length()` `INT32_MAX / 192` bars (the existing
  `theNavigatorRangeIncludesSongsNearTheTickLimit` asserts exactly that), and the navigator's
  `spanTicks()` clamps to `std::numeric_limits<tick_t>::max()` (`src/gui/ArrangerNavigator.cpp:366-372`).
  An Alt-click or double-click at the navigator's right end then names that marker: the pointer's
  reach is four pixels' worth of ticks (`LandmarkHit`, `src/gui/ArrangerNavigator.cpp:90`, used at `:237`).
- The driven case proves the consequence: with the fix reverted the navigator's Alt-click left the
  zoom untouched — `FAIL! 'm_editor->zoomingModel()->value() > before' returned FALSE (the navigator
  did not zoom to the marker at the tick limit)`, exit 8 (step 4b below). With the fix the same
  gesture zooms: bars 11184811-11184812 are on screen and the "Edge" marker is in the markers lane
  (screenshot `LOGS/marker-span-green.png`, sha256 in the proof manifest).

## Change

- `src/gui/ArrangerLandmarks.cpp:47-50` — new `representableTick(std::int64_t)`: the value capped at
  `std::numeric_limits<tick_t>::max()` (the same clamp `ArrangerNavigator::spanTicks()` already uses).
- `src/gui/ArrangerLandmarks.cpp:53-56` — `songEnd()` multiplies in `std::int64_t` and goes through
  the cap.
- `src/gui/ArrangerLandmarks.cpp:65` — `nextMarkerAfter()` adds one bar in `std::int64_t` and goes
  through the cap; the later-marker branch is unchanged.

Behaviour outside the overflowing range is identical: for every tick whose end fits, the widened sum
equals the old one, and for every length `Track::length()` can return (`last / TimePos::ticksPerBar()`,
`src/core/Track.cpp:1353`) the song-end product is at most `INT32_MAX`, so the cap never changes it.
The two callers and their `end <= start` guards are untouched.

Siblings checked:

- `markerAt`'s `std::abs(marker.tick - tick)` (`src/gui/ArrangerLandmarks.cpp:75`) is the other
  `tick_t` subtraction in this file. Both callers derive the pointer tick non-negatively
  (`ArrangerNavigator.cpp:212` clamps to 0; `ArrangerRulerLanes.cpp:495` returns before the lane's
  left edge), so for a non-negative marker tick the difference fits. A negative play position could
  still overflow it; that is the latent class `cluster-new-p16-282` already flagged and left out of
  its patch, and it is not this finding — recorded under Other findings, not changed.
- The other span in this area, `ArrangerNavigator::spanTicks()` (`:366-372`), already widens and
  clamps; the fix matches it rather than introducing a second convention.
- Consumers of `Landmark::end`: only the two guards above, which read it as a `tick_t` and cast to
  `int` for `arrangement.zoom`; the command's `start`/`end` are `tickProperty()` (0..`0x7fffffff`,
  `src/core/ControlVocabulary.cpp:117-120`), so a capped end is in range.

## Test matrix

| Path | Case | Where |
| --- | --- | --- |
| normal | a marker with a later marker still spans up to it; sections and the loop unchanged | existing `theLandmarksAreFoundAndNamed`, passes |
| failure | marker at `INT32_MAX - 5`, no later marker: end is `INT32_MAX`, not the song end | new test, span assert |
| failure (user) | Alt-click at the navigator's end zooms instead of doing nothing | new test, `QTest::mouseClick` |
| boundary | a pointer at `INT32_MAX` still resolves the marker and its end stays inside the range (no negative wrap) | new test, second span assert |
| exhaustion | a marker exactly at `INT32_MAX` has no tick left to span; `end == start` and the callers' guard refuses it instead of wrapping. Not added: on the navigator path that marker becomes the nearest one and would replace the zoom this case drives | reasoning, not a case |
| reconfiguration | the span is a pure function of the marker list and the song length; `init()` clears the project (and the markers) between cases, so no state is carried over | fixture `init()`, Parts1.h:41-49 |
| audio thread | none: the header declares the function UI-thread only and it does no allocation, lock or I/O | `include/ArrangerLandmarks.h:36-39`, no new calls |
| platforms | pure `int64`/`std::min`, no Qt API and nothing Qt-6-only; built with the tree's Qt 6 offscreen | build logs |

## Commands and exit codes

All run in `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-560`;
`LOGS=/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-560.r1/logs`. Exit codes are the ones in
the logs (each build/test command appended `EXIT=$?` from step green-2 on; the first two are the
shell's own line, quoted below as printed).

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target ArrangerTimelineTest -j4 > LOGS/build-red-1.log 2>&1` | 0 |
| RED run (before the fix) | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-red-1.log 2>&1` | 8 |
| GREEN build (zene + test) | `cmake --build build --target zene ArrangerTimelineTest -j4 > LOGS/build-green-1.log 2>&1` | 0 |
| GREEN run (first attempt) | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-green-1.log 2>&1` | 8 — the test's own click target had no width yet (toolbar added after layout); fixed in the test, not the product |
| GREEN build again | `cmake --build build --target ArrangerTimelineTest -j4 > LOGS/build-green-2.log 2>&1` | 0 |
| GREEN run | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-green-2.log 2>&1` | 0 |
| GREEN build + run with the screenshot | `cmake --build build --target zene ArrangerTimelineTest -j4 > LOGS/build-green-3.log 2>&1` then `cd build/tests && ZENE_PROOF_SCREENSHOT=LOGS/marker-span-green.png ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-green-3.log 2>&1` | 0 and 0 |
| 4b save the fix | `git diff -- src/gui/ArrangerLandmarks.cpp > LOGS/fix.patch` | 0 |
| 4b reverse it | `git apply -R LOGS/fix.patch` | 0 |
| 4b unfixed build | `cmake --build build --target zene ArrangerTimelineTest -j4 > LOGS/build-4b-unfixed-1.log 2>&1` | 0 |
| 4b unfixed run | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-4b-unfixed-1.log 2>&1` | 8 |
| 4b re-apply | `git apply LOGS/fix.patch` | 0 |
| 4b fixed build | `cmake --build build --target zene ArrangerTimelineTest -j4 > LOGS/build-4b-fixed-1.log 2>&1` | 0 |
| 4b fixed run | `cd build/tests && ctest -R '^ArrangerTimelineTest$' --output-on-failure > LOGS/test-4b-fixed-1.log 2>&1` | 0 |
| family build | `cmake --build build --target ArrangerZoomBoundTest ArrangerTakePunchTest ArrangerFileDropTest ArrangerKeysNavigatorTest ArrangerClipboardKeysTest ArrangerOverlaysVideoLaneTest ArrangerZoomNoGestures -j4 > LOGS/build-family-1.log 2>&1` | 2 — `ArrangerZoomNoGestures` is a script test with no make target; the seven binaries built |
| family run | `cd build/tests && ctest -R 'Arranger' --output-on-failure > LOGS/test-family-1.log 2>&1` | 0 (8/8 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > LOGS/gates-1.log 2>&1` | 0 |

RED (step 4) output: `FAIL! : aMarkerNearTheTickLimitKeepsARepresentableSpan() Compared values are
not the same / Actual (span.end): 2147483520 / Expected (MaxTick): 2147483647`. The unfixed 4b run
fails earlier at the driven gesture: `'m_editor->zoomingModel()->value() > before' returned FALSE.
(the navigator did not zoom to the marker at the tick limit)`. Both are the bug, seen from the
cause and from the user's side.

Gates table (`LOGS/gates-1.log`, exit 0): fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS, doc-figures PASS,
complexity PASS ("no new item in your files"), file-length PASS ("no new item in your files"),
RESULT: PASS.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted:
  `LOGS/test-4b-unfixed-1.log`, exit 8. Restored: `LOGS/test-4b-fixed-1.log`, exit 0. The first RED
  run (`LOGS/test-red-1.log`, exit 8) shows the span assertion failing too, with `span.end`
  2147483520 instead of 2147483647.
- **The test is deterministic.** No sleeps, no wall-clock, no threads. It injects the exact tick
  (`std::numeric_limits<tick_t>::max() - 5`) and a clip at `maxTick - Bar` that makes the song's
  length `maxTick / Bar` bars; the pointer's reach is derived from the widget's own width after a
  forced `repaint()`, and the gesture is a synchronous `QTest::mouseClick` on the navigator. The
  only event-loop drain is one `QCoreApplication::processEvents()` for layout, as in the
  neighbouring cases.
- **The fix is at the cause and complete.** Every caller and sibling is listed above; the two
  callers' guards and the `Landmark` contract are unchanged, the navigator's own span already used
  the same wide-and-clamp form, and the other `tick_t` subtraction in the file is an unrelated,
  non-negative-input-safe latent issue recorded under Other findings.
- **No collateral damage.** For every input that did not overflow, `representableTick` returns the
  same native value, so a marker's span, the sections and the loop are unchanged; the existing
  landmarks test and all eight `Arranger` tests pass. No saved data changed: the fix reads the same
  marker ticks and song length, writes nothing, and adds no command or limit. `controls`:
  `arrangement.zoom` keeps its schema (start/end up to `0x7fffffff`) and its `not_mutating` class;
  no control command was added, so the command snapshot is untouched.
- **ALREADY-FIXED / FALSE-POSITIVE ask.** Not applicable: the verdict is FIXED, and the pre-fix code
  is cited above (`src/gui/ArrangerLandmarks.cpp:42-44` and `:54` at `HEAD 34b5e30a24`) and shown
  failing in `LOGS/test-4b-unfixed-1.log` (exit 8).
- **Undo / realtime.** No journal record and no undo step: the function only computes a span, and
  the zoom it feeds is interface state (`ControlReversibilityTableCustomisation.cpp:144-146`). The
  body adds no allocation, lock, wait, I/O or signal, and it is not on the audio path.

## Other findings

- `src/gui/ArrangerLandmarks.cpp:75` — `std::abs(marker.tick - tick)` is still `tick_t`. With
  non-negative pointers and markers it cannot overflow; a negative play position (reachable through
  a saved negative loop begin, per `cluster-new-p16-282`) would. That cluster already flagged this
  line and deliberately left it; not fixed here to keep this patch on its finding.
- `src/gui/editors/SongEditor.cpp:675-678` — `updateScrollBar` multiplies the song length in bars by
  `ticksPerBar()` in `int`. It cannot overflow today because `Track::length()` truncates the last
  clip's end (`src/core/Track.cpp:1353`), so the product is at most `INT32_MAX`; a future length in
  bars past 11 184 810 would overflow it. Not changed.
- `include/TimeLineWidget.h:160-164` — `markerX` multiplies the absolute tick by the zoom as a
  `float` and casts to `int`, so a tick near the limit gives a pixel position far outside any
  widget. It does not affect this fix (the navigator maps ticks, not pixels, and the ruler lane's
  double-click cannot reach such ticks), but it is why the marker at the limit is drawn off-screen.
