FIXED

# cluster new-p10-71: `warp.quantize` silently drops every transient after the first 128

## Verdict: REAL (fixed by spreading the kept markers and reporting the omission)

## Evidence (bug, before the fix)

- `src/core/ControlCommandsWarpQuantize.cpp:81` (before the fix):
  `if (count >= WarpMarkers::MaxMarkers) { break; }` — the loop stopped at the
  capacity, so only the earliest 128 quantised transients could become markers.
- `include/WarpMarkers.h:265`: `static constexpr int MaxMarkers = 128;` — the
  fixed capacity the loop was protecting.
- The result reported `transients` (total detected) and, through `warpState`
  (`src/core/ControlCommandsWarp.cpp:135-136`), `marker_count`/`max_markers`,
  but no omitted count, and the tail past the 128th transient was never pinned
  to the grid (it only extrapolates at the base rate from the last kept marker).
  A caller had to guess the omission by subtracting two other fields, and
  guessed wrong whenever a transient also collapsed onto the previous tick.

## Evidence (fix)

- `src/core/ControlCommandsWarpQuantize.cpp:81-98`: all quantised markers are
  collected first (play-frame order, strictly increasing, as before — the
  song-grid, negative-tick and reversed-clip rules above the loop are unchanged).
- `src/core/ControlCommandsWarpQuantize.cpp:99-103`: at or under the capacity
  the set is copied unchanged, so clips with <=128 markers behave byte-for-byte
  as before.
- `src/core/ControlCommandsWarpQuantize.cpp:104-115`: past the capacity,
  `MaxMarkers` markers are chosen evenly across the whole list with index
  `i*(n-1)/(MaxMarkers-1)` — first and last included, strictly increasing
  (a subset of a strictly increasing set; the index is strictly increasing
  because `n-1 >= MaxMarkers` in this branch), so the tail is quantised too.
- `src/core/ControlCommandsWarpQuantize.cpp:139-143`: the result now carries
  `omitted_transients = transients - marker_count` (capacity omissions plus
  monotonic collapses), next to the existing `transients` field.
- Validation is untouched: `applyMarkers` still proves the set against
  `WarpMarkers::set` before anything is written
  (`src/core/ControlCommandsWarpQuantize.cpp:136`), one journal checkpoint
  still precedes the write (`:135`), so undo stays one step. No new command,
  no new result-schema breakage (`cmd.resultSchema = objectProperty()`, `:163`),
  no serialization change: markers on disk are still at most 128.

## Siblings checked (all in the warp group, snapshot ids)

`warp.add`, `warp.list`, `warp.move`, `warp.quantize`, `warp.remove`,
`warp.set`, `warp.stretch`:

- `warp.set` (`src/core/ControlCommandsWarpEdit.cpp:69-75`) already refuses a
  caller-supplied list past `MaxMarkers` with an explicit `InvalidArgs` naming
  both numbers — nothing silent, unchanged.
- `warp.add` (`src/core/ControlCommandsWarpEdit.cpp:183-188`) already refuses
  `Refused` at capacity — unchanged.
- `warp.list` / `warp.move` / `warp.remove` / `warp.stretch` read or edit the
  existing set and never generate markers from audio — unaffected.
- The oversized-load path (a saved `<warp>` with more than `MaxMarkers`)
  already reports the loss through `Song::collectError`
  (`tests/src/core/ClipWarpPersistenceTest.cpp:313-332`) — unchanged.
- `warp.quantize` differed from its siblings because its marker count comes
  from the audio, not from a caller-supplied list: refusing the whole command
  would have made every long clip (a normal drum loop has >128 transients)
  unquantisable. Spreading plus `omitted_transients` is the finding's second
  prescribed fix and keeps the success path for those clips.

## Regression test

`tests/src/core/WarpQuantizeTest.cpp`:
- helper `manyClicks(int)` (`:66-82`): deterministic synthetic bursts (fixed
  seed, the same shape as the existing `burstAudio` fixture) 10 ticks after
  successive 48-tick steps.
- slot `transientsPastTheMarkerLimitAreSpreadAcrossTheClipAndReported()`
  (`:282-308`): 140 bursts -> detector finds 140, exactly 128 markers kept,
  `omitted_transients == 12`, first marker at tick 0, last marker at tick
  `48*139` (the tail transient — before the fix it sat at `48*127`), every
  marker on the 48-tick grid and strictly increasing, one `control.undo`
  empties the set. No sleeps, no wall clock: the input is generated audio
  with a fixed seed.

## Commands run (logs in the run's log folder)

