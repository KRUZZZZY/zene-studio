FIXED

# Cluster new-p9-54 — an oversized chain index could silently become chain 0

`rack.zone_add` read `chain` with `QJsonValue::toInt(0)`. The schema declared it
`integerProperty()` — type `integer`, no bounds — and `ControlSchema`'s integer
test is only "a double whose floor is itself" (`src/core/ControlSchema.cpp:46-53`),
so a wire value of `2147483648` passed argument validation and then narrowed to
`0`, which is a real chain of every rack. The add succeeded on chain 0, which
wins the first-match rule, so the caller heard `ok` for a chain it never named.
The two siblings that take a numeric chain, `rack.remove_chain`
(`src/core/ControlCommandsRack.cpp:246-247` and `:262-266`) and
`rack.set_selected` (`:317-318` and `:334-338`), already bound the property to the
int range AND read it exactly; `rack.zone_add` was the one path in the group that
did neither.

## Evidence

Reproduced on `bugs/qwen-new-p9-54` at base `34b5e30a2`, before the change:

- `src/core/ControlCommandsRackZones.cpp:65` (historical line) —
  `zone.chain = args.value(QStringLiteral("chain")).toInt(0);`.
- `src/core/ControlCommandsRackZones.cpp:119` (historical) — the schema line
  `{QStringLiteral("chain"), integerProperty()}`: `integerProperty()` emits only
  `{"type": "integer"}` (`src/core/ControlVocabulary.cpp:85-88`), and
  `ControlSchema`'s `typeMatches` accepts any integral double, out of int range or
  not.
- `ControlRegistry::invoke` validates before dispatch, so `2147483648` reached the
  handler intact and `toInt(0)` returned the default `0`.
- The price of the narrowing is in the RED run below: the zone the bug stored on
  chain 0 claims notes FIRST, so it also broke two later tests in the same binary
  (`zoneRemoveAdvertisesAReplayableInverse`, `theConfigurationPersistsUnderTheRackElement`).

Verdict: REAL. Not already fixed — the guard that exists in this group
(`chainArg`, then only in `src/core/ControlCommandsRack.cpp:66-80`) was never
called by the zone half. Not a false positive — the schema really does accept the
value, and the RED run shows it.

Fix (file:line after the change):

