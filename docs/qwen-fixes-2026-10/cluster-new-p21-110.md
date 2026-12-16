FALSE-POSITIVE

# Cluster new-p21-110: PatternStore view-found removal path

## Verdict

FALSE-POSITIVE. The finding claims that when `removeFromContainer`
(`src/core/ControlTrackCreation.cpp:72-91`) finds a matching `TrackView` it calls
`editor->deleteTrackView(view)` and "returns, never deleting the `Track` and never removing it from
`container->tracks()`". That premise is false on this branch: `deleteTrackView` deletes the track, and
the track's destructor removes it from the container. No product code was changed; a regression guard
test was added (see below).

## Evidence

- `src/core/ControlTrackCreation.cpp:72-91` — `removeFromContainer()`. The view-found branch
  (`:81-86`) calls `editor->deleteTrackView(view)`, then `updatePatternEditor(container)`, then
  returns. The fall-through branch (`:89-90`) is `delete track; updatePatternEditor(container);`.
  The doc comment at `:70-71` already states the contract: "its view first, then the track".
- `src/gui/editors/TrackContainerView.cpp:475-486` — `TrackContainerView::deleteTrackView( TrackView * _tv )`:
  ```cpp
  Track * t = _tv->getTrack();
  removeTrackView( _tv );
  delete _tv;

  Engine::audioEngine()->requestChangeInModel();
  delete t;
  Engine::audioEngine()->doneChangeInModel();
  ```
  This is a slot on the base class (`include/TrackContainerView.h:161`, non-virtual) and
  `gui::PatternEditor` (the `m_editor` type, `include/PatternEditor.h:43`, `:92`) does not override
  it. So the call at `ControlTrackCreation.cpp:83` destroys the view AND deletes the track `t`
  (which is exactly the `track` argument, since the loop matches `view->getTrack() == track`).
- `src/core/Track.cpp:445-474` — `Track::~Track()`: deletes the track's clips, then
  `m_trackContainer->removeTrack( this )` (`:472`). `TrackContainer::removeTrack`
  (`src/core/TrackContainer.cpp:336-366`) erases the pointer from `m_tracks`, renumbers the
  container indices, marks the song modified and emits `trackRemoved()`. So after
  `deleteTrackView`, `container->tracks()` no longer contains the track: no leak, no dangling
  pointer.
- The sibling path has the identical shape and is the established product order:
  `control::removeTrack` (`src/core/ControlEditSupport.cpp:462-472`) finds the SongEditor view and
  calls `editor->deleteTrackView(view)` and returns; its contract is documented at
  `include/ControlEdit.h:150-154` ("the view first ... then the track"). The header at
  `include/ControlEdit.h:146-148` names the same `TrackContainerView::deleteTrackView` order. The
  two removal paths are therefore consistent, not divergent.
- `git blame` confirms both halves are long-standing, not a recent fix: the `removeFromContainer`
  view-found branch is commit `26bc70650` (2026-10-20, the new-p14-343-port round 1), and
  `deleteTrackView`'s `delete t;` is commit `2d529be8af` (2016-08-17). The behaviour the finding
  hypothesises ("if `deleteTrackView` only destroys the view") does not occur at any point in this
  history: `deleteTrackView` has always deleted the track.

### Sibling checks (no matching defect found)

- `TrackContainerView::clearAllTracks()` (`TrackContainerView.cpp:543-552`) and
  `removeAllTrackViews()` (`:162-169`) delete views only, by design, while the container's own
  `clearAllTracks()` (`TrackContainer.cpp:419-437`) then deletes the tracks — two halves of a
  wholesale clear, not the per-track path. `TrackView::close()` (`TrackView.cpp:368-372`) likewise
  only removes the view from the list; it is the deferred self-close triggered by
  `destroyedTrack()` (`TrackView.cpp:161`, `:384`), i.e. it runs because the track is already dying.
- `PatternEditor::removeViewsForPattern(int)` (`PatternEditor.cpp:153-159`) removes clip views for
  a pattern; it does not touch tracks. Its callers (`PatternTrackView.cpp:64`, `:73`) run from the
  pattern track's own destructor/close.
- The PatternStore fallback in `removeFromContainer` cannot null-dereference `m_editor`:
  `PatternEditorWindow` constructs `m_editor` in its initializer list (`PatternEditor.cpp:345-347`),
  so a non-null `patternEditor()` implies a non-null `m_editor`. (`PatternEditor::updateMaxSteps()`
  at `PatternEditor.cpp:279-295` would dereference a null clip for a track with no clip at the
  current pattern, but that is a different function and a different precondition; see Other
  findings.)

## Change made

