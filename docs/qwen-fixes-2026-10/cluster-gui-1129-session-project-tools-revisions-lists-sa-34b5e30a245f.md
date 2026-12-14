FIXED

# gui-1129: Revisions list, Compare With Now and Restore (round 2)

Round 1 called this a false positive because each behaviour matched a documented contract. The
review rejected that: the finding states GUI acceptance criteria, and the contract itself was the
defect. This round implements the three outcomes and updates the contract and its assertions.

## Verdict: REAL (three parts)

| Observation | Cause (file:line at base) | Fix |
|---|---|---|
| After two saves the list holds one entry | `src/core/RevisionTimeline.cpp:305` listed only retained artefacts, never the project file; `include/ProjectRevisions.h:63-68`: a first save has nothing older to retain | `revisions.list` takes `include_current`; the Revisions list asks for it, so the project as it is now is a row (`live`, source `project`). Two saves list two entries. `revisions.restore` refuses `live` (typed, nothing written). |
| Compare shows `Comparison: 10 value(s)` | `src/gui/CommandMetadata.cpp:422` reduces any nested object to a count; `CommandRun.cpp:106` and `CommandListDialog.cpp:107` use it | `src/gui/RevisionComparisonText.cpp`: `resultSummary` renders a `revisions.compare` reply as plain lines (what was compared, identical yes/no, size and element counts, differing tags, or "inside elements" when no tag count differs but the bytes do). |
| Restore leaves the mute state visible | `ControlCommandsRevisions.cpp:438-452` replaced the file and recorded a file-only undo step | `revisions.restore` takes `reload`; the Restore button passes it. When the file is the open session's project, `control::reloadProjectWithFileStep` (`src/core/SessionCheckpoint.cpp`) captures the session (saved or not), restores the file, loads it, and pushes ONE undo step that puts back the file and the displaced session; redo re-applies both. |

Default behaviour of the commands is unchanged (no `include_current`, no `reload`: the list and the
restore behave exactly as before; `RevisionTimelineTest`, `RevisionRestoreCreatedFileUndoTest` pass
unchanged). No control command was added (`ControlCommandsSnapshot` passes: it compares ids).
Fallbacks stay honest: a session whose undo journal is not recording, a restored file this build refuses
to load, or a snapshot pair over the undo budget leaves the session as it was, records the file's own undo
step and says why in `reload_note`; a checkpoint over budget refuses before anything is written.
`reload` for a file that is not the open project restores the file only and says so.

Realtime: all changes run on the UI/control thread; nothing touches the audio thread.

## Test: tests/src/gui/RevisionsWorkflowTest.cpp (new, registered)

Drives the real list dialog's buttons over a real save / mute / save session (no timers, sleeps or
injected clocks needed: every step is synchronous):
- `twoSavesListTwoSelectableEntries`, `compareReadsAsAComparison`,
  `restoreReloadsTheOpenSessionInOneUndoStep` (session unmuted, file changed, one `control.undo` restores
  muted state and the exact file bytes, `control.redo` re-restores),
  `restoreKeepsUnsavedWorkReachableByUndo` (an unsaved rename is replaced by the restore and returned by the
  one undo), `restoringTheCurrentEntryIsRefused`.
- `tests/src/gui/RevisionsDocsTest.cpp` assertions updated to the new contract (manual and
  KNOWN-LIMITATIONS must say the button reloads the session, a plain command does not, and name the `live`
  row / `include_current`; the spec must carry `include_current` and `reload`).
- The test uses code that exists on the base only (control commands, the dialog, `Song`), so with the product
  change reversed it builds and fails on its behaviour assertions.

## Commands and exit codes (logs in the r2 log folder)

- RED (product reversed: `git diff e9b6c33a5d HEAD -- src include > fix.patch && git apply -R fix.patch`, rebuild `cmake --build build --target RevisionsWorkflowTest -- -j4` BUILD=0, `cd build/tests && ctest -R RevisionsWorkflowTest --output-on-failure`): RED_EXIT=8 (`test-10-red.log`). An earlier RED run (`test-4-red.log`) printed: `twoSavesListTwoSelectableEntries 'dialog->rowCount() >= 2' returned FALSE (rows: backup)`, `compareReadsAsAComparison ... 'value(s)'`, `restoreReloadsTheOpenSessionInOneUndoStep '!firstTrackMuted()'`, `restoreKeepsUnsavedWorkReachableByUndo` name `Edited` instead of `Drums`, `restoringTheCurrentEntryIsRefused 'selectRow(... "live")'`; 5 failed, 2 passed.
- GREEN (`git apply fix.patch`, rebuild BUILD=0, same ctest): GREEN_EXIT=0 (`test-11-green.log`).
- Family, built and run: `RevisionsWorkflowTest RevisionsDocsTest RevisionTimelineTest RevisionRestoreCreatedFileUndoTest SessionCheckpointTest SessionCheckpointBudgetTest ProjectRevisionRestoreStagingTest CommandFormTest ControlCommandsSnapshot`: FAM=0, 9/9 passed (`test-12-family.log`).
- Gates: `feature_check.py` FEAT=0, RESULT: PASS, complexity and file-length "no new item in your files" (`feature-2.log`).
- Screenshots (test grabs the real dialog after the driven interaction; `ZENE_REVISIONS_SHOT=<stem> ctest -R RevisionsWorkflowTest`): `revisions-compare.png` (two rows, backup and live; readable lines "Identical: no / Size / Elements / Tags that differ") and `revisions-restored.png` (rev0 holding the replaced file, live, backup; "Restore: done", "Reloaded: yes").

