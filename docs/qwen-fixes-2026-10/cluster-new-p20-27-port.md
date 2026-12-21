FIXED

# Cluster new-p20-27-port: Warp no-op moves still take checkpoints

Port of the `new-p20-27` fix (`b908638ade`, not an ancestor of this branch:
`git merge-base --is-ancestor b908638ade HEAD` EXIT=1) to this branch. `warp.move`
took `clip->addJournalCheckPoint()` before every write, including a call that names
the offset the marker already has. `ProjectJournal::undo()` pops that step and
restores the very state it captured - the state right after the previous edit - so
the next `control.undo` was spent on an edit that never happened and the real edit
stayed in place. The handler now compares the requested offset with the marker's
current one before the checkpoint (the guard `warp.stretch` already had), writes
nothing and returns no `__transaction` for a no-op.

## Evidence

- The bug, pre-fix: in `warpMove` (`src/core/ControlCommandsWarpEdit.cpp:236-243`
  before this change) the old text read the marker's offset into `previous`, wrote
  `wanted` into the copy, then unconditionally did
  `const QJsonObject before = warpBefore(ref, *clip); clip->addJournalCheckPoint();`
  (`:241-242`). Nothing compared `wanted` with `previous`.
- Why the checkpoint is the harm: `ProjectJournal::addJournalCheckPoint(
  JournallingObject*)` (`src/core/ProjectJournal.cpp:260-279`) pushes the step
  unconditionally - no identical-state dedupe - and `ProjectJournal::undo()`
  (`src/core/ProjectJournal.cpp:136-176`) pops the top step, restores its captured
  (`did`) state and `break`s (`:170-175`), so the no-op step restores the
  post-previous-edit state. The registry cannot repair it afterwards:
  `changedNothing()` (`src/core/ControlRegistry.cpp:336-338`) returns false the
  moment the call left a step or a `__transaction`.
- The intended contract, in the sibling that got it right: `warpStretch` computes
  `const bool changed = previous != wanted || previousRate != rate;`
  (`src/core/ControlCommandsWarpEdit.cpp:449`) and only then does
  `clip->addJournalCheckPoint();` (`:452-461`), omitting `__transaction` when
  unchanged (`:468-477`).
- The GUI path already had the guard, so the drag never sent a no-op:
  `SampleClipView::finishWarpDrag()` (`src/gui/clips/SampleClipView.cpp:906-916`)
  calls `warp.move` only `if (moved)`, where `moved = offset != m_warpDragStart`
  (`:909`). Only the command surface took the checkpoint.
- The fix (ported from `b908638ade`): `src/core/ControlCommandsWarpEdit.cpp:249-254`
  - `if (wanted == previous)` returns `warpState()` plus the same `moved`
  descriptor (`source_frame`, `offset_ticks`, `previous_offset_ticks`, built at
  `:240-243`) and no `__transaction`. The checkpoint stays where it was for a real
  move (`:258`), still exactly one step.
- The test: `tests/src/core/ControlWarpCommandsTest.cpp:596-628`, new slot
  `aMoveToTheMarkersOwnOffsetTakesNoUndoStep` (plus `#include "ProjectJournal.h"`
  at `:52`). A real move (24 -> 48) takes exactly one step and `undoDepth()` rises
  by 1; the no-op move (48 -> 48) succeeds, leaves the map at 48, reports
  `previous_offset_ticks: 48`, leaves `undoDepth()` unchanged, carries no
  `__transaction`, and one `control.undo` then brings the marker back to 24 - the
  real edit, not the no-op.

## Commands and exit codes

