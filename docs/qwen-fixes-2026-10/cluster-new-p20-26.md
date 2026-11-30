FIXED

# Cluster new-p20-26: audio quantization anchored its grid to the clip origin

`warp.quantize` rounded the CLIP-RELATIVE tick to the grid, so the grid it snapped to was the clip's
own — offset by the clip's origin — and a clip that did not sit exactly on a bar kept every transient
the same distance off the song's beats. It now rounds the absolute timeline tick and subtracts the
origin to form the marker offset, which is the rule the app's own warp snap already used.

## Evidence

- The bug: `src/core/ControlCommandsWarpQuantize.cpp:85-86` (before the fix)
  `const tick_t now = clip.timelinePosAt(frame).getTicks() - origin;` then
  `const tick_t target = lround(now / grid) * grid;`. `origin` is
  `startPosition() + startTimeOffset()` (`:59`), so `target` was a multiple of `grid` measured from the
  CLIP's origin, not from tick 0 of the song.
- The contract, in the engine's own words: `include/WarpMarkers.h:42-43, 51-52` — `offsetTicks` is measured
  from the clip's own origin, and "the model's mapping functions still speak absolute timeline
  positions: the clip adds its own origin back". `SampleClip::timelinePosAt()`
  (`src/core/SampleClip.cpp:988`) is that mapping: it returns `originTicks + …`, an absolute position.
  So a marker's audio sounds at `origin + offsetTicks`, and the tick that has to land on a grid step is
  the absolute one.
- The intended contract, stated: `docs/WARP.md:505-507` — what a warp marker lacked when #597 landed
  was that "nothing snaps it to the project grid". The snap is the PROJECT grid.
- The sibling that already got it right: `src/gui/clips/SampleClipWarpEdit.cpp:101-109`
  (`snapWarpOffset`) rounds `(wanted + originTicks) / gridTicks` and subtracts `originTicks`; its caller
  `src/gui/clips/SampleClipView.cpp:866-868` passes exactly `startPosition() + startTimeOffset()`.
  Dragging a marker in the GUI snapped to the song grid; `warp.quantize` snapped to the clip's. The fix
  makes the command use the GUI's rule, so both now agree.
- The fix: `src/core/ControlCommandsWarpQuantize.cpp:87-89` — `at = timelinePosAt(frame)`,
  `now = at - origin`,
  `target = lround(at / grid) * grid - origin`. The strength blend (`:90`) is unchanged and its
  distance `target - now` is the same `48`-multiple move measured on the timeline.
- The test: `tests/src/core/WarpQuantizeTest.cpp:132-163`, new slot
  `theGridIsTheSongsNotTheClipsOrigin`. The clip is created at tick 0 and moved to tick 10
  (`:135`), the same four bursts sound at 20/68/116/164, and the test asserts that every marker's
  timeline tick `origin + offsetTicks` is a multiple of 48 (`:148`) and is exactly 48·i (`:150`).
  It also asserts that one `control.undo` takes the whole set back (`:153-154`) and that strength 0
  still moves nothing (`:155-162`).
- Every caller and sibling checked: `quantisedMarkers()` has exactly one caller, `quantizeAudio()`
  (`src/core/ControlCommandsWarpQuantize.cpp:113`). The rest of the `warp.*` group —
  `warp.add`, `warp.list`, `warp.move`, `warp.remove`, `warp.set`, `warp.stretch` — was read one by one:
  they take or report explicit source frames and ticks (`readMarker` / `offsetBounds` /
  `markerJson`, `include/ControlWarpSupport.h`) and none of them derives a position from a grid, so
  none is affected. The one grid in the group is the GUI's drag snap, and the fix matches it.
  No header, schema or command description changed, so `ControlCommandsSnapshot` does not move
  (it is in the 16-test family run below and passed).

## Commands and exit codes

