FIXED

# Cluster new-p14-8: `automation.move_point` succeeds as a no-op and adds an undo step

Finding (Luna patrol, BUG 9): both destination fields are optional, so a call with only the
required `ticks` uses the existing time and value, then still checkpoints and rewrites the point.
Fix asked for: require at least one of `new_ticks` / `new_value`, and skip journalling when the
resolved destination is unchanged.

Branch `bugs/qwen-new-p14-8`, base `8e48d6bd35`. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-8.r1/logs/`.

## Evidence: REAL at the base

- `src/core/ControlCommandsAutomationTools.cpp` at the base: `toSong` defaults to `songTicks`
  (`:185`) and `value` to `scaledValue(old)` (`:194`), so a call without a destination resolves to
  the point's own tick and the value it already holds.
- The handler then ran `clip->addJournalCheckPoint()` unconditionally (`:200`) and rewrote the node
  (`:201-202`), and returned success carrying a `__transaction` (`:205`). Nothing compared the
  resolved destination with the point's place.
- Both fields really are optional: the schema inserts `new_ticks` and `new_value` as properties
  (`:300-301`) and the required list is `{track, parameter, ticks}` (`:304`).
- `ProjectJournal::addJournalCheckPoint(JournallingObject*)` pushes one undo step unconditionally -
  it serialises the object and pushes, with no equality check (`src/core/ProjectJournal.cpp:260-279`)
  - so the no-op call cost the next `control.undo` / Ctrl+Z.
- The registry already treats "no journal step and no `__transaction`" as "changed nothing" and
  records no transaction and no macro step for it (`src/core/ControlRegistry.cpp:322-333`,
  used at `:564-565`). The handler was defeating that rule by journalling anyway.
- Sibling precedent in the same file: `automation.trim_set` answers a value the control already has
  without a step (`src/core/ControlCommandsAutomationTools.cpp:109`, "nothing changed: no undo
  step"). A handler-level "at least one of" refusal is the house pattern too
  (`src/core/ControlCommandsDrumRack.cpp:363-366`).

## Fix (`src/core/ControlCommandsAutomationTools.cpp`)

- `:173-179` `asksForAMove`: a call that names neither `new_ticks` nor `new_value` asks for no move
  and is refused with `InvalidArgs`, "give at least one of 'new_ticks' or 'new_value'".
- `:187-205` `destinationOf`: resolves the destination once. With `new_value` left out the point
  keeps its own in value exactly (no scale round trip to blur it) and the reply reports the value it
  already holds; the call is flagged `unchanged` when the destination is the point's own tick
  holding the value it already has (`:203`).
- `:217-254` `movePoint`: an `unchanged` call returns the normal reply (`moveReply`, `:209-215`)
  with **no** journal checkpoint, **no** node rewrite and **no** `__transaction` (`:244`), so
  `changedNothing` (ControlRegistry.cpp:322) records nothing. A real move keeps exactly one
  checkpoint (`:248`) and one transaction record (`:252`).
- `:341` the command's description now states both rules.
- Reversibility contract unchanged: `automation.move_point` stays `TrueInverse` with the
  "AutomationClip journal checkpoint" mechanism (`src/core/ControlReversibilityTableDevices.cpp:212`);
  a real move still leaves exactly that step.
- CCN (`lizard -l cpp --csv src/core/ControlCommandsAutomationTools.cpp`): `movePoint` 10 (was 8),
  `asksForAMove` 3, `destinationOf` 3, `moveReply` 1 - every function at or under the 10 target, and
  the complexity gate reports no new item in this file.

## Regression test

`tests/src/core/AutomationWriteToEndTest.cpp` (the ctest of the other command in the same product
file; it already had the plugin-directory registration and the `run` / `firstParameter` /
`addressed` / `modelOf` helpers):

- `:76-88` `clipWithOnePointAtSongTick400`: a clip starting at song tick 384 with one point at song
  tick 400 (local tick 16) carrying a Bend curve, so a move has to carry the curve too.
- `:238-269` `movePointWithoutADestinationIsRefusedAndRecordsNothing`: only `ticks` -> refused
  `InvalidArgs`, journal depth unchanged, point untouched.
- `:266-307` `movePointOntoThePointsOwnPlaceTakesNoUndoStep`: `new_ticks` == `ticks` with no
  `new_value` -> success, reply still in song ticks, journal depth and the registry's transaction
  count unchanged, point's stored value and curve as they were; then a real move (448, value 0.5)
  -> exactly one journal step, and `control.undo` puts the point back at local 16.

Why not `tests/src/core/AutomationLanesTest.cpp`, where the other `move_point` cases live: that file
sat at 473 of the 500 code lines the file-length ratchet allows, and the first attempt (both tests
there) failed the gate with `new file over 500 lines: tests/src/core/AutomationLanesTest.cpp (553)`
(`gates-1.log`, EXIT 1). The regression moved to the sibling file rather than trimming unrelated
code there; `AutomationLanesTest.cpp` is back at its committed content.

## Test matrix

| Path | Covered by |
| --- | --- |
| normal move | `movePointOntoThePointsOwnPlaceTakesNoUndoStep` (448/0.5: one step, undo reverses it); the existing `movePointTakesSongTicksOnAClipThatStartsLater`, `movePointKeepsTheCurveAndBendOfThePointItMoves`, `movePointRefusesADestinationAnotherPointAlreadyHolds` still pass |
| failure (no destination) | `movePointWithoutADestinationIsRefusedAndRecordsNothing`: `InvalidArgs`, nothing journalled, point intact |
| unchanged destination | `movePointOntoThePointsOwnPlaceTakesNoUndoStep`: success, no step, no transaction record, no rewrite |
| exhaustion | not applicable: the change adds no allocation, buffer, cap or queue; a no-change call now touches neither the journal nor the transaction history |
| audio thread | not reached: the code is a control-command handler on the UI/control thread (`ControlRegistry::dispatch` -> `runOnUiThread`); no process/render/play function is touched, and the diff adds no allocation, lock, I/O or signal |
| supported platforms | no new API: `QJsonObject::contains` and a braced aggregate struct are Qt 5 and Qt 6; no platform code, no POSIX paths. Built and tested with this tree's Qt 6.12 / MinSizeRel configuration |

## Commands and exit codes

Prerequisite, not a source change: this build tree had no plugin binaries, so every
instrument-parameter case in the automation ctests failed with `Plugin not found` (`test-1-red.log`,
10 failures before any of my changes). Building the plugin target fixed the family for this session:
`CCACHE_TEMPDIR=/tmp/ccache-tmp-new-p14-8 cmake --build build --target tripleoscillator -j4`
-> EXIT 0 (`build-2-plugin.log`).

| Step | Command | EXIT | Log | Result |
| --- | --- | --- | --- | --- |
| save fix | `git diff -- src/core/ControlCommandsAutomationTools.cpp > <logs>/fix.patch` | 0 | fix.patch | 101 lines |
| reverse | `git apply -R <logs>/fix.patch` | 0 | | product file back to the base |
| RED build | `CCACHE_TEMPDIR=/tmp/ccache-tmp-new-p14-8 cmake --build build --target AutomationWriteToEndTest -j4` | 0 | build-9-nofix-final.log | compiles the base handler |
| RED test | `cd build/tests && ctest -R '^AutomationWriteToEndTest$' --output-on-failure` | **8** | test-12-red-final.log | 5 passed, 2 failed: `movePointWithoutADestinationIsRefusedAndRecordsNothing` (`!neither.ok`, :261) and `movePointOntoThePointsOwnPlaceTakesNoUndoStep` (`undoDepth()` actual 1, expected 0, :292) |
| restore | `git apply <logs>/fix.patch` | 0 | | |
| GREEN build | `CCACHE_TEMPDIR=/tmp/ccache-tmp-new-p14-8 cmake --build build --target zene AutomationWriteToEndTest -j4` | 0 | build-10-fixed-final.log | recompiles the handler, relinks `zene` and the test |
| GREEN test | `cd build/tests && ctest -R '^AutomationWriteToEndTest$' -V` | **0** | test-13-green-final.log | `Totals: 7 passed, 0 failed, 0 skipped` |
| family | `cd build/tests && ctest -R 'AutomationWriteToEndTest|AutomationLanesTest|AutomationLaneChildrenTest|ControlAutomationModesTest|AutomationEditorEditingTest' --output-on-failure` | **0** | test-14-family-final.log | `100% tests passed out of 5` (AutomationEditorEditingTest 24 s) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/gates3 python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gates-3.log | fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS; `RESULT: PASS` |

An earlier cycle of the same proof ran with the tests still in `AutomationLanesTest.cpp`
(`build-6-fixed.log`, `test-8-fixed.log` EXIT 0; `build-5-nofix.log`, `test-7-nofix.log` EXIT 8);
it was superseded when the tests moved for the file-length ratchet. The table above is the final
tree and was run after every product edit.

## Callers and siblings

- `src/gui/editors/AutomationPointEdit.cpp:71-82` (`moveByCommand`) always sends both `new_ticks`
  and `new_value`; the automation editor's arrow keys and drags, and the item list
  (`src/gui/editors/ItemListAutomationSource.cpp:28`), go through it. `AutomationEditorEditingTest`
  (the GUI driver over that path) passes in `test-14-family-final.log`.
- Test callers all send a destination: `AutomationWriteToEndTest.cpp:211`,
  `AutomationLanesTest.cpp:618/653/682`, `AutomationLaneChildrenTest.cpp:473`,
  `ControlAutomationModesTest.cpp:302-315`.
- A repo-wide search for `automation.move_point` (fff grep over `src/`, `tests/`, `tools/`) finds no
  caller that sends only `ticks`, so the new refusal removes no working call.
- The other 22 `automation.*` commands are untouched: the three helpers I added are file-local and
  called only by `movePoint`, and no shared function changed signature or behaviour. The ones with a
  "value it already has" path were read: `trim_set` already guards it (`:109`); `set_curve`
  (`src/core/ControlCommandsAutomationLanes.cpp:220`), `write_to_end` and `lanes_set_collapsed`
  (`:251`) do not - separate defects, listed under Other findings, not changed here.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes.
  Reverted: `git apply -R fix.patch` EXIT 0, build EXIT 0 (`build-9-nofix-final.log`), ctest **EXIT
  8** with both new cases failing (`test-12-red-final.log`: :261 and undoDepth 1 vs 0 at :292).
  Restored: `git apply fix.patch` EXIT 0, build EXIT 0 (`build-10-fixed-final.log`), ctest **EXIT 0**,
  `Totals: 7 passed, 0 failed` (`test-13-green-final.log`).
- **The test is deterministic.** No clock, sleep, timer, thread or wait. It measures
  `Engine::projectJournal()->undoDepth()` and `ControlRegistry::transactionCount()` before and after
  one synchronous in-process command call, with fixed ticks (clip at song tick 384, point at 400 =
  local 16, destination 448 = local 64), a fixed value (0.5) and a fixed curve (Bend 0.6). The
  journal and the registry are the product's own seams; nothing is sampled over time.
- **The fix is at the cause and complete.** The cause is in the handler: it resolved a default
  destination and then journalled and rewrote without asking whether anything changed. The fix
  decides "asks for no move" and "asks for the place it already has" in the handler, before the
  checkpoint. Every caller (GUI `moveByCommand`, the tests above) was checked and still passes a real
  destination; every sibling in the family was read; the family ctests (5 targets, 7 QTest cases in
  the changed one) pass in `test-14-family-final.log`.
- **No collateral damage.** No serialisation, schema or reversibility-table change: both destination
  fields stay optional, so `tools/mcp-zene-control/zene_control/commands_snapshot.json`'s schema
  still matches, and old projects load as before (nothing in `AutomationClip::saveSettings` /
  `loadSettings` is touched). The new refusal only rejects the call the finding describes (no
  destination at all); a real move keeps its one step, its reply shape, its range check, its
  occupied-tick refusal and its NaN refusal - all still exercised by the passing family tests.
  The "unchanged" test compares the requested value with the value the point already holds in the
  reported unit, so it can only skip a call that asks for exactly what is already there; a lossy
  scale round trip never causes a skip.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED and the defect
  reproduces at the base with my product change reverted (`test-12-red-final.log`, EXIT 8).
- **Sibling commands in the command file I changed** (`automation.add_point`, `automation.add_trim`,
  `automation.clear`, `automation.draw_shape`, `automation.editor_mode`, `automation.get_state`,
  `automation.lane_add`, `automation.lanes_set_collapsed`, `automation.last_touched`,
  `automation.latency_compensation`, `automation.mode_set`, `automation.ramp_get`,
  `automation.ramp_set`, `automation.record_mode_set`, `automation.remove_point`,
  `automation.set_curve`, `automation.switches`, `automation.thin`, `automation.transform`,
  `automation.trim_get`, `automation.trim_set`, `automation.write_to_end`): none is affected,
  because none of them goes through `movePoint` or through a helper I changed. `move_point` stays the
  only command whose destination pair is optional with an implicit default, so it was the only one
  that could silently resolve to "no change". `trim_set` already had the no-op guard and is
  unchanged; `get_state`/`trim_get`/`ramp_get`/`last_touched` are reads; the edit commands that take
  explicit arguments (`add_point`, `remove_point`, `clear`, `set_curve`, `draw_shape`, `thin`,
  `transform`, `lane_add`, `add_trim`, `mode_set`, `record_mode_set`, `ramp_set`, `switches`, and
  `write_to_end`, whose value is optional but whose write range is the command's own purpose) were
  left exactly as they were. Their ctests pass in `test-14-family-final.log`.

## Other findings

- `automation.set_curve` journals before writing even when the point already carries the requested
  curve and bend (`src/core/ControlCommandsAutomationLanes.cpp:220`).
- `automation.lanes_set_collapsed` journals unconditionally, including for the value the track
  already has (`src/core/ControlCommandsAutomationLanes.cpp:249-252`).
- `tests/src/core/AutomationLanesTest.cpp` has 9 code lines of headroom left under the 500-line
  ratchet (491 of 500 counted code lines at `8e48d6bd35`); the next regression for that area needs
  another file.
- This build tree ships no plugin binaries by default; the automation ctests need
  `cmake --build build --target tripleoscillator` first (10 of `AutomationLanesTest`'s cases failed
  with `Plugin not found` before that build - `test-1-red.log`).
