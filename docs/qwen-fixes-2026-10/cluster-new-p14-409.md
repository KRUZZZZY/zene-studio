FIXED

Cluster new-p14-409: dropping a parameter onto an automation lane may not be undoable.

## Verdict evidence

REAL. `AutomationTrackView::dropEvent` mutated the track twice with no journal checkpoint:
`src/gui/tracks/AutomationTrackView.cpp:82` created the clip (`getTrack()->createClip(pos)`,
which is only `new AutomationClip(this)` + `movePosition` at
`src/tracks/AutomationTrack.cpp:59-64`, and the Clip constructor adds it to the track) and
line 84 bound the model (`autoClip->addObject(mod)` - `src/core/AutomationClip.cpp:173-226`
seeds the first point and pushes the object under only the render-exclusion guard, no
checkpoint). A checkpoint is a pre-change snapshot (`src/core/ProjectJournal.cpp:268`
serialises the object at checkpoint time), so nothing was ever recorded for the drop.
The sibling createClip paths already checkpoint the track first:
`src/gui/tracks/TrackContentWidget.cpp:461` (paste, before createClip at 533) and `:626`
(mousePress, before createClip at 629); the automation drop was the only one missing it.
The association side is symmetric: `src/gui/clips/AutomationClipView.cpp:122` checkpoints
the clip before `removeObject`. `createClip`/`addObject` are shared with the loader
(`src/core/Track.cpp:212` `claimClipOrPreserveChild` creates then restores;
`src/core/AutomationClip.cpp:1475-1476` global clip) and with `resolveAllIDs`
(`:1500`), so the checkpoint belongs at this one callsite, not inside them.

## Fix

`src/gui/tracks/AutomationTrackView.cpp:82-85` (after the mod/ppb guards, inside the
`mod != nullptr && ppb > 0.f` branch, immediately before `createClip`):

```cpp
getTrack()->addJournalCheckPoint();
```

One pre-state Track checkpoint covers both mutations, because the seeded AutomationClip
(timeMap point seeded by `addObject` plus the `<object id>` link, serialised at
`src/core/AutomationClip.cpp:1254-1262`) lives inside the Track XML. Undo restores the
pre-drop Track (clip gone); `ProjectJournal::restoreStep` captures the post-drop Track
into the redo half, and on redo `Track::loadTrack` recreates the clip,
`AutomationClip::loadSettings` (`:1279-1280`) clears objects and queues the object id,
and `ProjectJournal::restoreState` (`src/core/ProjectJournal.cpp:87-90`, the
`automationclip` check) triggers `AutomationClip::resolveAllIDs()` to re-bind the
still-live model. The loaded timeMap is non-empty, so `addObject` does not re-seed.
No clip checkpoint, no action step, no `mergeCheckpointsFrom`. Scope kept to this
handler; the sibling `AutomationEditorWindow::dropEvent`
(`src/gui/editors/AutomationEditor.cpp:2246`) is a separate pre-existing gap, untouched.

## Regression test

