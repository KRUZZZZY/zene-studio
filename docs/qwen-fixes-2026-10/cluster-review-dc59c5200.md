ALREADY-FIXED

Cluster review-dc59c5200: ALREADY-FIXED. The serial-difference undo count
the finding names is gone from this branch; the panel walks transaction
records instead, and the walk unwinds retained journal steps by serial
comparison, never by subtraction. The one gap the review asked to be
regressed that had no panel test -- coalescing -- now has one
(`aJumpToACoalescedRowCountsRetainedStepsNotSerialGaps`,
`tests/src/gui/UndoHistoryPanelTest.cpp:289`), driven through the real
"Undo to Here" button, proven red against the old counting and green on
this branch. No product code changed.

## Decision and evidence

The finding: "`UndoHistoryPanel::stepsBackTo` uses journal serial
difference as undo count. Serial IDs are monotonic with gaps after
redo/coalescing, so difference can overundo. Derive exact number of
present journal steps to chosen snapshot and preserve UI row grouping;
regress serial gaps from real redo/coalescing."

Two earlier commits on this branch already removed that code path:

* 6d2657b268 "undo-to-here counted serial differences, which overstate
  the distance" (rework of dc59c5200): `stepsBackTo` switched from
  `topStepSerial() - rowStep + 1` to `journal->retainedStepsFrom(rowStep)`
  -- an exact count of retained steps at or above the serial -- and added
  the redo-gap and branch-gap panel tests
  (`aJumpAfterARedoCountsRetainedStepsNotSerialGaps`,
  `aJumpAfterABranchEditCountsRetainedSteps`). Its message notes the
  coalescing case was "not separately tested".
* a1a7e83260 (cluster gui-1202): `stepsBackTo` was deleted outright. The
  panel now passes the ROW (`{"record", row}`,
  `src/gui/UndoHistoryPanel.cpp:217-218`) to `control.history_jump`,
  whose `jumpToRecord` (`src/core/ControlCommandsHistoryJump.cpp:114`)
  walks records and, for a record naming a journal step, unwinds while
  `journal->topStepSerial() >= step`
  (`src/core/ControlCommandsHistoryJump.cpp:99`) -- a comparison against
  the retained stack, not a subtraction, so gaps cannot overcount.
  `ProjectJournal::retainedStepsFrom` (`src/core/ProjectJournalBounds.cpp:133`,
  declared `include/ProjectJournal.h:291-295`) remains the exact-count
  primitive and says why: "serials are not contiguous -- a redo issues a
  fresh one and a coalesced step keeps an older one -- so the serial
  difference overstates the distance."

Verified on this branch this session:

* No `stepsBackTo` remains in `src/` (only historical docs mention it);
  the panel's jump is the row form (`src/gui/UndoHistoryPanel.cpp:214-218`).
* The pre-existing redo-gap and branch-gap panel tests pass (whole
  `UndoHistoryPanelTest` suite green, below).
* Probe runs this session (temporary tests, since removed) exercised
  through the panel button: redo gap, branch gap, branch gap with an
  unrecorded editor step above, and a coalesced run -- all landed on the
  exact retained depth (logs `test-2-probe.log`, `test-3-probe2.log`,
  `test-4-probe3.log`, `test-5-probe4.log`, each EXIT=0).

## The added regression (coalescing, the untested gap)

`tests/src/gui/UndoHistoryPanelTest.cpp:289`
`aJumpToACoalescedRowCountsRetainedStepsNotSerialGaps`: with a 60 s
coalescing window, a track below, two `mixer.set_volume` calls on `ch-1`
(one journal step, survivor serial kept, one record showing
`Set Volume (x2, one step)`), and a track above. The test asserts the
serial gap is real (`topSerial - coalescedSerial + 1 > 2`, `:333`),
clicks "Undo to Here" on the coalesced row through the real button, and
requires exactly the retained steps gone: `undoDepth == depthBefore + 1`
and the track below the run still present (`:338-339`). It captures the
panel after the click with the product's own screenshot helper
(`capturePanel`, `:341`).

