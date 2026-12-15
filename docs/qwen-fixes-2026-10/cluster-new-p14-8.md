FIXED

# Cluster new-p14-8: `automation.move_point` succeeds as a no-op and adds an undo step

Round 2. Round 1 (`712fbdc7d4`) refused a call with no destination and skipped journalling when the
destination was the point's own tick holding the value the reply reports. The review found one case
still open: a same-tick destination whose requested double **rounds onto the stored float** was
treated as a change and journalled, so the same node was rewritten and an undo step created. Commit
`16014ff209` (qa-fix, already on this branch) closes it; this round verifies that correction end to
end with a fresh product reversal, keeps it unchanged, and adds only the explanatory comment in the
product file. Branch `bugs/qwen-new-p14-8`, base `8e48d6bd35`. Logs:
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-8.r2/logs/`.

## Evidence: REAL at the base

- `src/core/ControlCommandsAutomationTools.cpp` at the base: `toSong` defaults to `songTicks`
  (`:185`) and `value` to `scaledValue(old)` (`:194`), so a call without a destination resolves to
  the point's own tick and the value it already holds.
- The handler then ran `clip->addJournalCheckPoint()` unconditionally (`:200`) and rewrote the node
  (`:201-202`), returning success with a `__transaction` (`:205`). Nothing compared the resolved
  destination with the point's place.
- Both fields are optional: the schema inserts `new_ticks` and `new_value` (`:300-301`) and the
  required list is `{track, parameter, ticks}` (`:304`).
- `ProjectJournal::addJournalCheckPoint(JournallingObject*)` serialises the object and pushes one
  step with no equality check (`src/core/ProjectJournal.cpp:260-279`), so the no-op call cost the
  next `control.undo` / Ctrl+Z.
- The registry already treats "no journal step and no `__transaction`" as "changed nothing" and
  records nothing for it (`src/core/ControlRegistry.cpp:322-333`, used at `:564-565`); the handler
  was defeating that rule by journalling anyway.
- Round 1's gap, and the case the review sent back: comparing only the reported double missed a
  request that converts to the stored float. With that predicate and the new regression, ctest
  failed on the same node: `undoDepth() actual 1, expected 0`
  (`tests/src/core/AutomationWriteToEndTest.cpp:326`, `test-2-red.log`, EXIT 8 below).
- Sibling precedents: `automation.trim_set` answers a value the control already has without a step
  (`src/core/ControlCommandsAutomationTools.cpp:109`), and a handler-level "at least one of" refusal
  is house style (`src/core/ControlCommandsDrumRack.cpp:363-366`).

## Fix (current tree, `src/core/ControlCommandsAutomationTools.cpp`)

- `:173-179` `asksForAMove`: a call that names neither `new_ticks` nor `new_value` asks for no move
  and is refused with `InvalidArgs`, "give at least one of 'new_ticks' or 'new_value'".
- `:196-208` `destinationOf` resolves the destination once; `:206` is the round-2 predicate:
  `asked.unchanged = asked.to == ticks && (asked.value == present || asked.inValue == old);`
  - `asked.value == present` - the request reports the value the point already holds;
  - `asked.inValue == old` - the request converts to the float the time map already stores, i.e. a
    requested value that rounds onto the existing one rewrites the identical node.
- `:220-257` `movePoint`: an `unchanged` call returns the normal reply (`moveReply`, `:212-218`)
  with no journal checkpoint, no rewrite and no `__transaction` (`:247`), so `changedNothing`
  records nothing; a real move keeps exactly one checkpoint (`:251`) and one transaction record
  (`:255`).
- `:352` the command's description states both rules.
- Reversibility contract unchanged: `automation.move_point` stays `TrueInverse` with the
  "AutomationClip journal checkpoint" mechanism (`src/core/ControlReversibilityTableDevices.cpp:212`);
  a real move still leaves exactly that step.
- CCN (`lizard -l cpp --csv src/core/ControlCommandsAutomationTools.cpp`): `movePoint` 10,
  `asksForAMove` 3, `destinationOf` 4, `moveReply` 1 - every function at or under the 10 target, and
  the complexity gate reports no new item in this file.
- Nothing else in the product changed this round: the diff against `16014ff209` is the doc comment on
  `MoveDestination` / `destinationOf` (`:181-187`) that states both limbs of the predicate.

## Regression tests (`tests/src/core/AutomationWriteToEndTest.cpp`)

- `:76-88` helper `clipWithOnePointAtSongTick400`: a clip at song tick 384 with one point at song
  tick 400 (local tick 16) carrying a Bend curve.
- `:245` `movePointWithoutADestinationIsRefusedAndRecordsNothing`: only `ticks` -> refused
  `InvalidArgs`, journal depth unchanged, point untouched.
- `:273` `movePointOntoThePointsOwnPlaceTakesNoUndoStep`: `new_ticks` == `ticks`, no `new_value` ->
  success, no journal step, no transaction record, point intact; then a real move (448, value 0.5)
  -> exactly one step, and `control.undo` puts the point back at local 16.
- `:309` `movePointWithValueRoundingToExistingValueTakesNoUndoStep` (the round-2 case): takes
  `present = scaledValue(stored)` and requests `present + 1e-9`, asserts in the test that
  `requested != present` and that `inverseScaledValue(float(requested)) == stored`, calls
  `automation.move_point` with `ticks` 400 and that `new_value`, and requires success, the stored
  value untouched, and the undo depth unchanged.

## Test matrix

| Path | Covered by |
| --- | --- |
| normal move | `movePointOntoThePointsOwnPlaceTakesNoUndoStep` (one step, undo reverses it) plus the existing `movePointTakesSongTicksOnAClipThatStartsLater`, `movePointKeepsTheCurveAndBendOfThePointItMoves`, `movePointRefusesADestinationAnotherPointAlreadyHolds`, which still pass |
| failure (no destination) | `movePointWithoutADestinationIsRefusedAndRecordsNothing`: `InvalidArgs`, nothing journalled, point intact |
| edge: destination equals the point's place | `movePointOntoThePointsOwnPlaceTakesNoUndoStep` (same reported value) and `movePointWithValueRoundingToExistingValueTakesNoUndoStep` (request rounds onto the stored float): success, no step, no transaction record |
| exhaustion | not applicable: the change adds no allocation, buffer, cap or queue, and a no-change call now touches neither the journal nor the transaction history |
| audio thread | not reached: the code is a control-command handler on the UI/control thread (`ControlRegistry::dispatch` -> `runOnUiThread`); no process/render/play function is touched and the diff adds no allocation, lock, I/O or signal |
| supported platforms | no new API: `QJsonObject::contains`, a braced aggregate struct and float comparisons in Qt 5 and Qt 6 alike; no platform code, no POSIX paths. Built and tested with this tree's Qt 6.12 / MinSizeRel configuration |

## Commands and exit codes

`<logs>` = `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-8.r2/logs`. Builds used
`CCACHE_TEMPDIR=<r2>/ccache-tmp`.

| Step | Command | EXIT | Log | Result |
| --- | --- | --- | --- | --- |
| build (with fix) | `cmake --build build --target zene AutomationWriteToEndTest -j4` | 0 | build-1-green.log | compiles the handler, relinks `zene` and the test |
| test (with fix) | `cd build/tests && ctest -R '^AutomationWriteToEndTest$' -V` | **0** | test-1-green.log | `Totals: 8 passed, 0 failed, 0 skipped` |
| save fix | `git diff 8e48d6bd35 -- src/core/ControlCommandsAutomationTools.cpp > <logs>/fix.patch` | 0 | fix.patch | 104 lines: both product commits' changes to the file |
| reverse | `git apply -R <logs>/fix.patch` | 0 | | the product file back to the base handler |
| RED build | `cmake --build build --target AutomationWriteToEndTest -j4` | 0 | build-2-red.log | compiles the base handler |
| RED test | `cd build/tests && ctest -R '^AutomationWriteToEndTest$' --output-on-failure` | **8** | test-2-red.log | 5 passed, 3 failed: `movePointWithoutADestinationIsRefusedAndRecordsNothing` (`:261`, `!neither.ok`), `movePointOntoThePointsOwnPlaceTakesNoUndoStep` (`:292`, undoDepth 1 vs 0), `movePointWithValueRoundingToExistingValueTakesNoUndoStep` (`:326`, undoDepth 1 vs 0) |
| restore | `git apply <logs>/fix.patch` | 0 | | |
| GREEN build | `cmake --build build --target zene AutomationWriteToEndTest -j4` | 0 | build-3-green.log | |
| GREEN test | `cd build/tests && ctest -R '^AutomationWriteToEndTest$' -V` | **0** | test-3-green.log | `Totals: 8 passed, 0 failed, 0 skipped` |
| family | `cd build/tests && ctest -R 'AutomationWriteToEndTest|AutomationLanesTest|AutomationLaneChildrenTest|ControlAutomationModesTest|AutomationEditorEditingTest' --output-on-failure` | **0** | test-4-family.log | `100% tests passed out of 5` (ControlAutomationModes 1.11 s, AutomationLanes 1.41 s, AutomationLaneChildren 1.78 s, AutomationWriteToEnd 1.40 s, AutomationEditorEditing 23.05 s) |
| gates | `FEATURE_CHECK_LOG_DIR=<logs>/gates python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | **0** | gates-1.log | fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length all PASS; `RESULT: PASS` |
| status | `git status --porcelain --untracked-files=all` | 0 | | nothing untracked in this session; only the committed files below |