Run from the worktree unless noted; logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-27-port.r2/logs`.
No command whose exit code is reported was piped.

| Step | Command | Log | EXIT |
| --- | --- | --- | --- |
| Ancestor check for the source fix | `git merge-base --is-ancestor b908638ade HEAD` | - | 1 (source fix not on this branch, so this is a port) |
| Build the test target with the new test, no product change | `cmake --build build --target ControlWarpCommandsTest -j4` | `build-1-red.log` | 0 |
| **RED** | `cd build/tests && ctest -R ControlWarpCommandsTest --output-on-failure` | `test-1-red.log` | **8** - `FAIL! : ControlWarpCommandsTest::aMoveToTheMarkersOwnOffsetTakesNoUndoStep() Compared values are not the same. Actual (Engine::projectJournal()->undoDepth()): 45, Expected (beforeNoOp): 44`, `Loc: [../../tests/src/core/ControlWarpCommandsTest.cpp(622)]`; Totals 12 passed, 1 failed |
| Build the fix | `cmake --build build --target ControlWarpCommandsTest zene -j4` | `build-2-green.log` | 0 |
| **GREEN** | `cd build/tests && ctest -R ControlWarpCommandsTest --output-on-failure` | `test-2-green.log` | **0** (1/1 Passed) |
| Build the whole warp family (first list missed `SampleClipWarpRefusalTest`) | `cmake --build build --target ClipWarpPersistenceTest LoopDropWarpTest LoopImportWarpTest SampleClipWarpCrossingTest SampleClipWarpEditTest SampleClipWarpModeMenuTest SampleClipWarpModesTest SampleClipWarpTest WarpMarkersTest WarpQuantizeTest -j4` | `build-3-family.log` | 0 |
| Family `ctest -R` run, first attempt | `cd build/tests && ctest -R "Warp\|warp" --output-on-failure` | `test-3-family.log` | **8** - 13 passed, `SampleClipWarpRefusalTest (Not Run)` because it had not been built (not a test failure) |
| Build the missing family member | `cmake --build build --target SampleClipWarpRefusalTest -j4` | `build-3b-family.log` | 0 |
| Family `ctest -R` run, rerun | `cd build/tests && ctest -R "Warp\|warp" --output-on-failure` | `test-3-family2.log` | **0** (14/14 Passed) |
| 4b: save the product diff | `git diff -- src/core/ControlCommandsWarpEdit.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/new-p20-27-port.r2/logs/fix.patch; echo DIFF_EXIT=$?` | `fix.patch` | 0 (`DIFF_EXIT=0`) |
| 4b: revert the product change | `git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/new-p20-27-port.r2/logs/fix.patch; echo REVERT_EXIT=$?` | - | 0 (`REVERT_EXIT=0`) |
| 4b: rebuild reverted | `cmake --build build --target ControlWarpCommandsTest -j4` | `build-4-without-fix.log` | 0 |
| **4b: reverted must FAIL** | `cd build/tests && ctest -R ControlWarpCommandsTest --output-on-failure` | `test-4-without-fix.log` | **8** - same assertion, `ControlWarpCommandsTest.cpp(622)`, 45 vs 44 |
| 4b: reapply the fix | `git apply /home/kruzzzzy/.config/kads/zene/state/runs/new-p20-27-port.r2/logs/fix.patch; echo APPLY_EXIT=$?` | - | 0 (`APPLY_EXIT=0`) |
| 4b: rebuild reapplied | `cmake --build build --target ControlWarpCommandsTest zene -j4` | `build-5-with-fix.log` | 0 |
| **4b: reapplied must PASS** | `cd build/tests && ctest -R ControlWarpCommandsTest --output-on-failure` | `test-5-with-fix.log` | **0** (1/1 Passed) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-27-port` | `gates-1.log` | **0**, `RESULT: PASS` |

The gates table, verbatim from `gates-1.log`:

