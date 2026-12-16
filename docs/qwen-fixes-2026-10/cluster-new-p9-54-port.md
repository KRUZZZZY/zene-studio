FIXED

# Cluster new-p9-54-port — an oversized chain index could silently become chain 0

Verdict: **FIXED** (port). `rack.zone_add` read `chain` with
`QJsonValue::toInt(0)` under an unbounded `integerProperty()` schema, so a wire
value of `2147483648` passed argument validation and narrowed to `0` — a real
chain of every rack — and the zone was stored on chain 0 with `ok`.

This is a port of the accepted fix on `bugs/qwen-new-p9-54`
(`21c12d0189 fix(rack): refuse an out-of-int chain index in rack.zone_add instead
of narrowing it to chain 0 (cluster new-p9-54)`, seen in this repo's history via
`git log --all --oneline --grep=p9-54`). The four product files in this port
produce exactly the same diff hunks as that commit
(`include/ControlRackSupport.h`, `src/core/ControlCommandsRack.cpp`,
`src/core/ControlCommandsRackZones.cpp`, `src/core/ControlRackSupport.cpp`).

The one deliberate port difference is the test's placement. In this tree
`tests/src/core/RackZonesTest.cpp` is already a long fixture, and the train
repair commit `ee6276e603` ("Move the oversized-chain rack zone test definition
to a registered header to keep the fixture under the file-length ratchet",
also in this repo's history) moved this very test's definition out of it. The
port therefore declares the slot in `RackZonesTest.cpp:218`, defines it in the
new registered header `tests/src/core/RackZonesTestSupport.h:13`, and includes
that header at `tests/src/core/RackZonesTest.cpp:672` — the same split the
train repair made, so this port does not re-inline the definition and collide
with that repair. The header is registered in `tests/fork-sources.txt:3081`
and `tests/all-sources.txt:3297`.

## The bug in this tree (before the fix, base `be86a89e2`)

- `src/core/ControlCommandsRackZones.cpp:67` (before):
  `zone.chain = args.value(QStringLiteral("chain")).toInt(0);`
- `src/core/ControlCommandsRackZones.cpp:121` (before):
  `{QStringLiteral("chain"), integerProperty()}` — unbounded. `integerProperty()`
  emits only `{"type": "integer"}` (`src/core/ControlVocabulary.cpp:85-88`), and
  the schema integer test is only "a double whose floor is itself"
  (`src/core/ControlSchema.cpp:50-52`), so `2147483648` is a valid "integer" to
  validation. `ControlRegistry::invoke` validates at
  `src/core/ControlRegistry.cpp:255` (`validateArgs`) before dispatch, then
  `QJsonValue::toInt(0)` answers its default `0` for a number outside the int
  range (Qt docs: `toInt` returns the default when the value is not a whole
  number in range — read via `qt_documentation_read` on `qjsonvalue.html`
  symbol `toInt` this session).
- The two siblings that take a numeric chain already did both halves:
  `rack.remove_chain` bounds `chain` to the int range
  (`src/core/ControlCommandsRack.cpp:246`) and reads it through the exact
  `chainArg` (`src/core/ControlCommandsRack.cpp:262`); `rack.set_selected`
  likewise (`:317` and `:334`). `rack.zone_add` was the one path in the group
  that did neither.

## The fix (file:line after the change)

- `include/ControlRackSupport.h:68` — `chainArg()` declared `LMMS_EXPORT` as the
  group's one exact chain read, with the reason written down (toInt's default
  is 0, and 0 is a real chain).
- `src/core/ControlRackSupport.cpp:101` — its single definition, moved unchanged
  from `ControlCommandsRack.cpp`'s anonymous namespace, so the zone half and
  the two siblings cannot drift apart. (`<cmath>`/`<limits>` moved with it;
  `ControlCommandsRack.cpp` no longer includes `<cmath>`.)
- `src/core/ControlCommandsRackZones.cpp:143-152` — the handler reads the chain
  through `chainArg` and refuses anything that is not an int with the siblings'
  own wording, `InvalidArgs` / `'chain' must fit the supported integer range`.
- `src/core/ControlCommandsRackZones.cpp:126-127` — the schema now bounds
  `chain` to `std::numeric_limits<int>::lowest()..max()`, exactly as its two
  siblings do, so the wire contract matches what the handler can represent and
  an out-of-int value is refused in `validateArgs` before the handler runs.
- `src/core/ControlCommandsRackZones.cpp:65-72` — `zoneFromArgs(args, chain)`
  no longer reads `chain` itself; the one caller passes the checked index.

## Regression test

`tests/src/core/RackZonesTest.cpp:218` (declaration),
`tests/src/core/RackZonesTestSupport.h:13` (definition) —
`RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed`, in the existing
file for this area, driven through `revtest::run()` ->
`ControlRegistry::invoke`, i.e. the same schema-then-handler path a socket
caller takes.