Round 1's proof, for the record (`new-p14-8.r1/logs`): `test-12-red-final.log` EXIT 8,
`test-13-green-final.log` EXIT 0, `test-14-family-final.log` EXIT 0, `gates-3.log` EXIT 0.

## Callers and siblings

- `src/gui/editors/AutomationPointEdit.cpp:71-82` (`moveByCommand`) always sends both `new_ticks`
  and `new_value`, computed as `model->scaledValue(toValue)`; the editor's arrow keys and drags, and
  the item list (`src/gui/editors/ItemListAutomationSource.cpp:28`), go through it.
  `AutomationEditorEditingTest` (the GUI driver over that path) passes in `test-4-family.log`.
- Test callers all send a destination: `AutomationWriteToEndTest.cpp:211`,
  `AutomationLanesTest.cpp:618/653/682`, `AutomationLaneChildrenTest.cpp:473`,
  `ControlAutomationModesTest.cpp:302-315`.
- A repo-wide search for `automation.move_point` (fff grep over `src/`, `tests/`, `tools/`) finds no
  caller that sends only `ticks`, so the refusal removes no working call.
- The other 22 `automation.*` commands are untouched: the helpers are file-local and called only by
  `movePoint`, and no shared function changed signature or behaviour. The ones with a "value it
  already has" path were read: `trim_set` already guards it (`:109`); `set_curve`
  (`src/core/ControlCommandsAutomationLanes.cpp:220`) and `lanes_set_collapsed` (`:249-252`) do not -
  separate defects, listed under Other findings, not changed here.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Yes, on the
  final tree. Reverted (`git apply -R fix.patch` EXIT 0), build EXIT 0 (`build-2-red.log`), ctest
  **EXIT 8** with three failures (`test-2-red.log`): `:261` (`!neither.ok`), `:292` (undoDepth 1 vs
  0) and `:326` (undoDepth 1 vs 0 - the round-2 rounding case). Restored (`git apply fix.patch` EXIT
  0), build EXIT 0 (`build-3-green.log`), ctest **EXIT 0**, `Totals: 8 passed, 0 failed`
  (`test-3-green.log`).
