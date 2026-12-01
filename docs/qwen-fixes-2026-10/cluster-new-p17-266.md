FALSE-POSITIVE

# cluster new-p17-266 — SlicerT's declared slice count may include an empty end slice

Finding says: `src/core/ControlCommandsAudioSlice.cpp:187` writes the `slicert` state that
`clip.slice_to_instrument` creates — `points` holds the start, every cut and the clip window's end,
and `totalSlices` is set to the number of boundary points — so "if SlicerT interprets this field as
a slice count", it declares one slice more than the intervals between those boundaries.

**Verdict: FALSE-POSITIVE.** `totalSlices` is not a slice count: it is the length of the slice-point
(boundary) vector, which is exactly what SlicerT reads and writes. The slice count is one less and is
computed, not stored. The premise ("if SlicerT interprets this field as a slice count") is false, so
there is no empty end slice: the last point is the end of the last slice, not a slice of its own.

All product line numbers are at the base `e7d694fc07` (`050/m0-train-59`) and unchanged at the branch
head: this branch adds only this report.

## Evidence

1. Writer — `src/core/ControlCommandsAudioSlice.cpp:187-191`: one cut gives three points
   (`0`, cut/size, window end/size), `totalSlices` = 3, and `slice_0..slice_2` are written one per
   point. Nothing is written for an interval.
2. Reader — `plugins/SlicerT/SlicerT.cpp:744-752`: `loadSettings` uses `totalSlices` as the number of
   `slice_<i>` attributes (`for (int i = 0; i < totalSlices; i++) m_slicePoints.push_back(slice_i)`).
   Writer and reader agree attribute for attribute. The "fix" the finding proposes
   (`totalSlices = points.size() - 1`) would make `loadSettings` drop the last point — the clip
   window's end — and shorten the final slice.
3. SlicerT's own save uses the same convention — `plugins/SlicerT/SlicerT.cpp:697-701`:
   `totalSlices` = `m_slicePoints.size()` plus one `slice_<i>` per point; `findSlices()` normalises
   the points to 0..1 and pins `points[0] = 0`, `points.back() = 1` (`:601-607`).
4. The slice count is one less and is computed — `plugins/SlicerT/SlicerT.cpp:433-436`:
   `sliceCount()` returns `m_slicePoints.size() - 1` (0 below two points); playback maps note
   `i + 1` to the interval `slicePoints[i] .. slicePoints[i + 1]` (`:229-234`). Three points are two
   slices — which is what the code already does, and what the finding describes as the correct count.
5. The command's own count is the interval count, reported separately —
   `src/core/ControlCommandsAudioSlice.cpp:273`: `"slices" = frames.size() + 1`. The writer builds
   `points` as `1 + frames.size() + 1`, so this is exactly `points.size() - 1` = `sliceCount()`: the
   command already reports the slice count under its own name and keeps `totalSlices` for the
   boundaries. Pinned by `tests/src/core/AudioEditingTest.cpp:341` —
   `QCOMPARE(sliced.result.value("slices").toInt(), transients + 2)` with three transients, so
   `slices` is 5 against a state of 6 boundaries (3 bursts + lead-in = 4 frames, `points` = 6). The
   case runs once per path into the command (`:313-315`: implicit and explicit `at: "transients"`),
   and the same test asserts `bounds[1]` is the clip's in-point (`:331-333`).
6. Existing tests pin the contract, so the proposed change would turn them red:
   - `tests/src/plugins/SlicerTWaveformTest.cpp:47-51` sets `totalSlices` 3 with `slice_0..slice_2`
     and `:186` asserts `sliceCount() == 2` — three points, two slices. PASS this session.
   - `tests/src/gui/SlicerTSliceControlsTest.cpp:103-107` builds `totalSlices = SliceCount + 1` for
     `SliceCount` slices; `:241` asserts the slice selector's maximum is `SliceCount - 1`. PASS this
     session.
   - `tests/src/core/AudioEditingTest.cpp:409-418` asserts that the LAST point
     (`slice_(totalSlices - 1)`) is the trimmed source end — the end of the final slice, not an extra
     empty slice. PASS this session, and it fails if `totalSlices` becomes `points.size() - 1`.
