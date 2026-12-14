FIXED

# Cluster `new-p17-267-port` — Group comp can select a lane across a gap or empty range

Ported bug (`new-p17-267`): `comp.select_group` (`src/core/ControlCommandsCompGroup.cpp`, the
`selectGroup` handler) preflighted only that the lane exists and that `TakeLaneModel` accepts the
segment. It never asked whether clips on that lane cover the requested `[begin, end)` — and the model
cannot answer that, it holds no clip list. A track whose lane starts later than `begin`, or has a gap
inside the range, was comped anyway: the composite then names a lane with no take there, which
`TakeLaneModel::takeAt()` reports as `unresolved` and the engine plays nothing for
(`include/ControlCompSupport.h:84-88`, `src/core/TakeLane.cpp:553`), while the caller is told the
grouped edit succeeded on every named track.

## Verdict: REAL, and fixed at the cause

Evidence in the code (line numbers as of the fix commit's parent, `8e48d6bd35`):

- The old preflight, `git show HEAD:src/core/ControlCommandsCompGroup.cpp:228-239`, is
  `slipAccepted()` + `hasLane() && canSelect()` only. `TakeLaneModel::canSelect()`
  (`src/core/TakeLane.cpp:376-392`) judges the range, the lane's existence and the per-lane span
  budget, and takes no clip list, so coverage was unasked anywhere on this path.
- The same file's sibling already refuses exactly this state: `comp.move_edge` asks `takeReaches()`
  before writing (`src/core/ControlCommandsCompGroup.cpp`, `takeReaches` helper and its call in
  `moveEdge`), with the comment that a boundary move across a gap "left the composite naming a lane
  with no take there - which TakeLaneModel::takeAt() then reports as 'unresolved', and the engine
  plays nothing for". `comp.split_passes` limits its own selection to what the last pass covers for
  the same reason (`src/core/ControlCommandsCompGroup.cpp`, `covered = std::min(loop, ...)`).
- The command's declared contract says the choice is refused when a track cannot take it: "lane
  'lane' supplies [begin, end) on every one … Refused, with nothing changed, when any track cannot
  take it" (`tools/mcp-zene-control/zene_control/commands_snapshot.json`, `comp.select_group`
  description; the same sentence in the handler's registration).

Reproduced before the change: the new regression's first case selects lane 1 over `[0, 384)` on two
tracks whose lane 1 takes are `[192, 384)` and `[0, 384)`; the command returned success
(`errorKind` 0) and painted both composites.

## The fix

`src/core/ControlCommandsCompGroup.cpp`:

- new `uncoveredRefusal()` (lines 219-228): the typed `Refused` answer, naming the track, the lane
  and the range;
- `selectGroup()` builds the `TakeLaneSegment` the group choice asks for (lines 239-243) and, in the
  existing per-track preflight loop **after** the lane/range/span checks (so those refusals keep
  their kind, order and message), refuses with `takeReaches()` when that track's lane does not cover
  every tick (lines 255-258).

The check runs before any `addJournalCheckPoint()`, so a refusal writes nothing and leaves no undo
step; an accepted call still takes one checkpoint per track, folded by the registry into one step
(unchanged). No control command was added, so `ControlCommandsSnapshot` does not move. Nothing on
the render path changed: the handler runs on the control thread, and `takeReaches()` (a vector of
span pairs plus a sort) is the helper `comp.move_edge` already uses there.

## Regression test

`tests/src/core/RecordToolsTest.cpp:138-140` declares
`RecordToolsTest::aGroupedChoiceRefusesWhereATrackHasNoTakeCover`; it is defined in
`tests/src/core/RecordToolsTestParts2.h:27-57` (moved there from `Parts1.h` because the file-length
ratchet counts code lines and the addition put `Parts1.h` at 504 — see the gate log below). Cases:

1. **empty-for-a-track**: snare's lane 1 starts at 192, the group selects `[0, 384)` → `Refused`,
   both composites keep their 2 segments, `control.undo_depth` unchanged; kick, which *could* take
   the choice, is left alone.
2. **gap in the range**: snare gains a take `[0, 100)` beside `[192, 384)` — both ends covered, a
   gap between them → `Refused`, composites unchanged, no undo step.
3. **covered (reconfiguration)**: snare gains `[100, 192)` too, so lane 1 is `[0, 384)` on both
   tracks → accepted, one segment each, exactly ONE undo step for the pair.

Two existing tests of the same group had to name a range their lane actually covers, because the
contract now refuses what they used to rely on; **no assertion was removed or weakened** — each keeps
every assertion and gains one `addTake()` per track so lane 1 covers `[0, 384)`:
`oneCompChoiceOnSeveralTracks` (`tests/src/core/RecordToolsTestParts1.h:102`, takes added at
`:105-106`) and `aGroupedChoiceRecordsEveryTrackItWrote` (`:270`, takes added at `:273-274`).

## Commands and EXIT codes (copied from the logs in `…/new-p17-267-port.r2/logs`)

RED, before the product change (`build-1-red.log`, `test-1-red.log`):

```
cmake --build build --target zene RecordToolsTest -j4                       EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure          EXIT=8
  FAIL!  : RecordToolsTest::aGroupedChoiceRefusesWhereATrackHasNoTakeCover()
    Actual (select(0, 384).errorKind) : 0    Expected (ControlErrorKind::Refused): 5
```

GREEN, with the fix (`build-2-green.log`, `test-2-green.log`) and its family
(`build-3-family.log`, `test-3-family.log`):

```
cmake --build build --target zene RecordToolsTest -j4                       EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure          EXIT=0
cmake --build build --target TakeLaneCompTest TakeLaneTest RecordingPassTest \
      ClipConsolidateTest SamplePlayHandleRetireTest TakeLanesPanelTest -j4 EXIT=0
cd build/tests && ctest -R '^(RecordToolsTest|TakeLaneCompTest|TakeLaneTest|RecordingPassTest|\
      ClipConsolidateTest|SamplePlayHandleRetireTest|TakeLanesPanelTest)$'  EXIT=0   (7/7 passed)
```

Step 4b, on the final test layout — the product change reversed and re-applied:

```
git diff -- src/core/ControlCommandsCompGroup.cpp > …/logs/fix.patch        (45-line patch)
git apply -R …/logs/fix.patch                                              EXIT=0
cmake --build build --target zene RecordToolsTest -j4   (build-7-red-final) BUILD_EXIT=0
cd build/tests && ctest -R '^RecordToolsTest$' …        (test-7-red-final)  CTEST_EXIT=8
  FAIL!  : RecordToolsTest::aGroupedChoiceRefusesWhereATrackHasNoTakeCover()
   Loc: [../../tests/src/core/RecordToolsTestParts2.h(42)]
git apply …/logs/fix.patch                                                 EXIT=0
cmake --build build --target zene RecordToolsTest -j4   (build-8-green-final) BUILD_EXIT=0
cd build/tests && ctest -R '^(RecordToolsTest|TakeLaneCompTest|TakeLaneTest)$' \
                                                        (test-8-green-final)  CTEST_EXIT=0 (3/3)
```

Gates (`gates-1.log` was the first run, before the test was moved; `gates-3-final.log` is the one that
counts):

```
python3 …/qwen/feature_check.py <worktree>            (gates-1.log)       EXIT=1
  FAIL  file-length   NEW: new file over 500 lines: tests/src/core/RecordToolsTestParts1.h (504)
bash tests/file-length-gate.sh --check                (gates-2-file-length.log) GATE_EXIT=0
python3 …/qwen/feature_check.py <worktree>            (gates-3-final.log) EXIT=0
  PASS fork-sources / all-sources-reproduce / no-upstream-regression / check-namespace /
       no-tautology / doc-figures / complexity / file-length            RESULT: PASS
```

## Test matrix

| path | case | result |
|---|---|---|
| normal | lane 1 covered `[0, 384)` on both tracks | accepted, 1 segment each, one undo step |
| failure — empty for a track | snare's lane 1 starts at 192 | `refused`, nothing written, no undo step |
| failure — gap | lane 1 = `[0,100)` + `[192,384)`, range `[0,384)` | `refused`, nothing written |
| reconfiguration | the missing take added, same call | accepted |
| exhaustion | lane missing / span budget over `MaxCompositeSpansPerLane` | unchanged: the existing lane/range/budget refusal runs first and keeps its `refused` kind and message (`comp.select_group` lane 5 case, `RecordToolsTest::oneCompChoiceOnSeveralTracks`) |
| audio thread | control-thread handler only; no render-path file touched | no new allocation, lock or log on the audio path |
| platforms | `std::vector`/`std::sort`/`QString` only, no platform API, no new macro | built here on Linux/GCC 16.2.1/Qt 6.12; nothing Qt-6-only added |

## Callers and siblings checked

- `comp.select_group` callers: the GUI entry `Comp These Tracks Together...`
  (`src/gui/shell/ShellCommandMenus.cpp:280`, prefilled `tracks` + the command's own form) now sees
  this command's typed refusal instead of a silent partial comp — the entry's behaviour is otherwise
  unchanged and no `src/gui` file was touched; the wire/MCP surface
  (`tools/mcp-zene-control/zene_control/commands_snapshot.json`) is unchanged; the test suite is the
  third caller.
- `comp.select` (the single-track path into the same composite) deliberately keeps no coverage
  check. It names ONE track's range explicitly, and existing product behaviour and tests depend on
  choosing a lane over a range it does not cover: `RecordingPassTest::cyclingMovesASegmentToTheNextTake`
  comps lane 0 over `[0, 192)` on a track with no takes at all
  (`tests/src/core/RecordingPassTest.cpp:133-134`), and the comp strip's drag swipes whatever range the
  user dragged (`CompSwipeStrip::commitDrag` → `comp.select`). Refusing there would change the
  documented "unresolved is reported, never guessed at" behaviour and the GUI gesture.
- `comp.move_edge` and `comp.split_passes` already enforce the same rule with the same helper and
  the same clamped selection; nothing there needed to change, and the new refusal uses their helper
  so the three cannot disagree about what "covered" means.
- `TakeLaneModel::canSelect/selectSegment` stay clip-agnostic on purpose (the model owns no clips);
  the check belongs to the command that knows the track — the same split the family already uses.

## Other findings

- `comp.select` on a **MIDI** track with a non-zero `srcpos` is refused (`slipAccepted`), and MIDI
  takes are gated per note; the coverage rule added here is about clip ranges only. No defect seen.
- The GUI entry "Comp These Tracks Together..." prefills `tracks` with the single context track
  (`src/gui/shell/ShellCommandMenus.cpp:280`), so "together" is one track unless the user edits the
  form's `tracks`. That is a UX question outside this finding; not changed here.

## Self-check

Each ASK item from `submit_check.py`, answered from a result in this session.

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
`fix.patch` holds only the product diff. Reversed: `git apply -R …/logs/fix.patch` → `EXIT=0`,
`cmake --build build --target zene RecordToolsTest -j4` → `BUILD_EXIT=0`,
`cd build/tests && ctest -R '^RecordToolsTest$' --output-on-failure` → `CTEST_EXIT=8` with
`FAIL! : RecordToolsTest::aGroupedChoiceRefusesWhereATrackHasNoTakeCover() … Actual 0 /
Expected (ControlErrorKind::Refused) 5`, `Loc: [RecordToolsTestParts2.h(42)]`
(`logs/build-7-red-final.log`, `logs/test-7-red-final.log`). Re-applied: `git apply …/logs/fix.patch`
→ `EXIT=0`, build → `BUILD_EXIT=0`, `ctest -R '^(RecordToolsTest|TakeLaneCompTest|TakeLaneTest)$'`
→ `CTEST_EXIT=0`, 3/3 passed (`logs/build-8-green-final.log`, `logs/test-8-green-final.log`).

**The test is deterministic: no wall-clock timing, sleeps or races.** It drives the registry with
injected tick values (`begin`/`end`/`lane` literals), builds its takes with fixed
`addTake(track, lane, start, length)` calls, and asserts on `segments()` and on
`control.undo_depth` (a counter) — no timers, no sleeps, no playback, no threads. The only
synchronisation is the command's own synchronous return.

**The fix is at the cause and complete: every caller and sibling checked.** The cause is the missing
coverage question in `selectGroup`'s preflight, and the fix is that question, asked with the helper
the family already uses (`takeReaches`), before any checkpoint. Callers: the GUI entry
(`ShellCommandMenus.cpp:280`) and the wire surface (unchanged snapshot) now receive the typed
refusal. Siblings in the changed command files, one by one:

| command | consistent with the fix |
|---|---|
| `comp.assign` (`ControlCommandsComp.cpp`) | tags a clip's lane, writes no composite — unaffected |
| `comp.audition` (`ControlCommandsCompEdits.cpp:331-373`) | monitoring state only, composite untouched — unaffected |
| `comp.cycle` | walks the existing segment under a tick to the next lane and back (`RecordingPassTest.cpp:26-27`); it re-lanes a segment the user already owns, adds no coverage rule — unchanged |
| `comp.get_state` (`ControlCommandsCompEdits.cpp:303-325`) | read-only — unaffected |
| `comp.lane_add` / `comp.lane_list` / `comp.lane_remove` | lane list only; removal re-points segments to the base lane by the model's own rule — unchanged |
| `comp.move_edge` | already refuses with the same `takeReaches` — consistent by construction |
| `comp.play_all_takes` | a track flag, no composite — unaffected |
| `comp.rebuild` | normalises/clamps and fills gaps with the base lane by design — unchanged |
| `comp.select` | single track, explicit range, no coverage check on purpose (evidence in "Callers and siblings" above: an existing test comps a lane with no takes, and the strip passes the dragged range) |
| `comp.select_group` | the command fixed here |
| `comp.split_passes` | selects only `min(loop, last piece)` and every lane it names is a fresh take it just made — consistent |
| `comp.take_select` | chooses an active pass of a recorded group, no composite write — unaffected |

**No collateral damage: old projects load as before; the new check does not hit legitimate
callers.** The check lives in one command handler; it reads `takeLanes()` and the track's clips and
writes nothing, so saved files and their loader are untouched (no serialisation code changed, no
`Track::loadTrack`, no element shape). A saved composite that already names an uncovered lane still
loads and still reports `unresolved` (`resolvedState()`), because the refusal is at authoring time
only. The only callers that can now be refused are `comp.select_group` calls that name a range a
named track's lane never covers — exactly the calls the command's own description promises to
refuse; the lane/range/span-budget refusals keep their kind, order and message (the existing
`lane 5` refusal case still passes).

**Verdict path:** the verdict is FIXED, so no ALREADY-FIXED/FALSE-POSITIVE evidence is owed; the
REAL evidence is in "Verdict and evidence" above (the pre-fix preflight
`git show 8e48d6bd35:src/core/ControlCommandsCompGroup.cpp:228-239`, the model's clip-agnostic
`canSelect` at `src/core/TakeLane.cpp:376-392`, the sibling's `takeReaches`, and the command's
declared contract in `commands_snapshot.json`).

**Gates re-run after the report and test were final:** `feature_check.py` → `EXIT=0`,
`RESULT: PASS` (`logs/gates-4-final.log`, all eight rows PASS).
