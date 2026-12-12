FIXED

# Cluster new-p8-172: Delete is disabled when no notes are selected

## Verdict and cause

REAL. The Notes menu announces its scope at `src/gui/noteeditor/NoteEditorMenus.cpp:240`
("Acting on all %n note(s) of the clip" when nothing is selected), and Copy/Cut/Duplicate
already follow that scope via the `scoped` object (`clip` + `scope`, `:244`, used at
`:171-175`). Delete was the exception: `fillNotesMenu` built its id list from
`notesInScope(m_state.clip, true)` - the selection only - and `fillEditMenu` disabled the
action when that list was empty, so in a clip with notes but no selection Edit > Delete
was greyed out instead of deleting the clip's notes.

Fix at the cause (`src/gui/noteeditor/NoteEditorMenus.cpp`):

- `:238-239` - the scoped notes are computed once (`notesInScope(m_state.clip, selection)`)
  and their count feeds the banner, so banner and Delete cannot disagree.
- `:245-247` - the ids handed to `fillEditMenu` are those scoped notes: the selection when
  some notes are selected, every note of the clip when none are.
- `:162,176-177` - `fillEditMenu`'s parameter is renamed `selected` -> `noteIds`, and Delete
  (`note.remove_many`, one undo step) is enabled exactly when `noteIds` is non-empty: enabled
  with a selection, enabled over the whole clip with none, disabled only in an empty clip.
- `:159-161` - the comment now states that scope and notes the Delete *key* exception below.
- `docs/NOTE-EDITOR.md:107-110` - the keyboard contract is spelled out: the Delete key
  removes the selection; Notes > Edit > Delete follows the menu's scope.

## Siblings checked

- Copy/Cut/Duplicate in the same submenu (`NoteEditorMenus.cpp:171-175`) already used the
  scoped object; unchanged.
- `fillMuteMenu` (`:410-422`) and `fillPitchCurveMenu` (`:323-349`) already build their note
  lists with `notesInScope(clip, noteScope() == "selection")` and disable on empty - the same
  pattern Delete now follows. `fillPlayMenus` (`:131-157`) likewise takes the scoped notes
  from the caller. No other Delete entry exists in the note editor (the toolbar's "Delete"
  is the Erase tool button, `NoteEditorToolbar.cpp:78`).
- The Delete *key* (`NoteCanvasKeys.cpp:94-100,124`, `deleteSelection()` over
  `selectedNotes()`) is intentionally **not** changed: `docs/NOTE-EDITOR.md` contracts it as
  removing the selection, with no whole-clip fallback (unlike Ctrl+C/X/B at
  `NoteCanvasKeys.cpp:140`), and a stray keypress deleting every note would be a new hazard
  unrelated to this finding, which names the menu entry. The menu, by contrast, states its
  scope in its banner before the user picks Delete.
- Erase strokes (`NoteCanvasInput.cpp:514-525`) and the item list
  (`ItemListNoteSources.cpp:171`) already pass explicit ids to `note.remove_many`; unchanged.

## Regression tests

`tests/src/gui/NoteEditorTest.cpp`, in the existing target, driven through the real Notes
menu (`notesMenu()` emits `aboutToShow`, the action is found by its `controlCommand` id via
the `editDeleteAction` helper at `:1288`, and triggered):

| Test (line) | Path | Without fix | With fix |
| --- | --- | ---: | ---: |
| `theEditDeleteDeletesEveryNoteWhenNothingIsSelected` (`:1075`) | no selection, 2 notes: Delete enabled, deletes both, one undo restores both | FAIL (`del->isEnabled()` false) | PASS |
| `theEditDeleteDeletesOnlyTheSelectedNotes` (`:1095`) | one note selected: deletes only it, the other survives, one undo restores | PASS | PASS |
| `theEditDeleteIsDisabledInAnEmptyClip` (`:1112`) | exhaustion: empty clip, Delete disabled | PASS | PASS |

Deterministic: synchronous menu build + trigger on the fixture clip; no sleeps, timers,
threads or wall clock. No skips added. Audio thread: nothing added there - the change is
menu construction on the GUI thread; `note.remove_many` already existed, no command was
added or changed (the ControlCommandsSnapshot canary is untouched), and the deletion stays
one undo step (asserted by the `undo()` checks). No save/load path changes: the ids are the
same `control::noteIdOf` values the selection path already sent.

