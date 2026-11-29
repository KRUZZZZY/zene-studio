FIXED

# Cluster gui-1129: the GUI removed an owner track and its lanes with no recorded undo

**Verdict: FIXED** (REAL).

## Evidence the defect was real

* `src/gui/tracks/TrackOperationsWidget.cpp` (`removeTrack`, was line 355-357): it called
  `control::journalTrackRemoval(track)` / `journalTrackRemovalWithLanes(track)` and threw the `bool` away,
  then emitted `trackRemovalScheduled` for the lanes and the owner whatever the answer was.
* Both helpers are fallible by contract: `src/core/ControlStructuralSupport.cpp:258-269` (`journalTrackRemoval`
  returns false when the track is not in the song or `captureTrack` gives an empty document, i.e. over
  `StructuralSnapshotLimit`), `:353-374` (`journalTrackRemovalWithLanes`, `captureGroup` refuses the whole
  group), and `src/core/ControlReversibility.cpp:170-177` (`addStructuralUndoStep` returns false when the
  journal is not journalling). The control surface already honours the answer
  (`src/core/ControlCommandsArrangement.cpp:341-358`, `trackRemovalTransaction(..., captured, ...)`); the GUI
  was the only other caller (search of `src/` for `journalTrackRemoval`) and ignored it.
* The happy path is fine: the new test `removingTheOwnerThroughTheMenuIsOneUndoStep` passes on the
  unfixed code (owner + lane removed from the Actions menu, one `control.undo` restores both). So the
  sweep's "undo did not restore" is the failed-capture case, which the GUI hid.

## Fix

`TrackOperationsWidget::removeTrack` now keeps the capture result. When no inverse was recorded it asks
`confirmUnrecoverableRemoval()` (new, `src/gui/tracks/TrackOperationsWidget.cpp`, declared in
`include/TrackOperationsWidget.h`): a Cancel-default warning that Ctrl+Z will not bring the track back.
Cancel keeps the owner and its lanes; OK removes them as before. It is asked even after "Don't ask again",
because that setting never promised undo. A track too large to capture can therefore still be deleted
(no legitimate caller is refused). Nothing on the audio thread, no new control command, undo stays one step.

## Regression test

`tests/src/gui/AutomationLaneChildGuiTest.cpp`:
* `aRemovalThatCannotBeUndoneIsConfirmedAndCancelKeepsTheTracks` - journal set to not-recording (the engine's
  own flag, the seam `JournalPause` uses), owner removed through the real Actions-menu item; the modal box's
  button is clicked from a 0 ms timer that runs inside the box's event loop (same pattern as
  `CommandPaletteTest.cpp:272`). Asserts the user was asked, Cancel keeps owner and lane, OK removes both.
* `removingTheOwnerThroughTheMenuIsOneUndoStep` - guards the normal path (no second question, one undo restores both).
* The test calls only code that exists on the base.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-automation-lanes-shown-as-collap-34b5e30a245f.r1/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| RED build | `cmake --build build --target zene AutomationLaneChildGuiTest -j4` (build-1.log) | 0 |
| RED test | `cd build/tests && ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` (test-1.log) | 8 - `aRemovalThatCannotBeUndoneIsConfirmedAndCancelKeepsTheTracks`: `'asked' returned FALSE. (removing with no recorded undo did not warn the user)` |
| GREEN build | same target list (build-2.log) | 0 |
| GREEN test | same ctest (test-2.log) | 0 (14 passed) |
| 4b reverse | `git diff -- src/gui/tracks/TrackOperationsWidget.cpp include/TrackOperationsWidget.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build / test, fix reversed | build-3.log / test-4.log | 0 / 8 (same failure, 13 passed 1 failed) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| family build | `cmake --build build --target zene AutomationLaneChildGuiTest TrackGripContrastTest TrackViewDeferredLifetimeTest AutomationLanesTest AutomationLaneChildrenTest UndoHonestyStateTest -j4` (build-4.log) | 0 |
| family test | `ctest -R '^(AutomationLaneChildGuiTest|TrackGripContrastTest|TrackViewDeferredLifetimeTest|AutomationLanesTest|AutomationLaneChildrenTest|UndoHonestyStateTest)$'` (test-6.log) | 0 (6/6 passed) |
| gates | `feature_check.py <worktree>` (gates-1.log) | 0, RESULT: PASS |

GUI evidence: `logs/remove-confirm.png` (sha256 `49357f60b630c2e9e5ea7aefaf5d16016f5c28cc2a0b368662f772408427dc94`)
is the warning box grabbed by the test while it drove Actions menu -> Remove this track with the journal off
(`ZENE_TEST_SHOT=<path>` makes the test save it). The driver is the test itself, not the control socket's
`window.screenshot`.

## Self-check

* Fails reverted / passes with fix: RED exit 8 (test-1.log), reversed-fix exit 8 (test-4.log), GREEN exit 0 (test-2.log, test-5.log).
* Deterministic: no sleeps or clocks. The seam is the engine's own journalling flag (`ProjectJournal::setJournalling`); the modal box is answered by a 0 ms `QTimer` that fires inside the box's own event loop, and the deletion is flushed with `processEvents()`.
* Complete: the only other caller of `journalTrackRemoval[WithLanes]` is `ControlCommandsArrangement.cpp:341`, which already uses the result. Both owner-with-lanes and lane-less branches share the one `recorded` check.
* No collateral damage: a successful capture takes the old path unchanged (`removingTheOwnerThroughTheMenuIsOneUndoStep`); saved data and loading untouched; a track whose capture is refused (over the limit) is still removable after OK, so no caller is rejected.
* ALREADY-FIXED / FALSE-POSITIVE: not applicable (verdict FIXED).
* Unverified: the exact reason capture failed in the original sweep (journal off or over-limit document) -
  the code cannot tell; both are covered by the same `false` return, only the journal-off case is exercised.
* No skips were added to any test; no new function over CCN 10 (complexity gate PASS).

## Other findings

* The existing "Remove this track" confirmation says "it can not be recovered" even though undo normally
  restores the track; the text is now misleading in the common case. Not changed here.

Delegation: Haiku ran every build and ctest run (RED, GREEN, reversed-fix, family); I wrote the test, the fix, the report and checked each result in the logs' exit codes and failure lines it reported.