`tests/src/gui/AutomationDropUndoTest.cpp` (registered in `tests/CMakeLists.txt` beside
`AutomationClipDisconnectTest`, with the offscreen property; listed in
`tests/fork-sources.txt` and `tests/upstream-modifications.txt`). It drives the real
application (`guitest::startGui`, journalling on), creates an AutomationTrack in the song
and takes the `AutomationTrackView` the queued `trackAdded` signal built for it, creates a
live `FloatModel` (an InstrumentTrack volume model, held across undo/redo), publishes the
real drag payload (`StringPairDrag::createMimeData("automatable_model", <jo_id>)`, mime
`application/x-zene-stringpair[-v2]` from `Clipboard::mimeType`), and sends a real
`QDragEnterEvent` + `QDropEvent` to the view. It asserts: `numOfClips()==1` and the clip's
`objects()` contains the model; `undoDepth()` increased by exactly 1; `undo()` ->
`numOfClips()==0`; `redo()` -> `numOfClips()==1` with the same model re-bound and its
seeded point intact (`valueAt(TimePos(0))` == the model's inverse-scaled value).
No sleeps, no wall-clock, no skips. An optional `ZENE_TEST_SHOT` grab of the lane view
produces the screenshot artifact below.

Round 2 (ci-compile): the drag-enter event is built with `QPoint(10, 10)`, matching the
`QDragEnterEvent(const QPoint&, ...)` constructor that Qt 5.15 (`qdragenterevent.html`,
5.15.18) and Qt 6.8.7 declare, and that Qt 6.12 still accepts (deprecated - use the
`QPointF` constructor there; the 6.12 docs declare only the `QPointF` form). The
`QPointF` form this test originally used compiles only on 6.12 and fails the Qt 5 CI
build, so the portable `QPoint` form is used; on this host it builds with no deprecation
warning in the log (`build-1.log`: no `deprecat`/`error:`/`warning:` lines). The drop
itself keeps `QDropEvent(QPointF, ...)`, which both 5.15 and 6.x declare. The QA lane
applied this one-line change (`ea41051a85`); this round re-verifies it: the test passes
with the fix and still fails with the product change reverted (below). Qt 5 was checked
against its API documentation, not built on this host.

Note on the harness shape: the reviewer's suggested bare `TrackContainerView` over the
song cannot host a track row - `src/gui/tracks/TrackContentWidget.cpp:89` connects to
`getGUI()->songEditor()->m_editor` in its constructor, so the first version of this test
segfaulted there (`test-red-1.log`, SIGSEGV in `TrackContentWidget`'s constructor).
The test therefore uses the real GUI (`guitest::startGui`), like
`AutomationClipDisconnectTest` and `AutomationLaneChildGuiTest`, and takes the view from
the arranger's `trackViews()`. Same drop, same assertions.

## Commands and EXIT codes

All logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-409.r1/logs`.
The first `cmake --build` reported "No rule to make target 'AutomationDropUndoTest'"
because the lane build tree was stale relative to the new registration; the next build
regenerated it (a plain `cmake -S . -B build` is refused by the bunny-guard - configuring
is the parent's job), after which the target exists.

RED (test written, product unfixed):
- `cmake --build build --target AutomationDropUndoTest -j4 > build-red-4.log 2>&1` EXIT=0
  (after fixing the test's own compile errors: `value()` on the concrete `FloatModel`,
  and the Qt6 `QPointF` drag-enter constructor - `build-red-3.log` EXIT=2 for those).
- `ctest -R AutomationDropUndoTest --output-on-failure > test-red-2.log 2>&1` EXIT=8:
  `FAIL! ... Actual (journal->undoDepth()): 0, Expected (depthBefore + 1): 1`
  at `AutomationDropUndoTest.cpp:181` - the dropped clip was created but nothing was
  journalled, exactly the defect.
- Bare-container attempt: `test-red-1.log` EXIT=8 (SEGFAULT, harness shape only - see above).

GREEN (one-line fix applied):
- `cmake --build build --target AutomationDropUndoTest -j4 > build-green-1.log 2>&1` EXIT=0
- `ctest -R AutomationDropUndoTest --output-on-failure > test-green-1.log 2>&1` EXIT=0 - Passed.
- Family: `ctest -R 'AutomationClipDisconnectTest|AutomationModeMenuTest|AutomationLaneChildGuiTest|AutomationDropUndoTest' > test-family-2.log 2>&1` EXIT=0 - 4/4 passed
  (`test-family-1.log` EXIT=8 was two unbuilt binaries, "Not Run", before they were built -
  `build-family-1.log` EXIT=0 - not a failure of the change).
- `cmake --build build --target zene -j4 > build-zene-1.log 2>&1` EXIT=0.

Procedure 4b (the test catches the defect):
- `git diff -- src/gui/tracks/AutomationTrackView.cpp > fix.patch` EXIT=0
- `git apply -R fix.patch` EXIT=0; rebuild `build-revert-1.log` EXIT=0;
  `ctest -R AutomationDropUndoTest > test-revert-1.log 2>&1` EXIT=8 - same FAIL
  (undoDepth 0 vs 1).
- `git apply fix.patch` EXIT=0; rebuild `build-restore-1.log` EXIT=0;
  `ctest -R AutomationDropUndoTest > test-restore-1.log 2>&1` EXIT=0 - Passed.

Screenshot (GUI entry point driven, resulting state captured):
- `ZENE_TEST_SHOT=.../shots/automation-drop-lane.png ./build/tests/AutomationDropUndoTest > test-shot-2.log 2>&1` EXIT=0.
  The grab is the lane view after the real drop: the "Automation track" row shows the
  purple dropped clip labelled "Default p...et>Volume" (the bound parameter). sha256
  `28834aca64195b74973ebf1f17c9a6cf1ecb677673d8778d982c45fb69d8a430`
  (in `proof.json`). An earlier full-window grab (`shots/automation-drop-after.png`,
  sha256 `c4b5c08b810494debfe86d8a9be42c708b62488fceed84ce10e082dd592e8d29`) showed the
  clip too small to read at the window's default size and was replaced by the lane grab;
  its file was deleted.

Gates:
- `python3 feature_check.py <worktree> > feature-check-1.log 2>&1` EXIT=0 - RESULT: PASS
  (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity and file-length all PASS; no new item).
  This first run was before the report was committed, when the new test file was still
  untracked, so the recipe-derived `tests/all-sources.txt` did not yet list it.
- After committing, `submit_check.py` (below) re-ran the gates and they FAILed on exactly
  that: `fork-sources`/`all-sources-reproduce` exit 1 - the recipe derives
  `tests/src/gui/AutomationDropUndoTest.cpp` and the manifest was missing it
  (`feature-check-2.log`, `build/feature-check/fork-sources.log`). Fixed by inserting the
  one derived line into `tests/all-sources.txt` in recipe (LC_ALL=C sort) order, between
  `AutomationClipDisconnectTest.cpp` and `AutomationEditorEditingTest.cpp`, then:
  `bash tests/all-sources-reproduce.sh > all-sources-reproduce-1.log 2>&1` EXIT=0
  ("REPRODUCES"), and `feature_check.py > feature-check-3.log` EXIT=0 - RESULT: PASS
  (all eight gates). The fix is in the second commit on this branch.

## Self-check

Filled after `submit_check.py` (see below); every "?" answered with evidence.

- Check: product diff is the single checkpoint at the drop callsite, nothing else moved.
  Evidence: `git diff --stat` - `src/gui/tracks/AutomationTrackView.cpp | 4 ++++`
  (3 comment lines + the call), `tests/CMakeLists.txt | 3 +++`, one line each in
  `tests/fork-sources.txt` / `tests/upstream-modifications.txt`, plus the new test file.
- Check: no checkpoint inside `createClip`/`addObject`, so loading, cloning and
  `resolveAllIDs` mint no dishonest steps. Evidence: the diff touches only
  `AutomationTrackView::dropEvent`; `claimClipOrPreserveChild`
  (`src/core/Track.cpp:212`), `globalAutomationClip` (`AutomationClip.cpp:1475`) and
  `resolveAllIDs` (`:1500`) are unchanged.
- Check: exactly one undo step (not two). Evidence: the test asserts
  `undoDepth() == depthBefore + 1` after one drop, and one `undo()` removes the clip.
- Check: redo re-binds the same live model and keeps the seeded point (no re-seed, no
  duplicate). Evidence: the test asserts `objects()` contains the model after redo and
  `valueAt(TimePos(0))` still equals the pre-drop inverse-scaled value; GREEN run passes.
- Check: realtime safety. Evidence: the change is GUI-thread-only (`dropEvent`), one
  journal serialisation on the control thread at drag-drop time; no audio-thread code,
  no new locks, no allocation on the render path. Nothing in `src/core` changed.
- Check: no control commands added. Evidence: diff adds none; `ControlCommandsSnapshot`
  canary untouched.
- Check: old projects load as before. Evidence: no format change - the checkpoint
  serialises the existing Track XML; the only product change is when that serialisation
  is captured. Family tests (incl. `AutomationLaneChildGuiTest`, which loads lanes) pass.
- Check: test has no skips, sleeps or races. Evidence: `AutomationDropUndoTest.cpp`
  contains no `QSKIP`/`QEXPECT_FAIL`/sleep; synchronisation is `processEvents()` for the
  queued view build, the same pattern as `AutomationLaneChildGuiTest`.
- Check: registration complete. Evidence: `tests/CMakeLists.txt` source entry +
  offscreen property, `tests/fork-sources.txt`, `tests/upstream-modifications.txt`
  (all end with a newline - verified `0a`), and `tests/all-sources.txt` carries the
  recipe-derived line (`bash tests/all-sources-reproduce.sh` EXIT=0, "REPRODUCES");
  feature_check fork-sources/all-sources PASS (`feature-check-3.log`).

## Other findings

- `AutomationEditorWindow::dropEvent` (`src/gui/editors/AutomationEditor.cpp:2246`) has the
  same missing-checkpoint shape for a drop onto an automation clip in the editor. Out of
  scope for this unit by the reviewer's instruction; noted for a follow-up.
- The unchecked `dynamic_cast<AutomationClip*>(clip)` dereference at
  `AutomationTrackView.cpp:87-88` is safe only because `AutomationTrack::createClip`
  always returns an `AutomationClip`; unchanged here (not the defect under fix).

Round 2 re-verification (r2 logs; `QPoint` drag-enter, assertions unchanged):
- `cmake --build build --target AutomationDropUndoTest -j4 > build-1.log 2>&1` EXIT=0,
  no deprecation/error/warning lines; `ctest -R AutomationDropUndoTest > test-1.log 2>&1`
  EXIT=0 - Passed (GREEN as submitted).
- Procedure 4b re-run against the fix base diff (`82f94f241d..HEAD`):
  `git diff ... -- src/gui/tracks/AutomationTrackView.cpp > fix.patch` EXIT=0,
  `git apply -R fix.patch` EXIT=0, rebuild `build-revert-1.log` EXIT=0,
  `ctest -R AutomationDropUndoTest > test-revert-2.log 2>&1` EXIT=8 - same FAIL
  (`undoDepth()` 0 vs 1, at `AutomationDropUndoTest.cpp:186`);
  `git apply fix.patch` EXIT=0, rebuild `build-restore-1.log` EXIT=0,
  `ctest -R AutomationDropUndoTest > test-restore-1.log 2>&1` EXIT=0 - Passed.
- Family `test-family-1.log` EXIT=0 (4/4); screenshot re-run `test-shot-1.log` EXIT=0,
  grab sha256 `28834aca64195b74973ebf1f17c9a6cf1ecb677673d8778d982c45fb69d8a430`
  (byte-identical to round 1; viewed again - the lane shows the purple dropped clip).
- Tree state: `git status --porcelain` empty; no `Testing/` directory exists in the
  worktree root. Round 1's review noted a pre-existing untracked `Testing/` left
  untouched; it is not present now (verified this session before any edit).

submit_check (round 1): `python3 submit_check.py <worktree> new-p14-409 >
submit-check-1.log 2>&1` EXIT=1 - PASS commits/report/tests/registration, FAIL gates
(the `tests/all-sources.txt` line above, since fixed), and five ASK items, each answered
in the Self-check section above with evidence:
- regression test fails reverted / passes applied: `test-revert-1.log` EXIT=8 vs
  `test-restore-1.log` EXIT=0 (also `test-red-2.log` EXIT=8 vs `test-green-1.log` EXIT=0).
- determinism: no sleeps/clocks; the only synchronisation is `processEvents()` for the
  queued view build; the model's value is injected (0.75) and read back by value.
- fix at the cause, siblings checked: the checkpoint sits at the drop callsite only;
  `createClip`/`addObject` shared paths (loader, global clip, resolveAllIDs) stay
  checkpoint-free; the symmetric disconnect checkpoint
  (`AutomationClipView.cpp:122`) and the paste/mousePress track checkpoints
  (`TrackContentWidget.cpp:461`, `:626`) already follow this shape.
- no collateral damage: no format change, no new limit/check, no control command; the
  checkpoint serialises the existing Track XML at the one moment it was previously
  never captured.
- verdict is FIXED (real defect), so the ALREADY-FIXED/FALSE-POSITIVE evidence item
  does not apply; the REAL evidence is at the top of this report.