- `tests/src/gui/ArrangerFileDropTest.cpp` — new slot declaration
  `undoingAPatternEditorCopyWithAViewRemovesTheTrackFromTheStore` (body in the Parts header, below):
  Ctrl-drags a track copy into the Pattern Editor (one undo step, one PatternStore row), waits one
  turn so the copy's row exists, then undoes and asserts the store and the editor's row lists are
  back to their pre-copy sizes and that `QPointer`s to both the copy and its view are null. This is
  the exact view-found path `removeFromContainer` takes on undo.
- `tests/src/gui/ArrangerFileDropTestParts1.h` — the slot's body. It lives there (with the
  new-p14-350 locked-track cases) because the inline body pushed `ArrangerFileDropTest.cpp` from
  590 to 637 lines, and the file-length gate fails any NEW file over 500 lines: the first
  submission failed that gate (`submit-check-1.log`: `NEW: new file over 500 lines:
  tests/src/gui/ArrangerFileDropTest.cpp (517)` as measured by the gate's counter). Moving the
  body to the already-registered Parts header — the file's own established pattern for exactly
  this problem — brings the gate back to PASS (commands 11–14 below).
- `tests/upstream-modifications.txt` (last line): registration of that test-file change.
- No product file changed. Adding the finding's suggested `removeTrack`+`delete` after
  `deleteTrackView` would double-delete the (already freed) track.

## Commands and exit codes

All logs are in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-110.r1/logs/`.
`ctest` was run from `build/tests` (the guard refuses any other directory).

| # | Command | EXIT | Result |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ArrangerFileDropTest -j4` (test only, product unchanged) | 0 | `build-1.log`; built with only the pre-existing `QDragEnterEvent` deprecation warnings |
| 2 | `ctest -R '^ArrangerFileDropTest$' --output-on-failure` (from `build/tests`) | 0 | `test-1.log`: `ArrangerFileDropTest ... Passed 4.81 sec` |
| 3 | `./ArrangerFileDropTest undoingAPatternEditorCopyWithAViewRemovesTheTrackFromTheStore -v2` | 0 | `test-2-single.log`: the new slot passes; `Totals: 3 passed, 0 failed` |
| 4 | **Mutation** (simulate the finding): replace `delete t;` in `deleteTrackView` with `(void)t;`, rebuild, run the new slot | 1 | `build-2-mutation.log` EXIT=0; `test-3-mutation-red.log`: `FAIL! ... Compared values are not the same. Actual (store->tracks().size()): 1, Expected (storeTracks): 0` at `ArrangerFileDropTest.cpp:618` — the guard catches the alleged defect (leaked track still in the store) |
| 5 | `git checkout -- src/gui/editors/TrackContainerView.cpp`, rebuild `ArrangerFileDropTest` | 0 | `build-3-restored.log`; `git diff --stat` shows only the test file |
| 6 | `ctest -R '^ArrangerFileDropTest$' --output-on-failure` (from `build/tests`) | 0 | `test-4-green.log`: `ArrangerFileDropTest ... Passed 6.48 sec` |
| 7 | `cmake --build build --target zene TrackViewDeferredLifetimeTest ControlEditCommandsTest -j4` | 0 | `build-4-family.log` |
| 8 | `ctest -R '^(TrackViewDeferredLifetimeTest\|ControlEditCommandsTest)$' --output-on-failure` (from `build/tests`) | 0 | `test-5-family.log`: both passed |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1-feature-check.log`: all 8 rows PASS, `RESULT: PASS` (measured against the uncommitted diff; see command 10) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-110` (after committing) | 1 | `submit-check-1.log`: `FAIL gates (feature_check.py) - NEW: new file over 500 lines: tests/src/gui/ArrangerFileDropTest.cpp (517)`. The gate compares against the branch base, so the inline body tripped it once committed. Body moved to Parts1.h (see Change made) |
| 11 | `cmake --build build --target ArrangerFileDropTest -j4` (relocated body) | 0 | `build-5-parts.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (relocated) | 0 | `gates-2-parts.log`: all 8 rows PASS, `RESULT: PASS` |
| 13 | `ctest -R '^ArrangerFileDropTest$' --output-on-failure` (from `build/tests`, relocated) | 0 | `test-6-parts-green.log`: `Passed 53.14 sec` |
| 14 | Mutation re-run on the relocated test (same `delete t;` removal) | 1 | `build-6-mutation2.log` EXIT=0; `test-7-mutation2-red.log`: `FAIL! ... Actual (store->tracks().size()): 1, Expected (storeTracks): 0` at `ArrangerFileDropTestParts1.h:117`. Restored: `build-7-restored2.log` EXIT=0, `test-8-parts-green2.log`: `Passed 7.41 sec` EXIT=0 |

RED/GREEN (procedure step 4b) does not apply in its usual form: there is no product change to
revert. The guard passes on the unchanged product code (commands 2–3, 6) and fails when the
alleged defect is simulated by removing `delete t;` from `deleteTrackView` (command 4), which is
the mutation equivalent of reverting the (non-existent) fix. It is a contract guard, not
regression proof against a product diff — the same treatment as cluster new-p16-289.

Affected family: `ArrangerFileDropTest` (the file changed), plus `TrackViewDeferredLifetimeTest`
(the `deleteTrackView` lifetime suite) and `ControlEditCommandsTest` (the `track.remove` /
`deleteTrackView`-order suite). All passed (commands 6, 8, 13, 14). No other target needed
rebuilding: no product file changed.

Completion check: `python3
/home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-110` — first run
EXIT=1 on the file-length gate (command 10 above); after the relocation and amend, EXIT=0
(`submit-check-2.log`): commits PASS, working tree clean PASS, report PASS, tests added or changed
PASS (claim-only closure), gates PASS, `RESULT: PASS - submit`. The five ASK items the check prints
are answered in the Self-check section below (items 1–5).

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Not
   applicable as stated: there is no product change. The guard passes on the unchanged code
   (EXIT 0, commands 2, 3, 6, 13). To prove it is not vacuous I applied the finding's hypothetical
   defect — removed `delete t;` from `TrackContainerView::deleteTrackView`
   (`src/gui/editors/TrackContainerView.cpp:484`) — rebuilt (EXIT 0) and ran the new slot: it
   FAILED with EXIT 1 (`test-3-mutation-red.log`, store size 1 vs expected 0), and again after the
   body was relocated to `ArrangerFileDropTestParts1.h:117` (`test-7-mutation2-red.log`, EXIT 1).
   Restored, it passes again (EXIT 0, commands 6, 14).
2. **Deterministic.** Yes. The test sends fixed `QDragEnterEvent`/`QDropEvent` at a fixed point on
   the offscreen platform with the track's own saved state as the payload (`trackCopyDrag`, the
   same helper the neighbouring copy tests use), and flushes posted events with
   `processEvents()`/`sendPostedEvents()` — no wall-clock timing, sleeps, timers or threads. The
   `QPointer` assertions are the synchronisation seam: they only become null when the objects are
   actually destroyed.
3. **The fix is at the cause and complete.** No fix: the cause does not exist.
   `ControlTrackCreation.cpp:83` → `TrackContainerView.cpp:479-484` (view, then `delete t`) →
   `Track.cpp:472` (container erase) is one consistent chain, identical in shape to the Song path
   at `ControlEditSupport.cpp:469`. Every sibling was read (see Evidence): `clearAllTracks`,
   `removeAllTrackViews`, `TrackView::close`, `PatternEditor::removeViewsForPattern` — none is a
   second instance of "view deleted, track leaked".
4. **No collateral damage.** No product code changed, so old projects, saved data and every caller
   behave exactly as before. No limit or check was added.
5. **Verdict evidence (ALREADY-FIXED / FALSE-POSITIVE).** `src/core/ControlTrackCreation.cpp:72-91`,
   `src/gui/editors/TrackContainerView.cpp:475-486`, `src/core/Track.cpp:445-474`,
   `src/core/TrackContainer.cpp:336-366`, `include/ControlEdit.h:150-154`,
   `src/core/ControlEditSupport.cpp:462-472`. The finding's own conditional ("**If**
   `deleteTrackView` only destroys the view") is the part that is false.
6. **Audio thread.** Nothing was added to any audio path; no product file changed. The test runs
   only in the test binary.
7. **Old projects load and render as before.** Unchanged: no product code.
8. **Portability.** The test uses only `QVERIFY`/`QCOMPARE`/`QPointer` idioms already in the file;
   no Qt-6-only API, no `std::filesystem`, no POSIX paths.
9. **Sibling commands.** No command files changed, so no sibling-command check applies. No new
   control command was added (the canary is untouched).

## Other findings

- `PatternEditor::updateMaxSteps()` (`src/gui/editors/PatternEditor.cpp:279-295`) dereferences
  `track->getClip(m_ps->currentPattern())` without a null check, after the comment at `:282-283`
  ("Don't create Clips here if they don't exist") refers to `lengthOfPattern`, not this function.
  A PatternStore track with fewer clips than the current pattern would crash here. This is a
  different function and precondition from the finding (the `removeFromContainer` path requires
  the editor's `m_editor`, which is always constructed, and the undo lookup supplies a live
  track), so it is noted, not fixed, in this unit.