- **The test is deterministic.** No clock, sleep, timer, thread or wait. Every case measures
  `Engine::projectJournal()->undoDepth()` and (in `:273`) `ControlRegistry::transactionCount()`
  before and after one synchronous in-process command call, with fixed ticks (clip at song tick 384,
  point at 400 = local 16, destination 448 = local 64) and a fixed value (0.5). The rounding case
  derives its input from the model (`requested = scaledValue(stored) + 1e-9`) and asserts in the test
  itself that the request is different as a double and converts back to the stored float, so it
  cannot silently stop testing the rounding path. The journal and the registry are the product's own
  seams.
- **The fix is at the cause and complete.** The cause is in the handler: it resolved a default
  destination and journalled and rewrote without asking whether anything changed. The predicate now
  covers both representations of "already there" - the reported value and the stored float - and
  nothing real is skipped: with `to == ticks` and `inValue == old`, `putMovedNode` (`:135-147`)
  keeps the source's out value whenever the node's in and out differ and copies its curve, bend and
  locked tangents, so the rewrite would reproduce the identical node. Every caller and sibling was
  checked (section above); the family ctests pass in `test-4-family.log`.
- **No collateral damage.** No serialisation, schema or reversibility-table change: both destination
  fields stay optional, so `tools/mcp-zene-control/zene_control/commands_snapshot.json`'s schema
  still matches, and old projects load as before (`AutomationClip::saveSettings` / `loadSettings` are
  not touched). The refusal only rejects the call the finding describes (no destination at all); a
  real move keeps its one step, reply shape, range check, occupied-tick refusal and NaN refusal, all
  still exercised by the passing family tests. The `unchanged` predicate can only skip a call whose
  destination is the point's own tick and whose stored float is already the point's: a requested
  value that differs in the stored domain still journals and moves.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the defect
  reproduces at the base with the product change reverted (`test-2-red.log`, EXIT 8).