Run from the worktree unless noted; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-26.r1/logs`.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build the test target (the binary did not exist yet) | `cmake --build build --target WarpQuantizeTest -j4` | `build-1.log` | 0 |
| First ctest, before the binary existed | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-1-baseline.log` | 8 — "Unable to find executable", not a test failure |
| **Baseline** | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-2-baseline.log` | **0** (1/1 Passed) |
| Build with the test added, no product change | `cmake --build build --target WarpQuantizeTest -j4` | `build-2-red.log` | 0 |
| **RED** | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-3-red.log` | **8** — `FAIL! : WarpQuantizeTest::theGridIsTheSongsNotTheClipsOrigin() 'onTimeline % 48 == 0' returned FALSE. (marker 0 sounds at tick 10, off the 48 tick grid)`; Totals 9 passed, 1 failed |
| Build with the fix | `cmake --build build --target WarpQuantizeTest zene -j4` | `build-3-green.log` | 0 |
| **GREEN** | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-4-green.log` | **0** (1/1 Passed) |
| Build the family | `cmake --build build -j4 --target ClipWarpPersistenceTest SampleClipWarpEditTest LoopImportWarpTest ControlWarpCommandsTest WarpQuantizeTest AudioEditingTest WarpMarkersTest LoopDropWarpTest SampleClipWarpModeMenuTest SampleClipWarpModesTest SampleClipWarpTest SampleClipWindowTest` | `build-4-family.log` | 0 |
| Family `ctest -R` run (16 tests) | `cd build/tests && ctest -R 'Warp\|SampleClipWindow\|AudioEditing\|ControlCommandsSnapshot' --output-on-failure` | `test-5-family.log` | **0** (16/16 Passed) |
| 4b: save the product diff | `git diff -- src/core/ControlCommandsWarpQuantize.cpp > logs/fix.patch` | `fix.patch` | 0 |
| 4b: revert the product change | `git apply -R logs/fix.patch` | — | 0 |
| 4b: rebuild reverted | `cmake --build build --target WarpQuantizeTest -j4` | `build-5-red-revert.log` | 0 |
| **4b: reverted must FAIL** | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-6-red-revert.log` | **8** — same `FAIL!` at the same assertion (marker 0 at tick 10); Totals 9 passed, 1 failed |
| 4b: reapply the fix | `git apply logs/fix.patch` | — | 0 |
| 4b: rebuild reapplied | `cmake --build build --target WarpQuantizeTest zene -j4` | `build-6-green-reapply.log` | 0 |
| **4b: reapplied must PASS** | `cd build/tests && ctest -R '^WarpQuantizeTest$' --output-on-failure` | `test-7-green-reapply.log` | **0** (1/1 Passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | **0**, `RESULT: PASS` (8 PASS, no FAIL) |

The gates table, verbatim from `gates-1.log`:

```
feature-check kads-new-p20-26 (base 3436a808b, 2 changed files; logs in .../build/feature-check)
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

## Test matrix

| Path | What it pins | Test |
| --- | --- | --- |
| Normal | a clip at tick 0: transients 10/58/106/154 land on 0/48/96/144 | `theTransientsLandOnTheGrid` (pre-existing, unchanged, passes) |
| Normal, clip off the grid | a clip at tick 10: transients sounding at 20/68/116/164 land on the song's 0/48/96/144; the offsets become −10/38/86/134 | `theGridIsTheSongsNotTheClipsOrigin` (new) |
| No move | strength 0 leaves every marker where it sounds, for both origins | new test `:155-162`, and the pre-existing strength-0 block |
| Failure | silence → `NotFound` "no transient found"; `strength` 2.0 → `InvalidArgs`; `grid` default 48 | `silenceIsRefused`, the pre-existing invalid-args assertion |
| Exhaustion | the `count >= WarpMarkers::MaxMarkers` guard (`:81`) is untouched; the fixture yields 4 markers, below the cap; no marker is added or dropped by the fix | the same suite (all four bursts still emitted) |
| Reconfiguration | the clip is moved (`movePosition(TimePos(10))`) after creation and quantised; one `control.undo` restores the empty set, then a strength-0 quantise re-authors it | new test `:135`, `:153-162` |
| Negative offsets | a marker before the clip origin keeps emitting all four transients | `negativeRelativeTicksAreStillEmitted` (pre-existing, passes) |
| Audio thread | `warp.quantize` is a control-command handler (control thread); the audio thread only reads the published map generation. No allocation, lock, wait, log or signal added | code read; no render path touched |
| Portability | integer arithmetic only, with the `std::lround` the file already used; no Qt API, no header, no new file | builds on the Linux GCC tree; no platform branch added |

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`test-6-red-revert.log` → EXIT **8** (`FAIL! : WarpQuantizeTest::theGridIsTheSongsNotTheClipsOrigin()
'onTimeline % 48 == 0' returned FALSE. (marker 0 sounds at tick 10, off the 48 tick grid)`), then
`test-7-green-reapply.log` → EXIT **0**. The revert and reapply are `git apply -R logs/fix.patch` and
`git apply logs/fix.patch`, both exit 0; the rebuilds between them exit 0. Same assertion, same log
line as the first RED run (`test-3-red.log`), so the test catches the defect itself and not a build
difference.

**2. The test is deterministic.** No clock, sleep, thread or wait. The audio is
`test::burstAudio` (`tests/src/core/AudioBurstSupport.h:47`), an LCG-seeded buffer of four bursts with
no randomness beyond the fixed seed; the detector (`detection::detectOnsetFrames`) is a pure function
of those samples; the clip origin is injected with `movePosition(TimePos(10))` and the grid with
`grid: 48`. The only tolerance in the test is the strength-0 window (≤10 ticks, `:161`) and it is
never the assertion that proves the fix. The proof assertion is exact: `origin + offsetTicks` is a
multiple of 48 and equals 48·i. The rounding buckets have 10 ticks of margin on either side of every
48-tick boundary (transients at 20/68/116/164), so the detector's frame-level estimate cannot flip a
bucket.

**3. The fix is at the cause and complete: every caller and sibling was checked and stays consistent.**
The cause is the one expression that chose the grid's origin; `quantisedMarkers()` has one caller
(`quantizeAudio`, `:113`). The GUI's own snap (`src/gui/clips/SampleClipWarpEdit.cpp:101-109`) already
rounded the absolute tick, so the command and the GUI now agree instead of disagreeing. The other
siblings in the group — `warp.add`, `warp.list`, `warp.move`, `warp.remove`, `warp.set`,
`warp.stretch` — take or report explicit source frames/ticks and read no grid; each was read and none
derives a position from the grid. Nothing outside `quantisedMarkers` changed: no header, no schema,
no description, no command.

**4. No collateral damage.** No serialisation, loader or file format changed, so old projects load and
render as before and saved data round-trips unchanged (the marker set is written as `offsetTicks`, as
it always was). A clip at tick 0 quantises to exactly the same markers as before — the pre-existing
`theTransientsLandOnTheGrid`, `negativeRelativeTicksAreStillEmitted`,
`aReversedClipKeepsEveryTransientInOrder` and `aTrimmedReversedClipQuantisesTheAudioItPlays` all pass
untouched, as do the 16 tests of the family run. Strength 0 and negative relative ticks are unchanged
because both are computed from `now`, which is still `at - origin`. No limit or check was added, so no
other caller can be hit by one: the `grid`/`strength` bounds and the `MaxMarkers` guard are the ones
that were already there.

**5. Verdict evidence (not ALREADY-FIXED, not FALSE-POSITIVE).** The defect was live on this branch:
the RED runs above fail on the branch's own code (`test-6-red-revert.log`, EXIT 8), and the pre-fix
expression is `src/core/ControlCommandsWarpQuantize.cpp:85-86` as quoted above. The contract it broke
is stated by the engine (`include/WarpMarkers.h:42-43, 51-52`), by the design note (`docs/WARP.md:505-507`)
and implemented by the GUI sibling (`src/gui/clips/SampleClipWarpEdit.cpp:101-109`).

**6. Sibling commands in the changed command file: `warp.add`, `warp.list`, `warp.move`,
`warp.quantize`, `warp.remove`, `warp.set`, `warp.stretch`.** Only `warp.quantize` was changed.
`warp.add`, `warp.move` and `warp.set` place markers at coordinates the caller names and never snap
them (`readMarker`, `include/ControlWarpSupport.h`), so a grid origin is not theirs to get wrong;
`warp.remove` and `warp.list` do not write positions; `warp.stretch` writes a mode and no marker. The
group's only other grid consumer is the GUI drag snap, which was already absolute and is quoted above.

**7. Undo.** One step, as before: the command still takes exactly one `clip->addJournalCheckPoint()`
(`:116`) before `applyMarkers` (`:117`) and records `warpInverse(before)` (`:120`); the fix changes a
computed tick, not the number of checkpoints. The new test drives that step and asserts the set comes
back empty (`:153-154`).

**8. Registration.** No product file was added and no inherited file was changed: the product file is
fork-NEW (`tests/fork-sources.txt:1956`), and the test is an existing file
(`tests/src/core/WarpQuantizeTest.cpp`, registered at `tests/CMakeLists.txt:1024`). No list file
needed an entry.

**9. Pre-submit check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
<worktree> new-p20-26` → EXIT **0**, log `submit-1.log`:

```
PRE-SUBMIT CHECK for new-p20-26
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p20-26.md
  PASS  tests added or changed - tests/src/core/WarpQuantizeTest.cpp
  PASS  gates (feature_check.py)
RESULT: PASS - submit
```

The six ASK items are items 1-6 above, in their order; item 6 answers the sibling list verbatim
(`warp.add`, `warp.list`, `warp.move`, `warp.quantize`, `warp.remove`, `warp.set`, `warp.stretch`).

## Other findings

- `groove.quantize` (`src/core/ControlCommandsGrooveEdit.cpp:328-373`) quantises
  `note->pos()`, and a note's `pos()` is clip-relative (`src/gui/editors/PianoRoll.cpp:5053`
  subtracts `startPosition() + startTimeOffset()`), so the MIDI grid has the same clip-origin anchor
  the audio command had. It is a different command and a different (piano-roll) grid; not changed here.
- `tests/src/gui/Warp/SampleClipWarpEditTest.cpp:285` asserts a dragged marker's offset `% grid == 0`
  with `originShiftTicks` 0, so it would not catch the anchor question on a clip that is not at tick 0.
  Not changed (no test weakening or re-anchoring).
