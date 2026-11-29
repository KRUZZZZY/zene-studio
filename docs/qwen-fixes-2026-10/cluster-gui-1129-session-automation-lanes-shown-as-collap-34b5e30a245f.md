FIXED

# Cluster gui-1129: the GUI removed an owner track and its lanes with no recorded undo

**Verdict: FIXED** (REAL). Round 2: round 1 only warned when the capture failed; the reviewer's point was that
confirming still left the owner and lane unrecoverable. Round 2 removes the cause of the failure for a user
removal, so the undo is recorded and Ctrl+Z restores both.

## Evidence the defect was real

* `src/gui/tracks/TrackOperationsWidget.cpp` (`removeTrack`): it called
  `control::journalTrackRemoval(track)` / `journalTrackRemovalWithLanes(track)` and threw the `bool` away
  (round 1 fixed that), then deleted the owner and the lanes.
* Why the capture fails for a real user: `src/core/ControlEditSupport.cpp:483-501` (`captureTrackXml` returns false
  when the serialized track is larger than `maxChars`) and `src/core/ControlStructuralSupport.cpp` (`captureTrack`
  passed the fixed `StructuralSnapshotLimit` = 65536 chars, `include/ControlStructuralSupport.h:83`). That bound
  is the *control surface's* guard; a person deleting their own big track (clips with many notes) hit it, no
  step was recorded and Ctrl+Z had nothing to restore. The other refusal, a journal that is not recording
  (`src/core/ControlReversibility.cpp:170-177`), cannot record anything by definition.
* The journal never drops the newest step for size: `src/core/ProjectJournalBounds.cpp:191-206`
  (`m_retainedBytes > m_maxUndoBytes && size() > 1`), so an unbounded capture for a user removal cannot evict
  itself.

## Fix

* `journalTrackRemoval(Track*, int maxChars = StructuralSnapshotLimit)` and
  `journalTrackRemovalWithLanes(Track*, int maxChars = StructuralSnapshotLimit)`
  (`include/ControlStructuralSupport.h`, `src/core/ControlStructuralSupport.cpp`): the bound is now a parameter,
  threaded through `captureTrack` / `captureGroup`; the group's byte total is `qint64`. The default keeps the
  control surface (`ControlCommandsArrangement.cpp:342`, `UndoHonestyStateTest`) exactly as before, so
  `track.remove` still refuses over-limit documents and reports `reversible:false`.
* `TrackOperationsWidget::removeTrack` passes the new `control::UserRemovalSnapshotLimit` (INT_MAX), so a user
  removal of a big owner (with or without lanes) records an inverse and Ctrl+Z restores owner and lane.
* The round-1 warning (`confirmUnrecoverableRemoval`) stays for the case where no inverse can be recorded at
  all (journal not recording); Cancel keeps the tracks.
* Nothing on the audio thread, no new control command, undo stays one step.

## Regression test

`tests/src/gui/AutomationLaneChildGuiTest.cpp`, `aBigOwnerIsRemovedAndUndoRestoresItWithItsLane`: the owner's name
is made longer than `StructuralSnapshotLimit` (precondition asserted with the existing
`control::captureTrackXml`, so the bounded capture really refuses it); the owner is removed through the real
Actions-menu "Remove this track" item with the modal box armed to answer OK from a 0 ms timer inside its own
event loop; then `control.undo`; asserts that owner and lane exist again, the lane is in
`owner->automationLaneChildren()`, and no "remove anyway?" box appeared. No sleeps or clocks. It calls only code
that exists on the base (the new `maxChars` parameter is not used by the test). Round-1 tests stay unchanged.

## Commands and results (logs in `/home/kruzzzzy/.config/kads/zene/state/runs/gui-1129-session-automation-lanes-shown-as-collap-34b5e30a245f.r2/logs`)

| Step | Command | EXIT |
| --- | --- | --- |
| GREEN build | `cmake --build build --target zene AutomationLaneChildGuiTest -j4` (build-1.log) | 0 |
| GREEN test | `cd build/tests && ctest -R '^AutomationLaneChildGuiTest$' --output-on-failure` (test-1.log) | 0 |
| 4b reverse | `git diff -- src/gui/tracks/TrackOperationsWidget.cpp src/core/ControlStructuralSupport.cpp include/ControlStructuralSupport.h > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build, fix reversed | same build (build-2.log) | 0 |
| 4b test, fix reversed | same ctest (test-2.log) | 8 - `aBigOwnerIsRemovedAndUndoRestoresItWithItsLane`: `'owner != nullptr && lane != nullptr' returned FALSE. (undo did not restore the big owner and its lane)`, 14 passed 1 failed |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| family build | `cmake --build build --target zene AutomationLaneChildGuiTest TrackGripContrastTest TrackViewDeferredLifetimeTest AutomationLanesTest AutomationLaneChildrenTest UndoHonestyStateTest -j4` (build-3.log) | 0 |
| family test | `ctest -R '^(AutomationLaneChildGuiTest|TrackGripContrastTest|TrackViewDeferredLifetimeTest|AutomationLanesTest|AutomationLaneChildrenTest|UndoHonestyStateTest)$'` (test-3.log) | 0 (6/6 passed) |
| final build / test (screenshot hook added) | build-4.log / test-4.log | 0 / 0 (1/1 passed) |
| gates | `feature_check.py <worktree>` (gates-1.log) | 0, RESULT: PASS |

GUI evidence: `logs/restored.png` (sha256 `8217da2ae8d8063c9848870530c499398a4e8a70e3ec6fb0abc64fa80e482e87`; owner row with the long name and its "Osc 1 volume" lane row directly beneath it) is the arranger grabbed by the test right after Actions menu -> Remove this track
-> Ctrl+Z-equivalent `control.undo` on the big owner (`ZENE_TEST_SHOT_RESTORED=<path>` makes the test save it);
the driver is the test itself, not the control socket's `window.screenshot`. Round-1's warning box picture is
`ZENE_TEST_SHOT` of `aRemovalThatCannotBeUndoneIsConfirmedAndCancelKeepsTheTracks`.

## Self-check

* Fails reverted / passes with fix: reverted run exit 8 (test-2.log), fixed runs exit 0 (test-1.log, test-3.log, test-4.log).
* Deterministic: no sleeps or clocks; the size is a string length, the modal box is answered from a 0 ms timer inside its event loop.
* Complete: the only callers of `journalTrackRemoval[WithLanes]` are the GUI (now unbounded, user-initiated) and `ControlCommandsArrangement.cpp:342` (default bound, unchanged) and `UndoHonestyStateTest`; both branches (with and without lanes) take the same limit.
* No collateral damage: default argument keeps every other caller identical; no saved-data or load change; the control-surface limit, its error text and `reversible:false` are untouched.
* Unverified: whether the original sweep's failure was the size bound or a non-recording journal (the code cannot tell); both are handled (size: undo now recorded; non-recording: warned, Cancel default).
* No skips were added to any test.

## Other findings

* The existing "Remove this track" confirmation says "it can not be recovered" even though undo normally
  restores the track; the text is misleading in the common case. Not changed here.

Delegation: Haiku ran every build, ctest, revert/re-apply proof run and the gates; I wrote the fix, the test and this report, and checked the results against the logs.