## GUI evidence

The no-selection test captures the real Edit submenu beside the editor when
`ZENE_EVIDENCE_PNG` is set (existing `saveGrooveEvidence` helper): `logs/edit-delete-menu.png`,
sha256 `28cfce00e1349d3cb02dc6be4c865e6b47c5f1830d7462c97090c447925b4e47`. I opened the image:
the Edit menu shows Copy/Cut/Paste/Duplicate/Delete with **Delete Del** in enabled black
text, and beside it the editor with both notes (C5, E5) and nothing selected. The same test
then triggers that Delete action and asserts both notes are gone and one undo restores them
(`test-8-evidence-final.log`, EXIT 0).

## Commands and exit codes

Log folder (`LOG`): `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-172.r1/logs`.
Builds ran in the worktree; tests ran from `build/tests`. (`build-1-red.log` EXIT 2 was a
test-compile error - `QObject::property` takes `const char*` - fixed in the test helper;
`build-2-red.log` EXIT 0 is the RED build that follows.)

| Step | Command | EXIT | Log |
| --- | --- | ---: | --- |
| RED build | `cmake --build build --target NoteEditorTest -j4` | 0 | `build-2-red.log` |
| RED (3 new cases) | `./NoteEditorTest theEditDeleteDeletesEveryNoteWhenNothingIsSelected theEditDeleteDeletesOnlyTheSelectedNotes theEditDeleteIsDisabledInAnEmptyClip` | 1 | `test-1-red.log` - only the no-selection case fails, on `del->isEnabled()` |
| GREEN build | `cmake --build build --target zene NoteEditorTest -j4` | 0 | `build-3-green.log` |
| GREEN (3 new cases) | same three cases | 0 | `test-2-green.log` |
| GREEN family (first attempt) | `ctest -R '^(NoteEditorTest\|NoteEditorFlTest\|NoteEditorAccessibleSchemaTest\|NoteEditorStepInputTest)$' --output-on-failure` | 8 | `test-3-green-family.log` - the three sibling binaries were not built yet ("Not Run"), NoteEditorTest passed |
| build siblings | `cmake --build build --target NoteEditorFlTest NoteEditorAccessibleSchemaTest NoteEditorStepInputTest -j4` | 0 | `build-4-family.log` |
| GREEN family | same `ctest -R` | 0 | `test-4-green-family.log` - 4/4 passed |
| evidence capture | `ZENE_EVIDENCE_PNG=LOG/edit-delete-menu.png ./NoteEditorTest theEditDeleteDeletesEveryNoteWhenNothingIsSelected` | 0 | `test-5-evidence.log`, `test-8-evidence-final.log` |
| 4b: patch out | `git diff -- src/gui/noteeditor/NoteEditorMenus.cpp docs/NOTE-EDITOR.md > LOG/fix.patch` | 0 | `fix.patch` |
| 4b: revert | `git apply -R LOG/fix.patch` | 0 | |
| 4b: rebuild reverted | `cmake --build build --target zene NoteEditorTest -j4` | 0 | `build-5-reverted.log` |
| 4b: RED without fix | three cases as above | 1 | `test-6-reverted-red.log` - no-selection case fails again |
| 4b: reapply | `git apply LOG/fix.patch` | 0 | |
| 4b: rebuild restored | `cmake --build build --target zene NoteEditorTest -j4` | 0 | `build-6-reapplied-green.log` |
| 4b: GREEN with fix | three cases as above | 0 | `test-7-reapplied-green.log` |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` - all 8 PASS, RESULT: PASS |
| gates (after this report) | same command | 0 | `gates-2.log` - all 8 PASS, RESULT: PASS (4 changed files) |

Registration: no line added - `src/gui/noteeditor/NoteEditorMenus.cpp` is already in
`tests/fork-sources.txt` and `tests/src/gui/NoteEditorTest.cpp` in
`tests/upstream-modifications.txt`, and the gates above pass on that. No new file, no header
change.

## Round-3 proof linkage

- Proof manifest for this round: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-172.r3/logs/proof.json`
  (written after the in-repo commit carrying this paragraph, naming that commit; the product
  code it exercised is from `8d78832d3c` in its ancestry and is unchanged since).
