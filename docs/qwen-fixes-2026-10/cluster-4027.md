FIXED

# Cluster 4027: warp marker offsets can overflow `tick_t`

## Verdict: partly real

`tick_t` is `std::int32_t` (`include/LmmsTypes.h:35`).

- **`warp.add` and `warp.move`: not affected.** Both declare `offset_ticks` as `offsetTicksProperty()` (`src/core/ControlCommandsWarp.cpp:335`, `src/core/ControlCommandsWarpEdit.cpp:491,512`). That property is `integerProperty(-MaxSchemaInteger, MaxSchemaInteger)`, and `MaxSchemaInteger` is 2147483647 (`include/ControlWarpSupport.h:55`), which equals `numeric_limits<tick_t>::max()`. `ControlRegistry::invoke` runs `validateArgs` before the handler (`src/core/ControlRegistry.cpp:255`), and `checkRange` (`src/core/ControlSchema.cpp:84`) refuses a value outside that range. The casts at `ControlCommandsWarpEdit.cpp:222` and in `readMarker` therefore only see in-range values. The schema is already bounded here, and the finding's claim that it is not is wrong for these two.
- **`warp.set`: real.** Its `markers` argument is `markersProperty()`, whose items are a bare `{"type":"object"}` (`ControlCommandsWarp.cpp:319`). The schema never looks inside a marker, so `offset_ticks` reached `readMarker` unbounded. `readMarker` checked only `isDouble()` and then ran `static_cast<tick_t>(offsetValue.toDouble())`, which is undefined behaviour for a double outside the int range. On x86 the value wraps to INT_MIN and the marker was accepted. `warp.add` shares `readMarker` but is protected by its own schema.

## Fix

`src/core/ControlCommandsWarp.cpp`: a new helper `offsetIsTickRange()` checks the JSON number against `numeric_limits<tick_t>::min()` and `max()`. `readMarker` calls it before the cast and returns `InvalidArgs`, and the message now states the range. The full `tick_t` range is used, because the engine rule is "strictly increasing" and the schema's own `-INT_MAX` floor is a subset of it. Nothing that was valid before is refused: in-range offsets behave as before, and only out-of-range values, which were undefined behaviour, are now refused. No command was added and there is no audio-thread change.

## Regression test

`tests/src/core/ControlWarpCommandsTest.cpp`, `setRefusesMarkerOffsetsPastTickRange`:

- `warp.set` with offsets 2147483648, -2147483649, ±3e9 and ±1e30 must be `InvalidArgs` and write nothing.
- The edge offsets ±2147483647 still work.
- `warp.add` and `warp.move` with ±3e9 are refused by the schema.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/4027.r1/logs)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ControlWarpCommandsTest -j4` (build-red.log) | 0 |
| RED test | `cd build/tests && ctest -R ControlWarpCommands --output-on-failure` (test-red.log) | 8; `FAIL! setRefusesMarkerOffsetsPastTickRange() '!bad.ok' returned FALSE. (offset 2.14748e+09 was accepted)`, test file line 276 |
| GREEN build | same target (build-green.log) | 0 |
| GREEN test | `ctest -R 'ControlWarp\|WarpMarkers\|WarpQuantize\|ClipWarp\|LoopImportWarp'` (test-green.log) | 8; only the two built tests of that regex ran, `ControlWarpCommandsTest` and `ControlLoopImportWarp`, and both passed. The other 8 matched tests have no built executable in this tree ("Not Run") and none of them reach `readMarker`. |
| 4b `git diff -- src/core/ControlCommandsWarp.cpp > fix.patch` | | 0 |
| 4b `git apply -R fix.patch` | | 0 |
| 4b revert build (build-revert.log) | | 0 |
| 4b revert test (test-revert.log) | `ctest -R ControlWarpCommands` | 8, FAILS as required (same `FAIL!` line) |
| 4b `git apply fix.patch` | | 0 |
| 4b reapply build (build-reapply.log) | | 0 |
| 4b reapply test (test-reapply.log) | `ctest -R ControlWarpCommands` | 0, 100% passed |

## Gates

`python3 .../feature_check.py <worktree>` (gates.log) exited 1 without printing a table. The tool's own baseline step ran `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...`, and the bunny-guard refused it ("not allowed in a Bunny lane"). **BLOCKED: the gate table was not produced in this session.** By inspection, the new function has CCN 3, `readMarker` has no added branches, and `ControlCommandsWarp.cpp` stays well under 500 lines (about 380). `ControlCommandsWarp.cpp` is already in `tests/fork-sources.txt` and `tests/upstream-modifications.txt`, so no registration change is needed.

## Other findings

- `warpMove` (`ControlCommandsWarpEdit.cpp:222`) casts `offset_ticks` without its own range check. It is safe only through the schema bound. A caller that skips `validateArgs` would reach the unchecked cast.
- `offsetBounds` computes `offsetTicks + 1` and `offsetTicks - 1` in `tick_t`. This is unreachable at the extremes today because a neighbouring marker would have to lie beyond the range.

Delegation: Haiku ran the RED build and test, and ran the GREEN build, the family test and the revert/reapply proof (4b). I reviewed the diff and logs myself.

## Self-check

- **Red and green:** with the product change reverted, `ctest -R ControlWarpCommands` exited 8 and failed `setRefusesMarkerOffsetsPastTickRange` (test-revert.log). With it re-applied it exited 0 (test-reapply.log, test-green.log).
- **Deterministic:** the test uses fixed injected JSON values, with no clock, sleep or thread. It drives the registry synchronously, as the other tests in the file do.
- **Cause and completeness:** `readMarker` is the single reader for a marker object. Its callers are `warp.add` (`ControlCommandsWarpEdit.cpp:179`) and `warp.set` via `readMarkerList` (`ControlCommandsWarpEdit.cpp:78`). The fix covers both.
- **Collateral damage:** an offset in the full `tick_t` range is still accepted, including the ±2147483647 edge, which the test asserts. Only a value whose cast was undefined behaviour is refused. Nothing is persisted from this path: saved projects load through `WarpMarkers`, not `readMarker`.
- **Siblings:**
  - `warp.add` and `warp.move`: schema-bounded, as shown in the verdict. Both are asserted in the test.
  - `warp.list`: read-only.
  - `warp.remove`: takes only a `source_frame`, which is schema-bounded.
  - `warp.stretch`: no tick offsets.
  - `warp.quantize` (`ControlCommandsWarpQuantize.cpp:79-81`): the offsets come from engine tick positions and a grid of at least 1, not from caller-supplied offsets, so it is not affected by this finding.
- **Gate:** `feature_check.py` and the submit check's "gates" item are BLOCKED by the bunny-guard refusing the tool's baseline `git checkout` (see Gates above). I did not work around it.