Test matrix:

- Normal path: `chain: 1` (`kDrivenChain`) still stores the zone, and
  `zone_state.chain` reads back the chain the caller named.
- Failure: `chain: 2147483648` (2^31) and `chain: -2147483649` are refused with
  `ControlErrorKind::InvalidArgs`, and `zoneCount()` is unchanged.
- Exhaustion: `chain: 2147483647`, the largest index that still IS an int, is
  refused for the honest reason (not a chain of this rack), zone list unchanged.
- Reconfiguration / undo: the three refusals record no step — one
  `control.undo` afterwards removes exactly the zone the valid add created.
- Sibling consistency: `rack.remove_chain` / `rack.set_selected` are driven by
  `RackTest` in the same `ctest -R` family (passes, below).
- Audio thread: none exercised; `rack.zone_add` is a control-thread handler,
  `chainArg` reads a `QJsonValue` and returns a `bool` (no allocation, lock,
  log or signal added; no render path touched).
- Platforms: standard C++ (`<limits>`, `<cmath>`) and one existing Qt type; no
  Qt-6-only API, no new dependency.

No skip, no `QEXPECT_FAIL`: every case runs unconditionally.

## Commands and exit codes

Worktree: `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-54-port`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs`.
`ctest` commands were run from `build/tests`.

| Check | Exact command | Exit | Result |
|---|---|---:|---|
| RED build (test present, product unfixed) | `cmake --build build --target RackZonesTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/build-1.log 2>&1; echo EXIT=$?` | 0 | Built `RackZonesTest`. |
| **RED** | `ctest -R '^RackZonesTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-1.log 2>&1; echo EXIT=$?` | **8** | `FAIL! : RackZonesTest::anOversizedChainIndexIsRefusedNotNarrowed() '!above.ok' returned FALSE. (chain 2147483648 was accepted instead of refused)` at `RackZonesTestSupport.h(24)`; `Totals: 13 passed, 3 failed`. The other two failures are the bug's fallout (zone on chain 0 wins first-match). |
| GREEN build (header changed, so `zene` rebuilt too) | `cmake --build build --target zene RackZonesTest RackMacrosTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/build-2.log 2>&1; echo EXIT=$?` | 0 | Built. |
| **GREEN** | `ctest -R '^RackZonesTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-2.log 2>&1; echo EXIT=$?` | **0** | `RackZonesTest` passed, 1/1. |
| Family build | `cmake --build build --target RackTest RackZoneRoutingTest RackZoneFeedRunTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/build-3.log 2>&1; echo EXIT=$?` | 0 | Built the rest of the family. |
| Family test | `ctest -R '^(RackZonesTest\|RackMacrosTest\|RackTest\|RackZoneRoutingTest\|RackZoneFeedRunTest)$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-3.log 2>&1; echo EXIT=$?` | **0** | 5/5 passed: `RackZoneFeedRunTest` (#54), `RackMacrosTest` (#235), `RackTest` (#236), `RackZonesTest` (#237), `RackZoneRoutingTest` (#238). |
| 4b: save product diff | `git diff -- include/ControlRackSupport.h src/core/ControlCommandsRack.cpp src/core/ControlCommandsRackZones.cpp src/core/ControlRackSupport.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/fix.patch; echo EXIT=$?` | 0 | 152 lines, product files only. |
| 4b: reverse | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/fix.patch; echo EXIT=$?` | 0 | Product fix removed, test kept. |
| 4b: rebuild without fix | `cmake --build build --target zene RackZonesTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/build-4.log 2>&1; echo EXIT=$?` | 0 | Built. |
| **4b RED** | `ctest -R '^RackZonesTest$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-4.log 2>&1; echo EXIT=$?` | **8** | Same oversized-chain FAIL, `Totals: 13 passed, 3 failed`. |
| 4b: reapply | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/fix.patch; echo EXIT=$?` | 0 | Fix restored. |
| 4b: rebuild with fix | `cmake --build build --target zene RackZonesTest RackMacrosTest RackTest RackZoneRoutingTest RackZoneFeedRunTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/build-5.log 2>&1; echo EXIT=$?` | 0 | Built. |
| **4b GREEN** | `ctest -R '^(RackZonesTest\|RackMacrosTest\|RackTest\|RackZoneRoutingTest\|RackZoneFeedRunTest)$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-5.log 2>&1; echo EXIT=$?` | **0** | 5/5 passed again on the reapplied build. |
| Snapshot canary | `ctest -R '^ControlCommandsSnapshot$' --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/test-6.log 2>&1; echo EXIT=$?` | **0** | Passed — no command id added/removed, so the snapshot's id surface does not move. |
| Gates, first run (new header still untracked, so the `git ls-files` recipe in `tests/all-sources.txt`'s header could not derive it) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-54-port > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/gate-1.log 2>&1; echo EXIT=$?` | 1 | `fork-sources` and `all-sources-reproduce` FAIL with the single missing derived path `tests/src/core/RackZonesTestSupport.h` (`build/feature-check/fork-sources.log`). |
| Stage the changed files | `git add include/ControlRackSupport.h src/core/ControlRackSupport.cpp src/core/ControlCommandsRack.cpp src/core/ControlCommandsRackZones.cpp tests/src/core/RackZonesTest.cpp tests/src/core/RackZonesTestSupport.h tests/fork-sources.txt tests/all-sources.txt; echo EXIT=$?` | 0 | Header now in the index, so `git ls-files` derives it. |
| Gates, staged | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p9-54-port > /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-54-port.r2/logs/gate-2.log 2>&1; echo EXIT=$?` | **0** | `RESULT: PASS` — fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures all PASS; complexity and file-length "no new item in your files". |

Registration: `tests/src/core/RackZonesTestSupport.h` is a new test file, added
to `tests/fork-sources.txt:3081` and `tests/all-sources.txt:3297` in the same
commit (both files end with a newline). The four product files and
`tests/src/core/RackZonesTest.cpp` were already registered, so no
`tests/upstream-modifications.txt` edit is needed (gate PASS above).

## No collateral damage

- In-range values behave exactly as before. The new schema minimum is `INT_MIN`,
  so a negative index such as `-1` or `9` still passes the schema and is
  refused by `isValidRackZone` with the unchanged message
  `'chain' N is not a chain of this rack (0..M)`; the existing
  `RackZonesTest::theZoneSurfaceAddsResolvesAndUndoes` (chain 9 ->
  `invalid_args` from the handler) passes in `test-2`/`test-3`/`test-5`, which
  proves the schema bound did not swallow that path.
- The project-load path is untouched and was already exact:
  `RackZones::readIntAttribute` reads with `QString::toInt(&converted)` and
  reports conversion failure (`src/core/RackZones.cpp:54-59`), so a non-int
  saved attribute is dropped, never narrowed. Old projects load as before.
- `chainArg`'s behaviour is byte-for-byte the code already running for
  `rack.remove_chain` and `rack.set_selected`; the move changes no result for
  them (`RackTest` in the family passes, `test-5`).
- Undo: the refusal is returned before `addUndoStep`, so a refused add records
  no step and leaves no state. The test proves it — one `control.undo` after a
  valid add takes that add back and nothing else.
- Realtime: nothing runs on the audio thread. `rack.zone_add` is a
  control-thread handler; no render path was touched. (Local TSan does not run
  on this box; this is by construction — the change adds no shared state.)
- No command was added, renamed or re-described (ids unchanged), so the
  `ControlCommandsSnapshot` canary does not move (`test-6`, EXIT=0).

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with
  it (exit codes).** RED before the fix: `test-1.log` EXIT=8
  (`'!above.ok' returned FALSE. (chain 2147483648 was accepted instead of
  refused)`). GREEN with the fix: `test-2.log` EXIT=0. 4b replay: product patch
  reversed (`git apply -R .../logs/fix.patch` EXIT=0), rebuild EXIT=0,
  `test-4.log` EXIT=8 (same FAIL); patch reapplied (`git apply` EXIT=0),
  rebuild EXIT=0, `test-5.log` EXIT=0 (family 5/5).
- **The test is deterministic: no wall-clock timing, sleeps or races (name the
  seam or injected values it uses).** The test injects exact wire values
  (`QJsonValue(2147483648.0)`, `QJsonValue(-2147483649.0)`,
  `QJsonValue(2147483647.0)`, plus the normal `kDrivenChain`) through
  `revtest::run()` -> `ControlRegistry::invoke` on the in-process fixture
  (`underTestChannel()` / `rackUnderTest()`). No clock, timer, sleep, file or
  network; the outcome depends only on the injected doubles.
- **The fix is at the cause and complete: every caller and sibling of what you
  changed was checked and stays consistent.** In the rack group:
  `rack.remove_chain` (`src/core/ControlCommandsRack.cpp:246` bound, `:262`
  `chainArg`) and `rack.set_selected` (`:317` bound, `:334` `chainArg`) already
  bound to the int range and now call the one shared `chainArg`
  (`src/core/ControlRackSupport.cpp:101`); `rack.macro_target_add` bounds both
  `chain` and `effect` to the int range and reads them with the exact `intArg`
  (`src/core/ControlCommandsRackMacros.cpp:260-263`, `:290-294`);
  `rack.layer_zone_add` takes `layer` as a `layer-<n>` string, not a number
  (`src/core/ControlCommandsRackLayers.cpp:329`). Outside the group, the other
  chain-index entry points are schema-bounded to `0..64`:
  `plugin.load` (`src/core/ControlCommandsPlugin.cpp:288`, via
  `resolveDeviceChain`) and device-copy `to_chain`
  (`src/core/ControlCommandsDeviceCopy.cpp:566` and `:575`). `zoneFromArgs`
  has exactly one caller, updated with it.
- **No collateral damage: old projects and saved data still load as before, and
  any limit or check you added does not hit other callers that legitimately
  exceed it.** The limit added is the full int range — the widest range the
  handler's `int` can represent, and the same bound its two siblings already
  publish — so no legitimate caller is refused earlier than the handler could
  have represented it anyway; every in-range but nonexistent chain (9, -1,
  2147483647) is still refused by the pre-existing `isValidRackZone` path with
  its unchanged message. Saved data: the load path
  (`src/core/RackZones.cpp:54-59`) is untouched and already exact. Undo stays
  one honest step (refusals record none; the valid add records one — proven in
  the test). The family (`test-5`, EXIT=0) and the snapshot canary (`test-6`,
  EXIT=0) pass unchanged.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or
  the intended contract that shows it.** Not applicable — verdict is FIXED.
  The bug was live on this branch at base `be86a89e2`:
  `src/core/ControlCommandsRackZones.cpp:67` `toInt(0)` under the unbounded
  schema at `:121` (see RED `test-1.log` EXIT=8).
- **Sibling commands in the command files you changed — confirm each is
  consistent with your fix (or say why it is not affected).** Answered for the
  exact list `submit_check.py` printed (`submit-1.log`): `rack.add_chain`,
  `rack.get_state`, `rack.layer_add`, `rack.layer_remove`, `rack.layer_set`,
  `rack.layer_zone_add`, `rack.layer_zone_remove`, `rack.layer_zone_set`,
  `rack.layers`, `rack.macro_add`, `rack.macro_remove`, `rack.macro_set`,
  `rack.macro_set_pair`, `rack.macro_target_add`, `rack.macro_target_remove`.
  Checked against the committed snapshot's arg schemas
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json`, parsed this
  session): among those fifteen, only `rack.macro_target_add` takes a numeric
  `chain` at all, and it already bounds `chain`/`effect` to the full int range
  and reads them with the exact `intArg`
  (`src/core/ControlCommandsRackMacros.cpp:260-263`, `:290-294`) — consistent,
  untouched. `rack.add_chain` and `rack.get_state` take only `channel`;
  `rack.macro_add`, `rack.macro_remove`, `rack.macro_set`,
  `rack.macro_set_pair` and `rack.macro_target_remove` take channel/macro ids
  and values, no chain; the layer verbs (`rack.layer_add`, `rack.layer_remove`,
  `rack.layer_set`, `rack.layers`, `rack.layer_zone_add`,
  `rack.layer_zone_remove`, `rack.layer_zone_set`) take `target`/`layer`/
  `zone` string ids and bounded key/velocity ranges, no numeric chain — all
  unaffected. The other numeric-chain verbs in the same files,
  `rack.remove_chain` and `rack.set_selected`, already bound `chain` to the
  int range and now share the moved exact `chainArg` with `rack.zone_add`
  (`src/core/ControlCommandsRack.cpp:246/:262` and `:317/:334`).

## Other findings

- None in scope. (For the record: `resolveDeviceChain`
  (`src/core/ControlDevicePlacement.cpp:38-41`) also reads `chain` with
  `toInt(0)`, but every command reaching it declares a bounded schema —
  `plugin.load` `0..64` at `src/core/ControlCommandsPlugin.cpp:288` and
  device-copy `to_chain` `0..64` — so an out-of-int value is refused by
  `validateArgs` before that read, and a missing key legitimately defaults to
  chain 0 there. Left untouched: it is a different command family and changing
  its missing-key default would be a behaviour change outside this finding.)

## Files committed

- `include/ControlRackSupport.h`, `src/core/ControlRackSupport.cpp` — the
  group's one exact `chainArg`.
- `src/core/ControlCommandsRack.cpp` — local copy removed (now the shared one).
- `src/core/ControlCommandsRackZones.cpp` — bounded schema + exact read in
  `rack.zone_add`.
- `tests/src/core/RackZonesTest.cpp` — slot declaration + include of the split
  header.
- `tests/src/core/RackZonesTestSupport.h` (new) — the regression test
  definition, split out to keep the fixture under the file-length ratchet (the
  same split as train repair `ee6276e603`).
- `tests/fork-sources.txt`, `tests/all-sources.txt` — register the new header.
- `docs/qwen-fixes-2026-10/cluster-new-p9-54-port.md` — this report.
