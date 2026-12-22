FIXED

# Cluster 4920: warp marker numbers are truncated or overflow when converted

## Verdict

The finding has two halves, and only one of them was still open on this branch.

- **Overflow (`offset_ticks` outside `tick_t`): ALREADY-FIXED.** `readMarker` refuses an
  offset outside `tick_t` before the cast (`src/core/ControlCommandsWarp.cpp:198-206`,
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
| `warp.add` (`src/core/ControlCommandsWarpEdit.cpp:179`) | `integerProperty(0, MaxSchemaInteger)` and `offsetTicksProperty()` (`:490-491`) | No — `ControlRegistry::invoke` runs `validateArgs` before the handler (`src/core/ControlRegistry.cpp:255`) and the `integer` type check is `value.isDouble() && std::floor(value.toDouble()) == value.toDouble()` (`src/core/ControlSchema.cpp:50-53`) |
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
not integrality). Fixed here: `readMarker` now enforces whole numbers for both fields, at
the single point both warp verbs read a marker through.

The pattern to look for elsewhere is the same one: an argument declared to the schema as a
bare object or array, whose handler then reads an integer field out of it. The sensible
general guard is at the schema boundary (`items.properties` describing the marker), but
widening the schema subset is a change of its own and would tighten every caller at once,
so it does not belong in this unit. One sibling-shaped case was checked and is NOT the same
defect: `track.drum_rack` declares `pads` as a bare `arrayProperty()`
(`src/core/ControlCommandsDrumRack.cpp:420`) but reads a pad's key with
`QJsonValue::toInt()` (`:219`, `padOf`), and that accessor returns the default when the
value is not a whole number (Qt 6 docs, `QJsonValue::toInt`: "If type() is not Double or
the value is not a whole number, the defaultValue will be returned"), so it does not
truncate — it silently substitutes the default key, which is looser than this group's
refusal but is not this finding and was left alone.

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

Answers to the six ASK items of `submit_check.py 4920` (log `submit-1.log`,
`RESULT: PASS - submit`, `EXIT=0`).

1. **"The regression test FAILS with your product change reverted and PASSES with it
   (exit codes)."** Reverted (`git apply -R fix.patch`, `EXIT=0`), rebuilt
   (`REVERT_BUILD_EXIT=0`), `ctest -R '^ControlWarpCommandsTest$'` → **`REVERT_TEST_EXIT=8`**
   with `FAIL!  : setRefusesFractionalMarkerFields() '!bad.ok' returned FALSE.
   (frame 88200.5 / offset 48 was accepted)` (`test-4-revert.log`). Re-applied
   (`REAPPLY_EXIT=0`), rebuilt (`REAPPLY_BUILD_EXIT=0`), same ctest → **`REAPPLY_TEST_EXIT=0`**,
   `100% tests passed out of 1` (`test-5-reapply.log`). All eight codes are in `proof-4b.log`.
2. **"The test is deterministic."** It injects fixed JSON literals (88200.5 / 0.5 / 48.9 /
   -0.5 and the integral control pair 88200 / 48) through `ControlRegistry::invoke` on the
   calling thread and reads the map back with `warp.list`. No clock, no sleep, no thread, no
   file, no random, no event loop iteration count.
3. **"The fix is at the cause and complete: every caller and sibling checked."** The cause is
   `readMarker`, the single reader of a `{source_frame, offset_ticks}` object
   (`include/ControlWarpSupport.h:96-97`). Its callers are `warpAdd`
   (`ControlCommandsWarpEdit.cpp:179`) and `readMarkerList` for `warp.set`
   (`ControlCommandsWarpEdit.cpp:78`); both now refuse a fraction, the first at the schema,
   the second in the reader. The two casts that consumed the values
   (`ControlCommandsWarp.cpp:230-231`) can now only see whole numbers inside their
   destination's range.
4. **"No collateral damage."** Integral markers inside the range behave exactly as before —
   the test's control case asserts it and the 16-test family run (`test-3-family.log`,
   `100% tests passed out of 16`) exercises the same commands end to end, including
   `warp.set` from `SampleClipWarpModesTest`, `SampleClipStretchTest` and
   `SampleClipRubberBandTest`. Nothing saved goes through `readMarker`: load is
   `Clip::loadWarp` (`src/core/Clip.cpp:786-800`) reading integer attributes, so every
   existing project loads as it did. The added check rejects only values that cannot be
   stored, so no other caller that legitimately fits `f_cnt_t`/`tick_t` is affected.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it."** The
   verdict is FIXED, but its overflow half is already fixed on this branch:
   `src/core/ControlCommandsWarp.cpp:198-206` (`offsetIsTickRange`, called at `:222`) plus
   the passing `setRefusesMarkerOffsetsPastTickRange` (`tests/src/core/ControlWarpCommandsTest.cpp:276`),
   from commit `179a43c973`.
6. **"Sibling commands in the command files you changed."** The changed command file is
   `src/core/ControlCommandsWarp.cpp`, so the group's seven verbs were checked:
   - `warp.set` — the bug; fixed in `readMarker`.
   - `warp.add` — same reader, but its schema declares both fields `integerProperty`
     (`ControlCommandsWarpEdit.cpp:490-491`), so a fraction is refused before the handler; the
     test asserts it.
   - `warp.move` — same schema bound (`:512`); reads its offset at
     `ControlCommandsWarpEdit.cpp:222`, and the schema makes the cast safe.
   - `warp.remove` — takes only `source_frame`, schema-bounded `integerProperty`
     (`ControlCommandsWarpEdit.cpp:530-533`).
   - `warp.list` — read-only; it reports what the engine holds, through `markerJson`.
   - `warp.stretch` — no marker numbers at all (`ControlCommandsWarpEdit.cpp:595-600`).
   - `warp.quantize` — computes its own offsets from the song grid and the transient table
     (`ControlCommandsWarpQuantize.cpp:57-90`); its arguments are `grid`
     (`integerProperty(1, 768)`) and `strength` (a ratio, fractional by design, `:137-138`),
     so it never reaches `readMarker` and is unchanged.
   No schema, description or command id changed, so `commands_snapshot.json` and the
   canary figures do not move.
- **Realtime:** the diff is two double comparisons in a control-thread handler (`readMarker`
  is reached from `ControlRegistry::invoke`, not from render code); no allocation, free,
  lock, wait, log or allocating Qt call.
- **Undo:** no undo behaviour touched; a refused `warp.set` takes no checkpoint, which the
  test asserts by re-reading `tempo_mode`/`source_tempo` after a mixed refusal, and the
  existing `markerEditsAreReversibleThroughTheJournal` still passes.
- **Skipped:** nothing was skipped; no test carries a skip.