7. No other reader exists. `totalSlices` appears only in `plugins/SlicerT/SlicerT.cpp` (save at
   `:697`, load at `:744`) and in tests, next to this one writer. The other path into the slice list —
   `src/core/ControlCommandsSlicerSlices.cpp:83-140` (`plugin.slice_get` / `plugin.slice_set`) —
   goes through `sliceCount()` / `slicePoint(i)` and reports slice `i` as
   `slicePoint(i)..slicePoint(i + 1)`, i.e. it also treats the map as `count + 1` points.

## Commands run (exit codes copied from the logs; log folder `~/.config/kads/zene/state/runs/new-p17-266.r1/logs`)

| # | command | EXIT | log |
|---|---------|------|-----|
| 1 | `cmake --build build --target slicert -j4 > logs/build-2-slicert.log 2>&1; echo EXIT=$?` | 0 | `build-2-slicert.log` — this lane's tree had no plug-in `.so`, so the existing slicing tests skipped; building `slicert` makes them run (build only, nothing tracked) |
| 2 | from `build/tests`: `ctest -R 'AudioEditingTest\|SlicerT' --output-on-failure > logs/test-3-slicer-family.log 2>&1; echo EXIT=$?` | 8 | `test-3-slicer-family.log` — 5 of 7 "Not Run" because those binaries were not built yet; `AudioEditingTest` and `SlicerTWaveformTest` passed |
| 3 | from `build/tests`: `ctest -R '^AudioEditingTest$' --output-on-failure > logs/test-4-AudioEditingTest.log 2>&1; echo EXIT=$?` | 0 | `test-4-AudioEditingTest.log` |
| 4 | from `build/tests`: `ctest -R '^AudioEditingTest$' -V > logs/test-5-AudioEditingTest-verbose.log 2>&1; echo EXIT=$?` | 0 | `test-5-AudioEditingTest-verbose.log` — 15 passed, 0 failed, 0 skipped; `slicingToASamplerTrack`, `slicingTransientsKeepsTheLeadIn`, `slicingLeadInStartsAtTheTrimmedInPoint`, `slicingStopsAtTheTrimmedSourceEnd` all PASS |
| 5 | from `build/tests`: `ctest -R '^SlicerTWaveformTest$' -V > logs/test-6-SlicerTWaveformTest-verbose.log 2>&1; echo EXIT=$?` | 0 | `test-6-SlicerTWaveformTest-verbose.log` — 9 passed, 0 skipped (incl. `deletingASlicePointKeepsTheControlsWithTheirSlices`, which asserts `sliceCount() == 2` from three points) |
| 6 | `cmake --build build --target SlicerTPlayheadTest SlicerTSliceControlsTest SlicerTSampleSwapGuiTest SlicerTSliceDetectionTest SlicerTZoomTest -j4 > logs/build-3-slicert-test-targets.log 2>&1; echo EXIT=$?` | 0 | `build-3-slicert-test-targets.log` |
| 7 | from `build/tests`: `ctest -R '^(AudioEditingTest\|SlicerTPlayheadTest\|SlicerTSliceControlsTest\|SlicerTSampleSwapGuiTest\|SlicerTSliceDetectionTest\|SlicerTZoomTest\|SlicerTWaveformTest)$' --output-on-failure > logs/test-7-slicer-family-green.log 2>&1; echo EXIT=$?` | 0 | `test-7-slicer-family-green.log` — 7/7 passed |
| 8 | from `build/tests`: `ctest -R '^SlicerTSliceControlsTest$' -V > logs/test-8-SlicerTSliceControlsTest-verbose.log 2>&1; echo EXIT=$?` | 0 | `test-8-SlicerTSliceControlsTest-verbose.log` — 7 passed, 0 skipped |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1; echo EXIT=$?` | 0 | `gates-1.log` — `RESULT: PASS` |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-266 > logs/submit-1.log 2>&1; echo EXIT=$?` | 0 | `submit-1.log` — `RESULT: PASS - submit`, no FAIL row |
| 11 | `cmake --build build --target zene slicert AudioEditingTest SlicerTWaveformTest SlicerTSliceControlsTest -j4 > logs/build-4-verify.log 2>&1; echo EXIT=$?` | 0 | `build-4-verify.log` — re-verified on a fresh build in the closing session; `Built target zene`, `Built target slicert` |
| 12 | from `build/tests`: `ctest -R '^(AudioEditingTest\|SlicerTPlayheadTest\|SlicerTSliceControlsTest\|SlicerTSampleSwapGuiTest\|SlicerTSliceDetectionTest\|SlicerTWaveformTest\|SlicerTZoomTest)$' --output-on-failure > logs/test-9-slicer-family-verify.log 2>&1; echo EXIT=$?` | 0 | `test-9-slicer-family-verify.log` — `100% tests passed out of 7` |
| 13 | from `build/tests`: `ctest -R '^AudioEditingTest$' -V > logs/test-10-AudioEditingTest-verify.log 2>&1; echo EXIT=$?` | 0 | `test-10-AudioEditingTest-verify.log` |
| 14 | from `build/tests`: `ctest -R '^(SlicerTWaveformTest\|SlicerTSliceControlsTest)$' -V > logs/test-11-slicert-contract-verify.log 2>&1; echo EXIT=$?` | 0 | `test-11-slicert-contract-verify.log` — `100% tests passed out of 2` |
| 15 | from `build/tests`: `./AudioEditingTest slicingStopsAtTheTrimmedSourceEnd > logs/test-12-trimmed-end-verify.log 2>&1; echo EXIT=$?` | 0 | `test-12-trimmed-end-verify.log` — `PASS`, `Totals: 3 passed, 0 failed, 0 skipped`; the plugin scan line reports `1 plugin(s)`, so the slicing case ran rather than skipping |
| 16 | from `build/tests`: `./SlicerTWaveformTest deletingASlicePointKeepsTheControlsWithTheirSlices > logs/test-13-slicert-threepoints-verify.log 2>&1; echo EXIT=$?` | 0 | `test-13-slicert-threepoints-verify.log` — `PASS`, `Totals: 3 passed, 0 failed, 0 skipped` |
| 17 | from `build/tests`: `./SlicerTSliceControlsTest panelEditsShapeTheRenderedSliceSequence > logs/test-14-slice-selector-max-verify.log 2>&1; echo EXIT=$?` | 0 | `test-14-slice-selector-max-verify.log` — `PASS`, `Totals: 3 passed, 0 failed, 0 skipped` |
| 18 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-2.log 2>&1; echo EXIT=$?` | 0 | `gates-2.log` — `RESULT: PASS` (8/8 gates, complexity and file-length "no new item in your files") |
| 19 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p17-266 > logs/submit-5.log 2>&1; echo EXIT=$?` | 0 | `submit-5.log` — `RESULT: PASS - submit`, five rows PASS, five ASK items answered in `## Self-check` |