| Step | Command | Log | EXIT |
|---|---|---|---|
| RED build (test only, no fix) | `cmake --build build --target WarpQuantizeTest -j4` | `build-1.log` | 0 |
| RED run | `ctest -R WarpQuantizeTest --output-on-failure` (from `build/tests`) | `test-1-red.log` | 8 |
| GREEN build | `cmake --build build --target WarpQuantizeTest -j4` | `build-2-green.log` | 0 |
| GREEN run | `ctest -R WarpQuantizeTest --output-on-failure` (from `build/tests`) | `test-2-green.log` | 0 |
| Family build | `cmake --build build --target WarpQuantizeTest ControlWarpCommandsTest WarpMarkersTest ClipWarpPersistenceTest -j4` | `build-3-family.log` | 0 |
| Family run | `ctest -R 'WarpQuantizeTest\|ControlWarpCommandsTest\|WarpMarkersTest\|ClipWarpPersistenceTest' --output-on-failure` (from `build/tests`) | `test-3-family.log` | 0 |
| 4b: revert product fix | `git diff -- src/core/ControlCommandsWarpQuantize.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | (shell) | 0 |
| 4b: rebuild without fix | `cmake --build build --target WarpQuantizeTest -j4` | `build-4-red-rebuild.log` | 0 |
| 4b: run without fix | `ctest -R WarpQuantizeTest --output-on-failure` (from `build/tests`) | `test-4b-red.log` | 8 |
| 4b: restore fix | `git apply .../logs/fix.patch` | (shell) | 0 |
| 4b: rebuild with fix | `cmake --build build --target WarpQuantizeTest -j4` | `build-5-green-rebuild.log` | 0 |
| 4b: run with fix | `ctest -R WarpQuantizeTest --output-on-failure` (from `build/tests`) | `test-5-green.log` | 0 |
| Main binary build | `cmake --build build --target zene -j4` | `build-6-zene.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p10-71` | `feature-check.log` | 0 |

RED output (`test-1-red.log` / `test-4b-red.log`), the new slot failing while
all pre-existing slots pass:

```
FAIL!  : WarpQuantizeTest::transientsPastTheMarkerLimitAreSpreadAcrossTheClipAndReported() 'done.result.contains(QStringLiteral("omitted_transients"))' returned FALSE. ()
   Loc: [../../tests/src/core/WarpQuantizeTest.cpp(297)]
Totals: 10 passed, 1 failed, 0 skipped, 0 blacklisted
```

(The slot stops at the first failed `QVERIFY`; with the fix the same slot then
also proves the last kept marker is the clip's last transient at `48*139`.)

`feature-check.log` table: fork-sources PASS, all-sources-reproduce PASS,
no-upstream-regression PASS, check-namespace PASS, no-tautology PASS,
doc-figures PASS, complexity PASS (no new item), file-length PASS (no new
item) — `RESULT: PASS`, exit 0.

## Self-check

- The regression test FAILS with the product change reverted and PASSES with it
  (exit codes): reverted — `git apply -R fix.patch`, rebuild EXIT 0,
  `ctest -R WarpQuantizeTest` EXIT 8 (`test-4b-red.log`, the FAIL line above);
  restored — `git apply fix.patch`, rebuild EXIT 0, same ctest EXIT 0
  (`test-5-green.log`). The first RED run before any product change was also
  EXIT 8 (`test-1-red.log`).
- The test is deterministic: no wall-clock timing, sleeps or races. The seam is
  generated audio: `manyClicks` builds bursts at exact tick positions with a
  fixed seed (`tests/src/core/WarpQuantizeTest.cpp:66-82`); the detector and
  the quantiser run on that buffer synchronously through the real command.
- The fix is at the cause and complete: the silent truncation was the
  `break` in `quantisedMarkers` (the only producer of the marker set for
  `warp.quantize`); the fix is inside that function and in its one caller's
  result (`src/core/ControlCommandsWarpQuantize.cpp:81-115,139-143`). Every
  caller/sibling was checked: `warp.set` and `warp.add` already refuse
  explicitly at the same capacity (`ControlCommandsWarpEdit.cpp:69-75,183-188`),
  the load path already reports oversized losses, and the GUI menu entry
  (`src/gui/shell/ShellCommandMenus.cpp:197`) invokes the same command id, so
  it picks up the spread behaviour with no GUI change. Sibling commands in the
  changed command file — `warp.add`, `warp.list`, `warp.move`,
  `warp.quantize`, `warp.remove`, `warp.set`, `warp.stretch` — are consistent:
  only `warp.quantize` generates markers from audio, and it is the only one
  changed.
- No collateral damage: old projects and saved data still load as before — no
  file format, schema or `WarpMarkers` change; at or under 128 markers the
  produced set is identical to the old code (same loop, copied at
  `ControlCommandsWarpQuantize.cpp:99-103`). No new limit or refusal was added,
  so no caller that legitimately exceeds 128 transients is rejected; long
  clips still succeed, now with the tail quantised and the omission counted.
  Undo is unchanged (one checkpoint, `:135`); the handler runs on the control
  thread like before (detector + `std::vector` work already allocated there —
  the added `all` vector follows the existing `ordered` pattern), nothing new
  runs on the audio thread. C++20/`std::vector` only, no Qt-6-only API.
- If the verdict were ALREADY-FIXED or FALSE-POSITIVE: not applicable — the
  verdict is FIXED on a REAL bug, evidenced by the pre-fix `break` at
  `src/core/ControlCommandsWarpQuantize.cpp:81` (base) against the 128
  capacity at `include/WarpMarkers.h:265`, and by the RED runs above.

## Other findings

None. (Adjacent observation, not a defect in this unit: `warp.quantize`'s
`resultSchema` is the loose `objectProperty()` at
`src/core/ControlCommandsWarpQuantize.cpp:163`, so the new
`omitted_transients` field, like the pre-existing `transients` field, is not
pinned by a strict result schema. Left as is — tightening it was out of scope.)