- Screenshot recaptured from HEAD in this round:
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-172.r3/logs/edit-delete-menu.png`, sha256
  `28cfce00e1349d3cb02dc6be4c865e6b47c5f1830d7462c97090c447925b4e47` - opened this round: the
  Edit submenu shows Delete (Del) enabled in black beside the editor holding both notes
  (C5, E5) with nothing selected; the same test then triggers Delete and asserts both
  notes are gone and one undo restores them.
- RED/GREEN in this round (r3 logs): without the product change
  (`git apply -R …/r3/logs/fix.patch`, EXIT 0; rebuild EXIT 0) the three Edit-Delete cases
  exit **1** (`test-3-red.log`, failing only the no-selection case); with it reapplied
  (`git apply`, EXIT 0; rebuild EXIT 0) they exit **0** (`test-1-green.log`,
  `test-4-green.log`), and the NoteEditor ctest family exits **0** (`test-2-family.log`, 4/4).
- r1 proof copy: copying `proof.json` to
  `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-172.r1/logs/proof.json` was attempted in
  round 2 and failed with EXIT 1 ("Read-only file system") - stated here explicitly rather
  than assumed unnecessary; the r3 manifest above is the current proof record.

## Self-check

- **The regression test fails without the fix and passes with it.** Without: `test-1-red.log`
  and the 4b revert run `test-6-reverted-red.log` both EXIT 1, failing only
  `theEditDeleteDeletesEveryNoteWhenNothingIsSelected` at `NoteEditorTest.cpp:1086`
  (`del->isEnabled()` false), while the selection and empty-clip cases pass. With:
  `test-2-green.log` / `test-7-reapplied-green.log` EXIT 0, and the whole
  NoteEditorTest/Fl/AccessibleSchema/StepInput family passes (`test-4-green-family.log`, 4/4).
- **The test is deterministic.** It builds the real Notes menu (aboutToShow), triggers the
  real Delete action by its command id, and asserts on the clip's notes and one undo. No
  timing, sleep, race or random input; the fixture clip (2 notes, none selected) is set up
  by the existing `init()`.
- **The fix is at the cause and complete.** The cause was the selection-only id list built at
  the one caller of `fillEditMenu` (`NoteEditorMenus.cpp:245-247`); the fix passes the menu's
  scoped notes - the same list the banner counts. Every sibling in the menu was checked
  (Copy/Cut/Duplicate already scoped; Mute, Pitch Curve and Play On/Articulation already use
  `notesInScope(clip, selection)`), and the other Delete paths (key, erase stroke, item
  list) were reviewed: only the menu entry was wrong, per the documented contracts cited
  above. `docs/NOTE-EDITOR.md` was updated so the menu/key distinction is written down.
- **No collateral damage.** With a selection, Delete sends exactly the selected ids (tested,
  unselected note survives); in an empty clip it stays disabled (tested). Nothing is saved,
  loaded or serialised differently, no limit was added, and no command, schema or undo
  behaviour changed - `note.remove_many` receives the same id shape as before, just the
  scoped set. The ctest family (4/4) and all eight gates pass.
- **GUI change evidence.** The changed entry point was driven itself (the real Edit submenu
  action), and `logs/edit-delete-menu.png` (sha256 above) shows Delete enabled beside the
  two unselected notes before the trigger; the test log proves the trigger then deleted
  them and one undo restored them.
- **ALREADY-FIXED / FALSE-POSITIVE:** not claimed - verdict FIXED, reproduced red in this
  session before the fix (`test-1-red.log`).
- **Realtime/undo:** no audio-thread code touched; menu building is GUI-thread only. Undo
  stays the single `note.remove_many` step, asserted in both deletion tests. No control
  command added.

## Other findings

- The Delete key removing only the selection while the menu falls back to the whole clip is
  now an intentional, documented difference (`docs/NOTE-EDITOR.md:107-110`); if a future
  owner wants the key to follow the same scope, that is a deliberate contract change, not
  this bug.