```
feature-check kads-new-p20-27-port (base 7c6da9819, 2 changed files; logs in /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-27-port/build/feature-check)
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

## Test matrix

| Path | What it pins | Test |
| --- | --- | --- |
| Normal | a real move (24 -> 48) takes exactly one step (`undoDepth + 1`), writes the map, and one `control.undo` returns the marker to 24 | new slot `aMoveToTheMarkersOwnOffsetTakesNoUndoStep` first half (`tests/src/core/ControlWarpCommandsTest.cpp:604-610`) and its last two lines (`:625-627`); the pre-existing `markerEditsAreReversibleThroughTheJournal` case (3) still covers move-then-undo |
| No-op (the bug) | the requested offset equals the marker's own: `ok`, map unchanged, `previous_offset_ticks == 48`, `undoDepth()` unchanged, no `__transaction`, and the next undo reaches the REAL edit | new slot (`tests/src/core/ControlWarpCommandsTest.cpp:614-627`) |
| Failure | an offset outside the neighbours is still `InvalidArgs` "strictly between", refused before any write - the guard sits AFTER `offsetBounds` (`src/core/ControlCommandsWarpEdit.cpp:225-234`), so refusal order and messages are unchanged | pre-existing `refusalsAreTypedAndChangeNothing` (the `crossing` case), still passing in the GREEN and family runs |
| Exhaustion | the `WarpMarkers::MaxMarkers` cap (128) is untouched: the guard adds and removes no marker, so `warp.add`'s "already holds the engine's maximum" refusal and the marker count are unchanged | `refusalsAreTypedAndChangeNothing` (map still 2 markers) and `WarpMarkersTest`, `SampleClipWarpModesTest` in the family run (14/14) |
| Reconfiguration | none - the command reads one argument and the clip's own map; no setting, no saved state, no project format | not applicable |
| Audio thread | `warp.move` is a control-surface handler (control thread). The change is one integer comparison plus a read-only `warpState()`; no allocation, free, lock, wait, I/O, log or signal was added, and no render path was touched | code read: `src/core/ControlCommandsWarpEdit.cpp:240-259`; the product `git diff` is the only source of new product lines |
| Portability | `tick_t` comparison only, no Qt API, no new header, no new file, no platform branch | the Linux GCC tree built all targets named above; `ControlCommandsWarpEdit.cpp` includes nothing new. No Windows/macOS-only path is involved. |

## Self-check

**1. The regression test FAILS with the product change reverted and PASSES with it.**
`test-4-without-fix.log` -> EXIT 8, `FAIL! : ControlWarpCommandsTest::aMoveToTheMarkersOwnOffsetTakesNoUndoStep() ... Actual (Engine::projectJournal()->undoDepth()): 45, Expected (beforeNoOp): 44`, `Loc: [../../tests/src/core/ControlWarpCommandsTest.cpp(622)]`. After `git apply .../logs/fix.patch` (EXIT 0, `APPLY_EXIT=0`) and a rebuild (EXIT 0), `test-5-with-fix.log` -> EXIT 0, 1/1 Passed. The revert (`git apply -R`, EXIT 0) and reapply commands are in the table with their exit codes; the rebuilds between them are logged (`build-4-without-fix.log`, `build-5-with-fix.log`, both EXIT 0). The first RED run (`test-1-red.log`, EXIT 8) and the reverted run fail on the same assertion at the same line, so the test catches the defect itself, not a build difference.

**2. The test is deterministic.** No clock, sleep, thread or wait. It drives the registered commands through `ControlRegistry::instance()->invoke()` (`initTestCase` calls `Engine::init(true)` and `ControlRegistry::setReady(true)`), injects the marker's source frame (44100) and the offsets (24, 48, 48) as literals, and reads the journal's depth from `Engine::projectJournal()->undoDepth()`. The assertion is a counter, not a duration. Nothing is skipped (`Totals: 12 passed, 1 failed, 0 skipped` in the RED log).

**3. The fix is at the cause and complete: every caller and sibling was checked.**
`warpMove` has one caller (`ControlRegistry` through the handler lambda in
`registerWarpMove`, `src/core/ControlCommandsWarpEdit.cpp:510`). Its two real paths are the drag (`SampleClipView::finishWarpDrag()`,
`src/gui/clips/SampleClipView.cpp:906-916`, which already skipped a no-op) and the
`Move...` menu entry (`src/gui/CommandLists.cpp:95`), which now behaves like the
drag. The group's siblings, read one by one: `warp.add` refuses a duplicate source
frame (strictly increasing), so it cannot be a no-op; `warp.remove` always removes
a marker; `warp.stretch` is the guard this fix copies and is unchanged; `warp.set`
and `warp.quantize` have the same hole and are **not** changed here - they are a
separate defect, listed under Other findings, matching the scope of the source fix
`b908638ade` that this job ports. The `warp.*` group's read verb (`warp.list`)
writes nothing. The result schema of `warp.move` is unchanged (no new field, no new
command, no description change), so the command-surface canary figure does not move
- `doc-figures` passed in `gates-1.log` (EXIT 0). No control command was added.

**4. No collateral damage.** No serialisation, loader or project-format code
changed: a saved `<warp>` element is written by `SampleClip::saveSettings` exactly
as before, old projects load and render as before (the 14-test family run in
`test-3-family2.log` EXIT 0 includes `ClipWarpPersistenceTest`,
`LoopImportWarpTest`, `LoopDropWarpTest`, `SampleClipWarpModesTest` and the GUI
warp tests). For a real move the handler writes the same map through the same
`applyMarkers()` (`src/core/ControlCommandsWarpEdit.cpp:259`); only the no-op call
changed, and it now also stops writing through `SampleClip::setWarpMarkers`, which
is what the GUI drag already avoided. No limit or check was added, so no other
caller can be newly rejected; the `offsetBounds` refusal is unchanged and still
comes first (`:225-234`).

**5. Undo honesty and realtime.** A real move is still one honest step: one
`clip->addJournalCheckPoint()` (`src/core/ControlCommandsWarpEdit.cpp:258`), one
`applyMarkers()`, and the same `warpInverse(before)` payload (`:263`), so
`control.undo` reverses exactly that call. The no-op adds no step at all, which is
the point of the fix; its record is suppressed by the registry's own rule
(`changedNothing`, `src/core/ControlRegistry.cpp:336-338`) because it left neither
a step nor a `__transaction`. The reversibility row for `warp.move` is unchanged
and still true (asserted by `contractRowsClassifyTheGroup`). Realtime: `warp.move`
is a control-surface handler, not audio-thread code; the new lines are one integer
comparison and a read-only `warpState()` - no allocation, free, lock, wait, log or
signal was added to any render path.

**6. Sibling commands in the command file changed - `warp.add`, `warp.list`,
`warp.move`, `warp.remove`, `warp.set`, `warp.stretch`, and `warp.quantize`
(registered from its own file).** `warp.list` is read-only (`warpList`,
`src/core/ControlCommandsWarpEdit.cpp`-adjacent `warp.list` handler in
`src/core/ControlCommandsWarp.cpp:349-356`): it writes nothing and takes no
checkpoint, so it cannot be a no-op checkpoint - not affected. `warp.move` is the one that changed. `warp.add`: a marker is
addressed by its unique source frame, and `WarpMarkers::set` refuses an equal or
out-of-order frame, so an add always changes the map (and the 128-marker cap is
checked before its checkpoint) - not affected. `warp.remove`: always removes an
existing marker - not affected. `warp.stretch`: already has the `changed` guard at
`src/core/ControlCommandsWarpEdit.cpp:449` and is the model for this fix - not
affected. `warp.set`: setting the same markers/mode/source tempo is a no-op that
still takes its checkpoint (`src/core/ControlCommandsWarpEdit.cpp:311`, inside
`warpSet` at `:296-322`) - a separate
defect, not fixed here (Other findings). `warp.quantize`: quantising an
already-quantised map writes the same markers and still takes its checkpoint
(`src/core/ControlCommandsWarpQuantize.cpp:115-118`) - a separate defect, not fixed
here (Other findings).

**7. Pre-submit check.** `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py
/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-27-port new-p20-27-port`
-> EXIT **0**, log `submit-1.log`: `PASS commits on the branch`, `PASS working
tree clean`, `PASS report docs/qwen-fixes-2026-10/cluster-new-p20-27-port.md`,
`PASS tests added or changed - tests/src/core/ControlWarpCommandsTest.cpp`,
`PASS gates (feature_check.py)`, `RESULT: PASS - submit`, with six ASK items.
Each ASK is answered here with evidence: (1) fails-without/passes-with is
Self-check 1 above (`test-4-without-fix.log` EXIT 8, `test-5-with-fix.log`
EXIT 0); (2) determinism and the injected values are Self-check 2 above; (3)
caller/sibling completeness is Self-check 3 above; (4) no collateral damage is
Self-check 4 above; (5) the ALREADY-FIXED / FALSE-POSITIVE conditional does not
apply - the verdict is FIXED, and the code evidence for the real defect is the
`Evidence` section (pre-fix `src/core/ControlCommandsWarpEdit.cpp:241-242`
checkpointing unconditionally, against `ProjectJournal::undo()` at
`src/core/ProjectJournal.cpp:136-176` and the `warp.stretch` guard model at
`src/core/ControlCommandsWarpEdit.cpp:449`); (6) every sibling command named by
the check is covered in Self-check 6 below.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-27-port new-p20-27-port`
-> EXIT **0**, log `submit-1.log` (verbatim):