RED/GREEN proof (the procedure's 4b shape, adapted: the product fix is
already on the branch, so the "without the fix" run restores the
pre-6d2657b268 counting in the panel's jump lambda -- the exact
`topStepSerial() - rowStep + 1` the finding cites, from
`git show 6d2657b268^:src/gui/UndoHistoryPanel.cpp:107-112` -- then
restores the shipped panel). Re-run fresh in round 2 with all logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/review-dc59c5200.r2/logs`:

| run | command | exit |
|---|---|---|
| RED (serial-difference counting restored temporarily) | `cmake --build build --target UndoHistoryPanelTest -j4` then `./UndoHistoryPanelTest aJumpToACoalescedRowCountsRetainedStepsNotSerialGaps` from `build/tests` (`build-3-red.log`, `test-4-red.log`) | build 0, test **1** -- `Actual undoDepth 0, Expected depthBefore + 1 = 1` at `UndoHistoryPanelTest.cpp(338)`: one step too many taken, the step below the run |
| GREEN (shipped panel restored) | `cmake --build build --target UndoHistoryPanelTest zene -j4` then `ctest -R UndoHistoryPanelTest --output-on-failure` from `build/tests` (`build-4-green-final.log`, `test-5-green-final.log`) | build 0, test **0** |

Family (all built, then run from `build/tests`, `build-2-family.log`
EXIT=0, `test-3-family.log` EXIT=0): 8/8 passed --
ControlRegistryNestingTest, ReversibilityContractTest, UndoBoundsTest,
UndoHistoryPersistenceTest, UndoHistoryOptionsTest, CustomAccessTest,
UndoHistoryPanelTest, ControlCommandsSnapshot (the canary is unmoved:
no command added for this test-only change).

Gates: `feature_check.py` -> `RESULT: PASS`, all eight rows PASS,
EXIT=0 (`gates-1.log` in the r2 log folder).

GUI proof:
`/home/kruzzzzy/.config/kads/zene/state/runs/review-dc59c5200.r2/logs/review-dc59c5200-undo-history-after-coalesced-jump.png`
(sha256 `bf43da8f30b00deac790184291c13ad55bd0ba759704e36ae94ed02a5701a20c`,
regenerated by the round-2 green run and opened/verified this session)
-- captured by the test after clicking "Undo to Here"
on the coalesced row; it shows `Set Volume (x2, one step)` in the list
and the summary back at the step below the run. Driver:
`ctest -R UndoHistoryPanelTest --output-on-failure` from `build/tests`
(`test-5-green-final.log`, EXIT=0).

Determinism: no sleeps, timers or wall-clock assertions. The coalescing
window is set wide (60000 ms) and restored afterwards (`:308-309`,
`:317-318`); the merge either happens (asserted structurally: depth
+3 and the `(x2, one step)` row) or the test fails loudly, never flakily.
The first volume set's value differs from any prior state only in that
it is a new call on `ch-1` inside the window -- the same shape
`UndoHonestyTest::twoMacrosAreSetAsOneStep` uses.

## Self-check

* **ALREADY-FIXED claim, with proof:** the two commits above are
  ancestors of HEAD (`git merge-base --is-ancestor 6d2657b268 HEAD`
  -> YES, checked this session); the current code at
  `src/gui/UndoHistoryPanel.cpp:217-218` and
  `src/core/ControlCommandsHistoryJump.cpp:99` contains no serial
  subtraction, and `ProjectJournal::retainedStepsFrom`
  (`src/core/ProjectJournalBounds.cpp:133`) counts retained steps
  exactly. The RED run above reproduces the finding's defect verbatim
  (depth 0 vs 1) when the cited counting is restored, and the shipped
  code passes -- so the defect is absent here, not merely unobserved.
* **Regression test fails without the fix, passes with it:** RED exit 1
  (`test-4-red.log`), GREEN exit 0 (`test-5-green-final.log`), commands
  and exits quoted above from the logs.
* **Deterministic:** no timing/sleep/race dependence; coalescing is
  forced by a wide explicit window and verified by depth + row text
  before the click.
* **Complete / siblings checked:** `control.history_jump`'s other path
  (`steps`, redo) and `control.undo` are untouched and covered by
  `CustomAccessTest::theHistoryIsWalkedInOneGo` and
  `ControlRegistryNestingTest` (both pass in the family run). The only
  other `retainedStepsFrom` caller, `SessionCheckpoint.cpp:139`, is
  unchanged and its tests pass via the family.
* **No collateral damage:** test-only change; no product file, format,
  command or limit changed (`git diff --stat`: one test file). Old
  projects/saves are unaffected by construction.
* **Realtime/undo honesty:** nothing added to audio or render paths;
  the test drives the existing one-step undo machinery. No new control
  command (snapshot canary passes).
* **GUI entry point driven, not bypassed:** the test selects the
  coalesced row and `QTest::mouseClick`s the panel's "Undo to Here"
  button (`:336-337`); the screenshot is taken after that click from the
  panel itself.
* **Gates:** `feature_check.py` RESULT: PASS, EXIT=0 (`gates-1.log`);
  `submit_check.py` result recorded in the proof manifest / session log.

## Other findings

1. The shipped redo-gap test (`aJumpAfterARedoCountsRetainedStepsNotSerialGaps`)
   jumps to row 1 after an undo+redo of the top step. It passes, but its
   gap is one serial wide; a wider redo chain would be a stronger guard.
   Not changed here -- test-only scope for this cluster.
2. `docs/qwen-fixes-2026-10/cluster-gui-1202-...md` already noted the
   `control.history_jump` args-schema drift in the offline MCP snapshot
   (`tools/mcp-zene-control/zene_control/commands_snapshot.json`);
   unchanged by this job and still open there.
