FIXED

# Cluster 4920: warp marker numbers are truncated or overflow when converted

## Verdict

The finding has two halves, and only one of them was still open on this branch.

- **Overflow (`offset_ticks` outside `tick_t`): ALREADY-FIXED.** `readMarker` refuses an
  offset outside `tick_t` before the cast (`src/core/ControlCommandsWarp.cpp:197-206`,
  helper `offsetIsTickRange`, called at `:222`). That was cluster 4027
  (`git show --stat 179a43c973`), whose regression test
  `ControlWarpCommandsTest::setRefusesMarkerOffsetsPastTickRange` still passes here.
- **Truncation (a fractional number): REAL, and fixed by this commit.** `readMarker`
  required a JSON *number* but not a whole one, so `warp.set` with
  `source_frame: 88200.5` stored a marker at frame 88200 and `offset_ticks: 48.9`
  stored 48 — a stored marker that differs from the request, exactly as the finding says.

Why `warp.set` is reachable and the other verbs were not: `readMarker` is the single
reader for a marker pair, and it has two callers.

| Caller | Schema for the two fields | Reached by a fraction before the fix? |
|---|---|---|
| `warp.add` (`src/core/ControlCommandsWarpEdit.cpp:179`) | `integerProperty(0, MaxSchemaInteger)` and `offsetTicksProperty()` (`:491`) | No — `ControlRegistry::invoke` runs `validateArgs` before the handler (`src/core/ControlRegistry.cpp:255`) and the `integer` type check is `value.isDouble() && std::floor(value.toDouble()) == value.toDouble()` (`src/core/ControlSchema.cpp:50-53`) |
| `warp.set` → `readMarkerList` (`src/core/ControlCommandsWarpEdit.cpp:78`) | none: its `markers` items are a bare `{"type":"object"}` (`markersProperty()`, `src/core/ControlCommandsWarp.cpp:342`) | **Yes.** The validator never looks inside a marker object, so `readMarker` was the only check the pair got |

The destinations are integers by type: `tick_t` is `std::int32_t` and `f_cnt_t` is
`std::uint64_t` (`include/LmmsTypes.h:35,43`). The refusal message already promised
"an integer 'source_frame' … and an integer 'offset_ticks'"
(`src/core/ControlCommandsWarp.cpp:225-227`); the code did not enforce it. That gap is
the defect, not the message.

## The fix

`src/core/ControlCommandsWarp.cpp`:

- New file-local helper `isWholeNumber(const QJsonValue&)` (`:187-196`): a double that
  equals its own `std::floor`. NaN fails it, which is the other value the casts at
  `:230-231` cannot take.
- `offsetIsTickRange` (`:200-206`) now starts with `isWholeNumber(offset)` instead of a
  bare `isDouble()`, so the whole-number rule and the `tick_t` range are one check.
- `readMarker` (`:208`) tests `isWholeNumber(frameValue)` instead of `frameValue.isDouble()`
  (`:221`), keeping the `0..MaxSchemaInteger` bound it already had.
- `<cmath>` added for `std::floor`.

Nothing else moves: the schema, the descriptions, the command table, the reversibility
rows and the engine (`WarpMarkers`) are untouched. No command was added, and nothing here
runs on the audio thread — `readMarker` runs in the control-command handler, on the
control thread, and the change adds no allocation, no lock, no logging and no Qt call
that allocates (two comparisons on doubles).

## Regression test

`tests/src/core/ControlWarpCommandsTest.cpp`, new slot
`setRefusesFractionalMarkerFields` (`:318-384`) plus the file-local helper
`setOneMarker` (`:110`) that sends one marker through `warp.set` exactly as an agent
would.

Test matrix for the touched behaviour:

| Path | Case | Expected |
|---|---|---|
| Normal | `warp.set` `{88200, 48}` | accepted; `warp.list` reports frame 88200 at offset 48 |
| Failure (the bug) | `source_frame` 88200.5 / 0.5 | `InvalidArgs`, nothing written |
| Failure (the bug) | `offset_ticks` 48.9 / -0.5 | `InvalidArgs`, nothing written |
| Reconfiguration / partial write | `warp.set` carrying `markers` (bad) **and** `mode: source`, `source_tempo: 130` | refused; `tempo_mode` still `follow`, `source_tempo` still 0, marker count still 1 |
| Exhaustion / other path | `warp.add` with `source_frame` 176400.5 | `InvalidArgs` from the schema (the path that was already guarded), map unchanged |
| Range edge (already fixed, still asserted) | `setRefusesMarkerOffsetsPastTickRange` | the existing slot still passes |
| Audio thread | not applicable: the handler is control-thread only; no RT code is in the diff | — |
| Platform | plain C++20 + `std::floor`; no Qt-6-only API, no platform branch | — |

## Commands and EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/4920.r1/logs`.

| Step | Command | EXIT | Log |
|---|---|---|---|
| RED build (test added, fix not yet) | `cmake --build build --target ControlWarpCommandsTest -j4` | 0 | `build-1.log` |
| RED test | `cd build/tests && ctest -R 'ControlWarpCommandsTest' --output-on-failure` | **8** | `test-1-red.log`: `FAIL!  : ControlWarpCommandsTest::setRefusesFractionalMarkerFields() '!bad.ok' returned FALSE. (frame 88200.5 / offset 48 was accepted)`, `0% tests passed, 1 tests failed out of 1` |
| GREEN build | `cmake --build build --target zene ControlWarpCommandsTest -j4` | 0 | `build-2-green.log` |
| Family build | `cmake --build build --target ClipWarpPersistenceTest SampleClipWarpEditTest SampleClipWarpRefusalTest LoopImportWarpTest WarpQuantizeTest WarpMarkersTest LoopDropWarpTest SampleClipWarpModeMenuTest SampleClipWarpModesTest SampleClipWarpTest SampleClipWarpCrossingTest SampleClipStretchTest SampleClipRubberBandTest -j4` | 0 | `build-3-family.log` |
| GREEN test, `ctest -R` family | `cd build/tests && ctest -R 'Warp\|SampleClipStretchTest\|SampleClipRubberBandTest' --output-on-failure` | 0 | `test-3-family.log`: `100% tests passed out of 16`, `ControlWarpCommandsTest` among them |
| 4b: capture the product diff | `git diff -- src/core/ControlCommandsWarp.cpp > .../fix.patch` | 0 | `proof-4b.log` |
| 4b: revert the fix | `git apply -R .../fix.patch` | 0 | `proof-4b.log` |
| 4b: rebuild without the fix | `cmake --build build --target ControlWarpCommandsTest -j4` | 0 | `build-4-revert.log` |
| 4b: test without the fix | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure` | **8** | `test-4-revert.log`: same `FAIL!` line, `0% tests passed` |
| 4b: re-apply the fix | `git apply .../fix.patch` | 0 | `proof-4b.log` |
| 4b: rebuild with the fix | `cmake --build build --target ControlWarpCommandsTest -j4` | 0 | `build-5-reapply.log` |
| 4b: test with the fix | `ctest -R '^ControlWarpCommandsTest$' --output-on-failure` | 0 | `test-5-reapply.log`: `100% tests passed out of 1` |
| Rebuild the product binary | `cmake --build build --target zene -j4` | 0 | `build-6-zene.log` |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log`: eight `PASS` rows, `RESULT: PASS` |

## Gates

`feature_check.py` printed a table this time (unlike cluster 4027, whose baseline step the
guard refused): `fork-sources`, `all-sources-reproduce`, `no-upstream-regression`,
`check-namespace`, `no-tautology`, `doc-figures` all `PASS` "exit 0", and `complexity` /
`file-length` report "no new item in your files". `RESULT: PASS`, unpiped `EXIT=0`.