No product file changed, so: no new test was added (nothing to regress), no registration entry in
`tests/fork-sources.txt` / `tests/upstream-modifications.txt`, no control command, no undo change, no
audio-thread code, no `src/gui` change (no GUI harness or screenshot applies).

## Self-check

ASK: *The regression test FAILS with your product change reverted and PASSES with it (exit codes).*
There is no product change, so a red/green pair cannot exist and would be fabricated. The verdict is
not-real; the evidence is the code above plus the existing tests that pin the contract, run with
their exit codes: `test-7-slicer-family-green.log` (EXIT 0, 7/7) and
`test-9-slicer-family-verify.log` (EXIT 0, `100% tests passed out of 7`, re-run after a fresh build in
`build-4-verify.log`, EXIT 0). The three cases that pin the convention were also run one by one, so
that each shows its own `Totals` line with `0 skipped`: `test-12-trimmed-end-verify.log` (EXIT 0,
`AudioEditingTest::slicingStopsAtTheTrimmedSourceEnd`),
`test-13-slicert-threepoints-verify.log` (EXIT 0,
`SlicerTWaveformTest::deletingASlicePointKeepsTheControlsWithTheirSlices`) and
`test-14-slice-selector-max-verify.log` (EXIT 0,
`SlicerTSliceControlsTest::panelEditsShapeTheRenderedSliceSequence`). Under the proposed change
(`totalSlices = points.size() - 1`) the first one fails: it reads `slice_(totalSlices - 1)` and
expects the trimmed source end, which would then be the last cut instead
(`tests/src/core/AudioEditingTest.cpp:409-418`).

ASK: *The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
values it uses).* No new test. The two tests cited use injected fixtures only:
`test::burstAudio(...)` for the clip and `setThreeSlices` (`tests/src/plugins/SlicerTWaveformTest.cpp:43-51`)
for SlicerT's state; no timing, sleep or thread.