- `include/ControlRackSupport.h:60-68` — `chainArg()` declared and
  `LMMS_EXPORT`ed as the group's one exact chain read, with the reason written
  down (toInt's default is 0, and 0 is a real chain).
- `src/core/ControlRackSupport.cpp:101-113` — its single definition, moved
  unchanged from `ControlCommandsRack.cpp`'s anonymous namespace, so the zone half
  and the two siblings cannot drift apart.
- `src/core/ControlCommandsRackZones.cpp:146-151` — the handler reads the chain
  exactly and refuses anything that is not an int with the group's own wording
  (`'chain' must fit the supported integer range`, the same string
  `rack.remove_chain`/`rack.set_selected` return).
- `src/core/ControlCommandsRackZones.cpp:126-127` — the schema now bounds `chain`
  to `std::numeric_limits<int>::lowest()..max()`, exactly as its two siblings do,
  so the wire contract says what the handler can represent and the value is
  refused in `validateArgs` (`src/core/ControlRegistry.cpp:251`) before the
  handler runs.
- `src/core/ControlCommandsRackZones.cpp:65-75` — `zoneFromArgs(args, chain)` no
  longer reads `chain` itself; the one caller passes the checked index.

## No collateral damage

- In-range values behave exactly as before. The new minimum is `INT_MIN`, so a
  negative index such as `-1` or `9` still passes the schema and is refused by
  `isValidRackZone` with the unchanged message `'chain' N is not a chain of this
  rack (0..M)` (`src/core/ControlCommandsRackZones.cpp:153`). The existing
  `RackZonesTest::theZoneSurfaceAddsResolvesAndUndoes` (chain 9 -> `invalid_args`
  from the handler) still passes, which is the proof that the schema bound did not
  swallow that path.
- The project-load path is untouched and was already exact: `RackZones::loadSettings`
  reads the attribute with `QString::toInt(&ok)` (`src/core/RackZones.cpp:54-59`,
  used for `chain` at `:254`), so a non-int attribute is dropped, never narrowed.
  Old projects load exactly as before.
- `chainArg`'s behaviour is byte-for-byte the code that was already running for
  `rack.remove_chain` and `rack.set_selected`; the move changes no result for them
  (`test-3` runs `RackTest`, which drives those commands, EXIT=0).
- Undo: the refusal is returned before `addUndoStep`, so a refused add records no
  step and leaves no state. The test proves it — one `control.undo` after a valid
  add takes that add back and nothing else.
- Realtime: nothing in the change runs on the audio thread. `rack.zone_add` is a
  control-thread handler; `chainArg` reads a `QJsonValue` and returns a `bool`
  (no allocation, no lock, no log). No render path was touched.
- No command was added, renamed or re-described, so `ControlCommandsSnapshot` does
  not move.

## Regression test

`tests/src/core/RackZonesTest.cpp:226` — `anOversizedChainIndexIsRefusedNotNarrowed`,
in the existing file for this area (`RackZonesTest`, the zone half of the rack.*
group), driven through `revtest::run()` -> `ControlRegistry::invoke`, i.e. the same
schema-then-handler path a socket caller takes.

Test matrix:

- Normal path: `chain: 1` still stores the zone, and `zone_state.chain` reads back
  the chain the caller named.
- Failure: `chain: 2147483648` (2^31) and `chain: -2147483649` -> the add is
  refused with `ControlErrorKind::InvalidArgs`, and `zoneCount()` is unchanged.
  Both are values `toInt()` maps to its default 0.
- Exhaustion: `chain: 2147483647`, the largest index that still IS an int, is
  refused for the honest reason (validation/`isValidRackZone`, not narrowing) and
  the zone list is unchanged.
- Reconfiguration / undo: the three refusals record no step — one `control.undo`
  afterwards removes exactly the zone the valid add created and restores the count
  (`REV_UNDO_OR_FAIL`).
- Sibling consistency: the same value through `rack.remove_chain` and
  `rack.set_selected` is covered by `RackTest` in the same `ctest -R` family, which
  passes.
- Audio-thread constraints: none exercised, because the change adds no code to a
  render path (see above).
- Supported platforms: the change is standard C++ (`<limits>`, `<cmath>`) and one
  existing Qt type; no Qt-6-only API, no new dependency.

No skip, no `QEXPECT_FAIL`: every case runs unconditionally on this box.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54.r1/logs`.
Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-54`.

RED (test present, product change not yet made):

- `cmake --build build --target RackZonesTest -j4 > logs/build-1.log 2>&1` — EXIT=0
- `cd build/tests && ctest -R '^RackZonesTest$' --output-on-failure > logs/test-1-red.log 2>&1` — EXIT=8.
  `FAIL! : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed() '!above.ok' returned FALSE. (chain 2147483648 was accepted instead of refused)`,
  `Totals: 10 passed, 3 failed, 0 skipped`. The other two failures are the bug's
  own fallout: the zone it stored on chain 0 wins the first-match rule and shifts
  the two tests that resolve a key afterwards.

GREEN (fix applied):

- `cmake --build build --target zene RackZonesTest RackMacrosTest -j4 > logs/build-2-green.log 2>&1` — EXIT=0
  (the header changed, so every target that includes `ControlRackSupport.h` was rebuilt).
- `cd build/tests && ctest -R '^(RackZonesTest|RackMacrosTest|RackTest|RackZoneRoutingTest|RackZoneFeedRunTest)$' --output-on-failure > logs/test-2-green.log 2>&1` — EXIT=8,
  but only because three of the five binaries had never been built in this tree
  (`RackTest`, `RackZoneRoutingTest`, `RackZoneFeedRunTest` reported `***Not Run`);
  `RackZonesTest` and `RackMacrosTest` passed.
- `cmake --build build --target RackTest RackZoneRoutingTest RackZoneFeedRunTest -j4 > logs/build-3-family.log 2>&1` — EXIT=0
- `cd build/tests && ctest -R '^(RackZonesTest|RackMacrosTest|RackTest|RackZoneRoutingTest|RackZoneFeedRunTest)$' --output-on-failure > logs/test-3-green-family.log 2>&1` — EXIT=0,
  `100% tests passed out of 5`.

4b — the test proves the bug (product patch reverted, test kept):

- `git diff -- include/ControlRackSupport.h src/core/ControlCommandsRack.cpp src/core/ControlCommandsRackZones.cpp src/core/ControlRackSupport.cpp > logs/fix.patch` — EXIT=0
- `git apply -R logs/fix.patch` — EXIT=0
- `cmake --build build --target zene RackZonesTest -j4 > logs/build-4-reverted.log 2>&1` — EXIT=0
- `cd build/tests && ctest -R '^RackZonesTest$' -V --output-on-failure > logs/test-4-red-4b.log 2>&1` — EXIT=8.
  `FAIL! : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed() '!above.ok' returned FALSE. (chain 2147483648 was accepted instead of refused)`,
  `Totals: 10 passed, 3 failed`.
- `git apply logs/fix.patch` — EXIT=0
- `cmake --build build --target zene RackZonesTest -j4 > logs/build-5-reapplied.log 2>&1` — EXIT=0
- `cd build/tests && ctest -R '^RackZonesTest$' -V --output-on-failure > logs/test-5-green-4b.log 2>&1` — EXIT=0.
  `PASS   : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed()`,
  `RACK_MACRO_EVIDENCE zone-oversized-chain chain 2147483648, -2147483649 and 2147483647 -> invalid_args, no zone, no undo step; chain 1 still stores the zone it names`,
  `Totals: 13 passed, 0 failed, 0 skipped`.

Gates:

- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` — EXIT=0

```
feature-check kads-new-p9-54 (base 34b5e30a2, 5 changed files; logs in .../build/feature-check)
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

Registration: no new product file was added — `include/ControlRackSupport.h`,
`src/core/ControlRackSupport.cpp`, `src/core/ControlCommandsRack.cpp`,
`src/core/ControlCommandsRackZones.cpp` and `tests/src/core/RackZonesTest.cpp` are
all already fork files, so `tests/fork-sources.txt` and
`tests/upstream-modifications.txt` need no edit (`fork-sources` PASS above).

## Self-check

`submit_check.py … new-p9-54` — EXIT=0, `RESULT: PASS - submit`
(`logs/submit-1.log`). Each ASK item, with the evidence:

**1. The regression test FAILS with the product change reverted and PASSES with it (exit codes).**

- Without the product change: `git apply -R logs/fix.patch` (EXIT=0) →
  `cmake --build … > logs/build-4-reverted.log` (EXIT=0) →
  `ctest -R '^RackZonesTest$' -V --output-on-failure > logs/test-4-red-4b.log` — **EXIT=8**,
  `FAIL! : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed() '!above.ok' returned FALSE. (chain 2147483648 was accepted instead of refused)`.
- With it: `git apply logs/fix.patch` (EXIT=0) → `logs/build-5-reapplied.log` (EXIT=0) →
  `logs/test-5-green-4b.log` — **EXIT=0**, `PASS : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed()`, `Totals: 13 passed, 0 failed, 0 skipped`.
- Same pair on the untouched order: `logs/test-1-red.log` EXIT=8 (first RED, before any
  product edit) and `logs/test-3-green-family.log` EXIT=0 (5/5 after it).

**2. The test is deterministic: no wall-clock timing, sleeps or races.**

- No clock, no sleep, no thread is involved. The test drives `rack.zone_add` with literal
  JSON values (`QJsonValue(2147483648.0)`, `-2147483649.0`, `2147483647.0`, `kDrivenChain`)
  through `revtest::run()` → `ControlRegistry::invoke`, i.e. the schema-then-handler seam a
  socket caller takes; the value under test is injected by the test, not produced by a timer.
- The fixture (`RackTestSupport.h:215-245`, shared with `RackMacrosTest`) calls
  `Engine::init(true)` and `audioDev()->stopProcessing()`, so nothing renders in the
  background while the assertions run; `ControlRegistry::setReady(true)` is what makes
  `invoke` answer.
- The test reads no time and no id of its own: the channel comes from
  `underTestChannel()` (the engine's `MixerChannel::id()`), and every count assertion is
  relative to `zones.zoneCount()` captured at the start.

**3. The fix is at the cause and complete: every caller and sibling of what I changed was checked.**

- The cause was two things in one command: the conversion (`toInt(0)`, which cannot tell an
  out-of-int number from a missing key) and the schema that declared the property
  unbounded. Both are fixed (`ControlCommandsRackZones.cpp:126-127`, `:146-152`).
- `chainArg` now has exactly one definition (`src/core/ControlRackSupport.cpp:101-113`) and
  one declaration (`include/ControlRackSupport.h:60-68`); its two existing callers
  (`ControlCommandsRack.cpp:262` and `:334`) and the new one
  (`ControlCommandsRackZones.cpp:147`) all resolve to it. Its body is the code those two
  callers were already running, moved — so their results cannot have changed, and `RackTest`
  (which drives both) passes: `logs/test-3-green-family.log` EXIT=0.
- `zoneFromArgs` had one caller and it was updated in the same commit; it no longer reads
  `chain` at all, so no future caller can reintroduce the narrowing through it.
- Every target that includes the changed header was rebuilt: `zene`, `RackZonesTest`,
  `RackMacrosTest` (`logs/build-2-green.log` EXIT=0); `RackMacrosTest.cpp` is the only test
  source outside the library that includes `ControlRackSupport.h`.

**4. No collateral damage.**

- Old projects and saved data: the load path was not touched. `RackZones::loadSettings`
  reads `chain` with `QString::toInt(&converted)` and drops the zone when that fails
  (`src/core/RackZones.cpp:54-59`, `:254`), so a saved zone loads exactly as before and a
  malformed attribute was already discarded, never narrowed.
- The only value the new schema bound rejects is one that is not an `int` at all; every
  legal index (including negatives, which the rack check then refuses with the unchanged
  message) still reaches the handler. `RackZonesTest::theZoneSurfaceAddsResolvesAndUndoes`
  (chain 9 → `invalid_args` from the handler) passes unchanged in
  `logs/test-5-green-4b.log` (`13 passed, 0 failed`).
- No limit was added: the bound is the int range itself, the range the value has to fit to
  be an index. The rack size is still unbounded (chains are a vector), so no legitimate add
  is refused by count.
- Undo stays one honest step: the refusal returns before `addUndoStep`
  (`ControlCommandsRackZones.cpp:147-151` precedes `:164`), and the test undoes exactly the
  one valid add it made (`REV_UNDO_OR_FAIL`).
- Realtime: no render-path file was touched; `chainArg` reads a `QJsonValue` and returns a
  `bool` — no allocation, no lock, no log, and it runs only on the control thread.
- No command id, description or group changed, so `ControlCommandsSnapshot` does not move.

**5. ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — the verdict is FIXED. The
code that shows it was real before the change is quoted above
(`ControlCommandsRackZones.cpp:65` and `:119` pre-fix, with `integerProperty()` emitting
only `{"type": "integer"}`), and the RED runs show the value being accepted and stored on
chain 0.

**6. Sibling commands in the files I changed.** `ControlCommandsRack.cpp` (local `chainArg`
removed, no behaviour change), `ControlCommandsRackZones.cpp` (the fix) and
`ControlRackSupport.cpp/.h` (the shared helper):

- `rack.add_chain` — args are `channel` only (`src/core/ControlCommandsRack.cpp:145-147`);
  its `chain` field is a RESULT (`:150`). No chain is read; not affected.
- `rack.get_state` — args `channel` only (`:110-112`), read-only. Not affected.
- `rack.remove_chain` — already `integerProperty(INT_MIN, INT_MAX)` (`:246-247`) plus
  `chainArg` (`:262-266`); the fix gives it the same function from one shared definition.
  Behaviour unchanged, `RackTest` passes.
- `rack.set_selected` (same shape, not in the ASK list) — `:317-318` and `:334-338`, same
  shared `chainArg`. Unchanged.
- `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`, `rack.layers` — address a layer
  by its `layer-<n>` id, not by a numeric chain; no integer chain is read
  (`src/core/ControlCommandsRackLayers.cpp`).
- `rack.layer_zone_add` — the zone's chain comes from `idToIndex(layerText, "layer-")`
  (`src/core/ControlCommandsRackLayers.cpp:295-296`), a string id, so there is no double to
  narrow; `rack.layer_zone_remove` takes a `zone-<n>` id. Not affected.
- `rack.macro_add`, `rack.macro_remove`, `rack.macro_set` — `macro` id plus a value
  (`src/core/ControlCommandsRackMacros.cpp:112-116`, `:191-194`, `:449-453`); no chain.
- `rack.macro_set_pair` — `x_macro`/`y_macro` ids plus values
  (`src/core/ControlCommandsRackMacroPair.cpp:141-169`); no chain.
- `rack.macro_target_add` — the one other command that takes a numeric `chain`: it already
  bounds it to the int range (`src/core/ControlCommandsRackMacros.cpp:260-261`) and reads it
  exactly through `intArg` (`:290-295`), refusing with the same wording. Consistent with
  this fix; not changed.
- `rack.macro_target_remove` — a `target` index, already int-bounded (`:362-363`); no chain.
- `rack.zone_remove`, `rack.zone_resolve` — `zone` id / `key`+`velocity` (schema-bounded);
  no chain is read. Not affected.

## Other findings

- Same class, not fixed here (different command family, out of this finding's
  scope): nothing else in the rack.* group narrows a chain — `rack.layer_zone_add`
  takes `layer` as a `layer-<n>` string (`src/core/ControlCommandsRackLayers.cpp:295`)
  and `plugin.load`'s chain is schema-bounded to `0..64`
  (`src/core/ControlCommandsPlugin.cpp:288`).