```
PRE-SUBMIT CHECK for new-p20-27-port
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p20-27-port.md
  PASS  tests added or changed - tests/src/core/ControlWarpCommandsTest.cpp
  PASS  gates (feature_check.py)
ASK (answer each in the report's 'Self-check' section, with the evidence):
  ?     The regression test FAILS with your product change reverted and PASSES with it (exit codes).
  ?     The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).
  ?     The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent.
  ?     No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it.
  ?     If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.
  ?     Sibling commands in the command files you changed - confirm each is consistent with your fix (or say why it is not affected): warp.add, warp.list, warp.move, warp.quantize, warp.remove, warp.set, warp.stretch
RESULT: PASS - submit
```

The six `?` items are answered in Self-check items 1-7 above (item 7 maps each
ASK to its evidence; item 6 below names every sibling the check lists).

## Other findings

- `warp.set` (`src/core/ControlCommandsWarpEdit.cpp`, `warpSet` handler) takes its
  checkpoint unconditionally, so `warp.set` with exactly the map/mode/source tempo
  the clip already has spends the next `control.undo` the same way. Not changed
  here, matching the source fix's scope: a different command, a different finding.
- `warp.quantize` (`src/core/ControlCommandsWarpQuantize.cpp:115-118`) has the same
  shape: quantising a map that already sits on the grid writes the identical set
  and takes a checkpoint. Not changed here.
- `tests/src/gui/Warp/SampleClipWarpEditTest.cpp` does not exercise a drag whose
  release offset equals its press offset (the GUI skips the call), so the GUI-side
  guard at `src/gui/clips/SampleClipView.cpp:909` is unasserted. Not changed (no
  test weakened).
