FIXED

# cluster new-p10-173: arpeggio frame counter truncated to int

## Verdict: REAL

- `src/core/InstrumentFunctions.cpp:486` (was `int cur_frame = (...totalFramesPlayed()...) + arp_frames - 1;`).
  `f_cnt_t` is `std::uint64_t` (`include/LmmsTypes.h:43`), so the sum was narrowed to `int`. Past 2^31 frames
  (about 12 h at 48 kHz) `cur_frame` went negative. The uses at lines 494/527/536 then mixed that negative int
  with the unsigned `arp_frames` (converted to a huge unsigned value), so the step index was wrong.
- The index feeds `chord_table.chords()[selected_arp][...]` / `baseNotes.keyAt(...)`, so a wrong index is an
  out-of-range risk; the existing `sub_note_key` range check only catches the resulting key, not the table index.

## Fix

`cur_frame` is now `f_cnt_t` (64-bit, never negative); the two modulo expressions that produce `cur_arp_idx`
(lines 527 and 536) are computed in `f_cnt_t` and cast to `int` only after the modulo, when the value is below
`range` (an int). No new branches, so `processNote` complexity is unchanged. Nothing is allocated, locked or logged.
The sibling uses (`cur_frame % arp_frames`, `cur_frame += arp_frames`) are now unsigned on both sides.
No other file computes the arpeggio step from the frame count.

## Regression test

`tests/src/tracks/InstrumentTrackRenderPathTest.cpp`:
`InstrumentTrackRenderPathTest::arpeggioStepsStayCorrectPastIntMaxFrames` - sort mode, range 2 (six steps),
played frame count injected (no timing) as a whole number of six-step cycles just past INT_MAX; the four keys
must be `60, 64, 67, 72`, as at the start of a cycle.

## Commands

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test only, fix absent) | `cmake --build build --target InstrumentTrackRenderPathTest -j4` | 0 | build-1-red.log |
| RED test | `cd build/tests && ctest -R InstrumentTrackRenderPathTest --output-on-failure` | 8 (1 failed: `arpeggioStepsStayCorrectPastIntMaxFrames`, "step 0 played no arpeggio note") | test-1-red.log |
| GREEN build | `cmake --build build --target zene InstrumentTrackRenderPathTest -j4` | 0 | build-2-green.log |
| GREEN test | `ctest -R 'InstrumentTrackRenderPathTest\|Arp'` (only the one test matched) | 0 | test-2-green.log |
| 4b revert | `git diff -- src/core/InstrumentFunctions.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 | fix.patch |
| 4b build reverted | `cmake --build build --target zene InstrumentTrackRenderPathTest -j4` | 0 | build-3-red-revert.log |
| 4b test reverted | `ctest -R InstrumentTrackRenderPathTest --output-on-failure` | 8 (same test fails: 7 passed, 1 failed) | test-3-red-revert.log |
| 4b reapply | `git apply logs/fix.patch` | 0 | |
| GREEN rebuild | `cmake --build build --target zene InstrumentTrackRenderPathTest -j4` | 0 | build-4-green2.log |
| GREEN rerun | `ctest -R InstrumentTrackRenderPathTest --output-on-failure` | 0 (100% passed) | test-4-green2.log |
| Gate | `python3 .../feature_check.py <worktree>` | 0, all 8 PASS | gate-1.log |

The red failure is a behaviour assertion on code that exists on the base (the test uses only `processNote`).
The other tests in the file, including `sortModeArpeggioStillPlaysTheAscendingKeys` and the allocation probe, still pass.

## Self-check

- Red/green: test fails with the product change reverted (test-3-red-revert.log, ctest EXIT=8, 1 failed) and passes with it (test-4-green2.log, EXIT=0).
- Deterministic: the played frame count is injected by setting `m_totalFramesPlayed` on the note (same seam as `sortModeArpeggioStillPlaysTheAscendingKeys`); no sleeps, threads or clocks.
- Complete: every use of `cur_frame` in `processNote` (lines 486, 494, 510, 527, 536, 609) is now `f_cnt_t`; no other code derives an arp step from the frame count.
- No collateral: for counters below INT_MAX the values are identical (same division/modulo on non-negative numbers); no limit or saved-data format added or changed.
- Realtime: no allocation/lock/log added; only integer types changed in the existing loop.
- Saved data: unchanged; no model, file format or command touched (no control command added).
- Registration: `InstrumentFunctions.cpp` is an inherited file; the registration gate (`feature_check.py`) passes, test file already registered.
- Complexity: `processNote` gained no branches (gate: "no new item in your files").
- Unverified: TSan does not run on this box; no concurrency change, so none expected.

## Other findings

- `arp_frames` can be 0 only if the time model's minimum were lowered (it is 25 ms); `% arp_frames` would then divide by zero. Not touched.

Delegation: Haiku ran the red build/test, the green build/test, the revert-run and the final rebuild/test/gate; I read their logs' results and wrote the test, fix and report.