## Unverified / not related

- `ControlUndoStructuralTranscript`, `ControlReversibilityTranscript` and `ControlHeadlessProjectOpen` fail in this build tree (`test-8-transcripts.log`: "the LADSPA host plugin 'ladspaeffect' is not in this build", "plugin.load returned no instance id", the tutorial fixture loading without errors). I did not run them against the base to prove they already fail there; their messages concern missing plug-ins, not revisions.
- Many `*Undo*`/`*Reversib*` ctest targets were "Not Run" (not built in this tree); I built only the revision, checkpoint and form family.
- One session event: the worktree was reset to HEAD mid-session once, losing uncommitted edits; I rewrote them and committed in steps.

## Self-check

- Regression test fails with the product change reverted and passes with it: RED_EXIT=8, GREEN_EXIT=0 (above).
- Deterministic: no timing, sleeps or races; every action is a synchronous button click or registry call; the recovery file is pointed at a nonexistent path so no autosave enters the list.
- Fix at the cause and complete: list (`RevisionTimeline.cpp`), command (`ControlCommandsRevisions.cpp`), session reload (`SessionCheckpoint.cpp`, the one place project.open's checkpoint step is built; `project.open`, the interface's open and script.run still use the unchanged paths), GUI summary (`RevisionComparisonText.cpp`), the Restore/list spec (`CommandLists.cpp`). Sibling `project.restore_revision` is untouched (file-only by its own contract).
- No collateral damage: defaults of `revisions.list` and `revisions.restore` unchanged; no project format change; the new undo step reuses the existing snapshot mechanism and budget; a `live` restore, which previously failed as an unknown id, is now a typed refusal.
- Sibling commands: `revisions.list` gains the optional `include_current` (default false, output unchanged without it); `revisions.restore` gains `reload` (default false) and refuses `live`; `revisions.compare` is untouched in behaviour (it already accepted `live` as `b`; only its description now says the list can show that row). No FALSE-POSITIVE/ALREADY-FIXED claim is made, so no contract-only citation is needed.
- Contract: updated in `data/manual/index.html`, `docs/KNOWN-LIMITATIONS.md`, `docs/REVISION-TIMELINE.md` and pinned by `RevisionsDocsTest`.

## Other findings

- Compare's element/tag counts cannot show a change inside an element (a mute); the text now says so. An attribute-level diff would be a separate feature (`mmpz-git diff` owns the musical diff).

Delegation: Haiku built and ran the first RED run (rate-limited afterwards); DeepSeek was tried once for the green build and could not see my uncommitted work, so I ran the remaining builds and tests myself.

## Round 3 (ratchet regression in the docs test)

The submit check reported `RevisionsDocsTest::theDocumentsNameTheProjectToolsListAndItsSources` as a new function over CCN 10. Fix, test file only: the trailing Compare/Restore/`live` assertions moved unchanged (same assertion text) into a new private slot `theDocumentsSayWhatCompareAndRestoreDo` (`tests/src/gui/RevisionsDocsTest.cpp`), which re-reads the manual and KNOWN-LIMITATIONS with the existing `readDoc`/`flattened` helpers. No product, doc or baseline change; `--reanchor` not run.

- Build: `cmake --build build --target RevisionsWorkflowTest RevisionTimelineTest RevisionRestoreCreatedFileUndoTest ProjectRevisionRestoreStagingTest RevisionsDocsTest -j4` EXIT=0 (`build-2.log`).
- Family: `cd build/tests && ctest -R Revision --output-on-failure` EXIT=0, 5/5 passed (`test-2.log`). `RevisionsDocsTest` runs 5 passed, 0 failed, 0 skipped (binary run directly, includes the new slot).
- Gates: `feature_check.py` EXIT=0, RESULT: PASS, complexity "no new item in your files" (`feature-1.log`). `tests/complexity-gate.sh --check` run by hand exits 2 because `lizard` is not installed in this session (`gate-1.log`); the check inside `feature_check.py` is the one I rely on.
- The product regression proof (RED_EXIT=8 without the product change, GREEN_EXIT=0 with it, `RevisionsWorkflowTest`) is from round 2 (above) and the product code is unchanged since.

Delegation (round 3): Haiku built the revision test targets and ran `ctest -R Revision` twice (first run built only one target, second built all five); I made the one edit and ran the gates myself.