ASK: *The fix is at the cause and complete: every caller and sibling of what you changed was checked
and stays consistent.* Nothing changed. Consistency was checked anyway: the only writer of
`totalSlices` (`src/core/ControlCommandsAudioSlice.cpp:190`), the only reader
(`plugins/SlicerT/SlicerT.cpp:744-752`), SlicerT's own writer (`:697-701`), the count accessor
(`:433-436`), playback (`:229-234`), the save/load invariant (`:601-607`), the sibling command family
`src/core/ControlCommandsSlicerSlices.cpp:83-140`, and every test that reads the field
(`AudioEditingTest.cpp:96-105,409-418,482-524`, `SlicerTWaveformTest.cpp:47-61,124,140,230`,
`SlicerTSliceControlsTest.cpp:103-107,241`, `SamplerTakeTest.cpp:227-232,253`). A grep of
`totalSlices` over the whole worktree returns only `plugins/SlicerT/SlicerT.cpp` (save `:697`, load
`:744-752`), `src/core/ControlCommandsAudioSlice.cpp:190` and tests — no third reader, so no consumer
treats the field as a slice count. The MIDI clip's note loop
(`ControlCommandsAudioSlice.cpp:243-250`) deliberately starts at SlicerT slice 1 ("slice 0 is the head
before the first cut", `:248`), and the writer's `points[1]` is the clip's in-point
(`withLeadIn`, `:199-205`, prepends it when it precedes the first transient; the beats path starts at
`sourceFrameAt(startPosition())`, `:215`), so slice 0 is the pre-in-point head and no audible slice is
left without a note.

ASK: *No collateral damage: old projects and saved data still load as before, and any limit or check
you added does not hit other callers that legitimately exceed it.* No limit or check was added and no
product file was touched, so old projects load exactly as before. The finding's proposed change would
have been the collateral damage: it drops the last `slice_<i>` on load (`SlicerT.cpp:748-751`).
Round-trip is covered by `SlicerTSliceControlsTest::valuesSurviveSaveAndReopenAndReadBack` and
`SamplerTakeTest::slicerTTakesBoundedInputAndSlicesIt` (`:253`), both passing this session.

ASK: *If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
contract that shows it.* `plugins/SlicerT/SlicerT.cpp:744-752` (reader: `totalSlices` = number of
`slice_<i>` boundary attributes), `:697-701` (SlicerT's own writer, same convention), `:433-436`
(`sliceCount()` = points − 1), and `src/core/ControlCommandsAudioSlice.cpp:187-191` (this writer,
same convention).

Completion check: `submit_check.py` returned `RESULT: PASS - submit` with EXIT 0
(`logs/submit-1.log`), every mechanical row PASS; the five ASK items are answered above. It was run
again from a fresh build in the closing session at commit `69e51c9a05` with the same result
(`logs/submit-5.log`, EXIT 0, five rows PASS, no FAIL). Its
"tests added or changed" row answered `claim-only closure: independent QA must verify its cited
code/contract`: no product file and no test changed, because a false positive has nothing to
regress, so the verdict rests on the code references above and on the existing tests run this
session.

## Other findings

- Unverified, not part of this finding, not changed: slicing a REVERSED clip looks unsound.
  `clipTransientFrames` (`src/core/ClipTransients.cpp:33-50`, mirror at `:39`) returns frames of
  `SampleClip::audibleWindow()`, which for a reversed sample is the mirrored window
  (`src/core/SampleClip.cpp:960-968`), while `slicerState`
  (`src/core/ControlCommandsAudioSlice.cpp:186-189`) divides those frames by the whole buffer and
  appends `clip.sampleWindow().sourceOut`. For a trimmed reversed clip the written points are then
  not ascending, and the last interval ends before it starts. I did not write a test for this or
  change it; it needs its own ticket.
- Environment, not a code defect: this lane's build tree had no plug-in `.so`, so before this session
  the four `AudioEditingTest` slicing cases skipped. I built `slicert` and the five SlicerT test
  targets (build only; nothing tracked, `git status` clean) so the existing tests actually run. The
  first family run (`test-3-slicer-family.log`, EXIT 8) records the pre-build state: 5 tests
  "Not Run", not failures.
