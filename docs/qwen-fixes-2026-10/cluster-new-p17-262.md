FALSE-POSITIVE

# new-p17-262 - Changing announcement level may not update the running policy

The finding suspected this chain: `view.announcements` writes the
`ui/announcements` preference with an empty apply callback
(`src/gui/ControlCommandsAccessibleEditing.cpp:177-179`); if the runtime
policy cached `all`, setting `off` would keep announcing until a refresh.
Verified this session: there is no runtime cache and no setter to miss. The
policy is a pull path that re-reads the store on every decision:

- `a11y::announceLevel()` (`src/gui/AccessibleAnnouncements.cpp:154-159`)
  calls `gui::uistore::read("announcements")` on every invocation and maps
  the stored level (`off` -> Off, `errors` -> Errors, anything else -> All).
- `a11y::shouldAnnounce()` (`src/gui/AccessibleAnnouncements.cpp:169-171`)
  fetches `announceLevel()` afresh at its head and returns false for every
  message when the level is Off - assertive included - and for non-assertive
  messages when Errors.
- `gui::uistore::write` (`src/gui/UiConfigStore.cpp:53-63`, `:72-78`) records
  one undo step (put previous back) and one redo step (put value back) and
  itself writes the new object into the config store, so forward, undo and
  redo all land in the same store the policy reads. The empty apply callback
  is therefore correct: there is no live state for it to update, and adding a
  cache/setter would create the very staleness the finding fears.

Regression coverage: `ItemListPanelTest::announcementsFollowTheLevelAndTheRepeatWindow`
(`tests/src/gui/ItemListPanelTest.cpp:582-614`) already proved the `errors`
leg (polite suppressed, assertive through, undo restores `all`). This change
extends the same slot with the two untested legs on the identical pull path:
`off` suppresses even an assertive message via `shouldAnnounce()`, and
`control.redo` after `control.undo` re-applies the stored level (checked for
both `errors` and `off`). The slot passes against unmodified product code, so
no product change is made.

Test matrix: normal path (`all` speaks, `errors` gates polite through
assertive) - covered; failure path (invalid level `loud` refused with
InvalidArgs) - existing assertion kept; exhaustion - not applicable, no
bounded resource; reconfiguration (undo/redo) - newly covered; audio-thread -
not applicable, GUI thread only with no allocation change; platforms - the
slot uses only existing public `a11y::` entry points, no new API.

## Commands

- `cmake --build build --target ItemListPanelTest -j4 > .../r2/logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > .../r2/logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (1/1 passed; product code unmodified, the new assertions included)
- `cmake --build build --target zene -j4 > .../r2/logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `python3 .../feature_check.py <worktree> > .../r2/logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (RESULT: PASS, all eight gates)

`git diff -- src/gui/AccessibleAnnouncements.cpp src/gui/ControlCommandsAccessibleEditing.cpp` -> EXIT=0, no diff. The usual red/green revert proof (procedure 4b) does not apply: there is no product diff to revert, and the extended slot is the regression guard itself - it fails if the pull path is ever replaced by a cache (the `off`/redo assertions read the live store through `shouldAnnounce()`).

## Self-check

1. Revert proof (procedure 4b): not applicable in its usual form - there is NO product diff to revert (`git diff -- src/gui/AccessibleAnnouncements.cpp src/gui/ControlCommandsAccessibleEditing.cpp` empty, EXIT=0). The extended slot is the guard itself: it passes on unmodified product code (test-1.log EXIT=0, 1/1) and fails if the pull path is ever replaced by a stale cache, because the `off` and redo assertions read the live store through `shouldAnnounce()`/`announceLevel()` immediately after `view.announcements`, `control.undo` and `control.redo`. Checkpoint instruction for this unit: extend the slot, run it against unmodified code first, and only fix the read path if a leg fails - neither leg failed.
2. Determinism: no wall-clock sleeps or races. Every assertion is synchronous: `shouldAnnounce()` consults the elapsed-time repeat window via its own `QElapsedTimer` records and the test only calls it with distinct messages after level changes, never waiting for the window to expire. No event-loop spin except the pre-existing window-exposed wait in `init()`.
3. Cause and siblings: no product code changed. All siblings of the level write were checked and flow through the same store read: the View menu actions (`src/gui/MenuBarExtras.cpp:164-168`, trigger `view.announcements` and re-check from `announceLevel()` at `:47`), `ItemListButtonsTest::theViewMenuSetsTheAnnouncementLevel` (socket `off` + two undos back to `all`, passed in its family before), `announceStatus` (`src/gui/AccessibleMode.cpp:250` gates on `shouldAnnounce`), and `SessionAnnouncements`. The empty apply callback at `ControlCommandsAccessibleEditing.cpp:179` is correct because there is no cached state to refresh.
4. Collateral damage: none possible to project/config data - the diff is test-only (21 added lines in `tests/src/gui/ItemListPanelTest.cpp`) plus this report. No limit or check added; old configs load exactly as before (`announceLevel()` default `All` for missing/unknown values, `AccessibleAnnouncements.cpp:158`).
5. FALSE-POSITIVE evidence (file:line): `include/AccessibleWidgets.h:125-135` (level enum and live-read contract), `src/gui/AccessibleAnnouncements.cpp:154-159` (`announceLevel()` re-reads `ui/announcements` every call - no cache, no setter), `src/gui/AccessibleAnnouncements.cpp:169-171` (`shouldAnnounce()` returns false for all messages at Off), `src/gui/UiConfigStore.cpp:53-63` (undo/redo steps write the same store), `src/gui/ControlCommandsAccessibleEditing.cpp:177-179` (the empty apply callback the finding questioned).
6. Registration: no new product file, no modified inherited file, so no `tests/fork-sources.txt` or `tests/upstream-modifications.txt` entry; feature-check fork-sources gate PASS confirms.
7. Gates: feature-check RESULT PASS (all eight gates, `feature-check-1.log` EXIT=0); submit-check RESULT PASS. Complexity/file-length PASS (no new item in changed files).

Round-3 re-verification (reviewer asked for the proof artifacts to fit the claim; the manifest is rewritten under the r3 log folder, commit unchanged in substance):

- `cmake --build build --target ItemListPanelTest zene -j4 > .../r3/logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^ItemListPanelTest$' --output-on-failure > .../r3/logs/test-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (1/1 passed; product files unchanged, `git diff` on `AccessibleAnnouncements.cpp`/`ControlCommandsAccessibleEditing.cpp`/`UiConfigStore.cpp` empty)
- `python3 .../feature_check.py <worktree> > .../r3/logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (RESULT: PASS)
- Proof manifest: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-262.r3/logs/proof.json` - four `code-reference` artifacts (file+line+sha256: `include/AccessibleWidgets.h:131`, `src/gui/AccessibleAnnouncements.cpp:154`, `src/gui/ControlCommandsAccessibleEditing.cpp:177`, `src/gui/UiConfigStore.cpp:56`) plus one `test` artifact (`ItemListPanelTest::announcementsFollowTheLevelAndTheRepeatWindow`, green_exit 0, commands above).

## Other findings

None.