- **Sibling commands in the command file I changed** (`automation.add_point`, `automation.add_trim`,
  `automation.clear`, `automation.draw_shape`, `automation.editor_mode`, `automation.get_state`,
  `automation.lane_add`, `automation.lanes_set_collapsed`, `automation.last_touched`,
  `automation.latency_compensation`, `automation.mode_set`, `automation.ramp_get`,
  `automation.ramp_set`, `automation.record_mode_set`, `automation.remove_point`,
  `automation.set_curve`, `automation.switches`, `automation.thin`, `automation.transform`,
  `automation.trim_get`, `automation.trim_set`, `automation.write_to_end`): none is affected,
  because none goes through `movePoint` or through a helper changed here. `move_point` remains the
  only command whose destination pair is optional with an implicit default, so it was the only one
  that could silently resolve to "no change". `trim_set` already had the no-op guard and is
  unchanged; `get_state` / `trim_get` / `ramp_get` / `last_touched` are reads; the edit commands
  taking explicit arguments (`add_point`, `remove_point`, `clear`, `set_curve`, `draw_shape`, `thin`,
  `transform`, `lane_add`, `add_trim`, `mode_set`, `record_mode_set`, `ramp_set`, `switches`, and
  `write_to_end`, whose value is optional but whose write range is the command's own purpose) are
  unchanged and pass their ctests in `test-4-family.log`.

## Other findings

- `automation.set_curve` journals before writing even when the point already carries the requested
  curve and bend (`src/core/ControlCommandsAutomationLanes.cpp:220`).
- `automation.lanes_set_collapsed` journals unconditionally, including for the value the track
  already has (`src/core/ControlCommandsAutomationLanes.cpp:249-252`).
- `tests/src/core/AutomationLanesTest.cpp` had 491 of the 500 counted code lines at `8e48d6bd35`;
  the next regression for that area needs another file.
- This build tree ships no plugin binaries by default; the automation ctests need
  `cmake --build build --target tripleoscillator` first.