Registration: `src/core/ControlCommandsWarp.cpp` is already listed in
`tests/fork-sources.txt:2007` and `tests/all-sources.txt:1946`, and the test file
`tests/src/core/ControlWarpCommandsTest.cpp` in `tests/all-sources.txt:3026` — no list
change is needed, which the `fork-sources` gate confirms.

## Prevent recurrence

The root cause is a nested-object argument whose fields the schema subset cannot describe:
`markersProperty()` declares `items` as a bare object, so every integer field inside a
marker is the handler's own responsibility, and `readMarker` only half took it (range,
not integrality). Two narrow consequences, one fixed here, one proposed:

- Fixed: `readMarker` now enforces whole numbers for both fields, at the single point
  both warp verbs read a marker through.
- Proposed follow-up (not done here, out of this unit's scope): the same shape exists at
  `track.drum_rack`, whose `pads` argument is a bare `arrayProperty()`
  (`src/core/ControlCommandsDrumRack.cpp:420`) and whose handler reads a pad's key with
  `QJsonValue::toInt()` (`:219 padOf`), which truncates `key: 60.7` to 60 silently. A
  regression test there would fail today; a shared "whole number" read for nested integer
  fields, or describing `items.properties` in these two schemas, is the general guard —
  too broad to slip into this unit without its own evidence.

## Other findings

- `warp.add`/`warp.move` declare `offset_ticks` as `integerProperty(-MaxSchemaInteger,
  MaxSchemaInteger)` — `-2147483647..2147483647`, one tick narrower than `tick_t`
  (`-2147483648` is a legal tick). So `warp.add` refuses `-2147483648` at the schema while
  `warp.set` accepts it in `readMarker`. Pre-existing and harmless (nothing legitimately
  needs that tick), but it is an asymmetry between the two paths.
- `warpMove` (`src/core/ControlCommandsWarpEdit.cpp:222`) casts `offset_ticks` without its
  own range check; it is safe only through the schema bound, as cluster 4027 already noted.
- Project files are unaffected by this change: `Clip::loadWarp`
  (`src/core/Clip.cpp:796-797`) reads markers with `toULongLong()`/`toInt()`, which never
  accepted a fractional attribute, so old projects load exactly as before.

## Self-check

- **Verdict backed by code:** the "already fixed" half cites `ControlCommandsWarp.cpp:197-206`
  and the passing `setRefusesMarkerOffsetsPastTickRange`; the real half cites
  `markersProperty()` (`:342`), `ControlRegistry.cpp:255` and `ControlSchema.cpp:50-53`,
  and was reproduced by a failing test before the change (`test-1-red.log`).
- **Test catches the bug:** `test-4-revert.log` (product fix removed) exits 8 with the
  `88200.5 / offset 48 was accepted` line; `test-5-reapply.log` exits 0 with the fix back.
  Both come from the same test file, built twice.
- **Deterministic:** the test drives the registry synchronously with fixed JSON literals.
  No clock, no sleep, no thread, no file, no random.
- **Cause and completeness:** one reader (`readMarker`) and both of its callers are
  covered — the schema-guarded `warp.add` and the unguarded `warp.set` list path. The two
  casts at `:230-231` now only see whole numbers inside their destination ranges.
- **Collateral damage:** only out-of-range and fractional values are refused; an integral
  in-range marker behaves byte for byte as before (asserted by the "normal" case and by
  the 16-test family run). Nothing persisted changes: save/load does not go through
  `readMarker`. No command, schema or description changed, so the command snapshot
  canary does not move.
- **Undo:** no undo behaviour touched; a refused `warp.set` still takes no checkpoint, which
  the test asserts by re-reading `tempo_mode`/`source_tempo` after a mixed refusal.
- **Realtime:** the diff is two double comparisons in a control-thread handler; no
  allocation, free, lock, wait, log or allocating Qt call.
- **Skipped:** nothing was skipped; no test carries a skip.
