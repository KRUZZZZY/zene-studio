FIXED

## Verdict (split: positional-remap part already fixed on this branch, paste/duplicate part real and fixed here)

The finding has two halves; they do not have the same status on this branch.

### Already fixed: remove / cut / slice shifting the stored selection onto another note

The control selection store is no longer positional. `src/core/ControlEditSupport.cpp:254-256`
declares `s_selectedNoteIds` holding `Note::id()` values ("an id travels with its note
through a removal or a re-sort, a position names whichever note slides into it");
`selectNotes` at `:270-284` converts the caller's indices to ids at write time, and
`selectedNoteIndices` at `:293-302` maps those ids back to the clip's *current*
positions on every query. `note.remove` already relies on exactly this and says so for
every removal path (`src/core/ControlCommandsNotes.cpp:208-212`: "every surviving
selected note keeps its place and the removed one is simply no longer in the clip.
Every removal path relies on that - note.remove_many, note.slice and the clipboard
verbs shift the list as well."). So `note.remove_many`
(`src/core/ControlCommandsNoteClipboard.cpp:100-114`), `note.cut` (`:213-226`, same
`removeAll`) and `note.slice` (`:132-162`; the left half keeps the note and its id,
`:157-158`) cannot move the store onto a different note. Measured this session: the
pre-existing `NoteSelectionIdentityTest::removingAnEarlierNoteManyTimesKeepsTheSelectionOnTheSameNote`
(select middle of three, `note.remove_many` the first) **PASSED** in the red run
(`test-1-red.log:8`), before any change of mine.

### Real, fixed here: paste / duplicate set the flags but never updated the store

There are two representations of the control selection, and commands that change the
selection are expected to write both (the pattern in `note.select`,
`src/core/ControlCommandsNoteSelect.cpp:121,126`, and `note.step_input`,
`src/core/ControlCommandsNoteStepInput.cpp:202-206`):

- the notes' own `selected()` flags, read by `notes::scoped`
  (`src/core/ControlCommandsNoteShared.h:43-51`) - the clipboard's copy/cut/duplicate;
- the id store above, read by `roll.get_state` (`src/core/ControlEditSupport.cpp:400,409-415`)
  and by `control::scopeNotes` (`src/core/ControlNoteShared.cpp:49-65`), which backs
  the selection scopes of the note transform / scale / slide / randomize commands.

`addSelected` (`src/core/ControlCommandsNoteClipboard.cpp`, shared by `note.paste`
and `note.duplicate` - its only two callers) deselected every note and flagged the
new copies selected, but never called `control::selectNotes`. Measured this session
(red run): after copying the middle note, selecting the first, then `note.paste`,
`roll.get_state` still reported the *first* note (`note-14`) as the selection instead
of the pasted note (`note-21`) - `test-1-red.log:9`. The registration text promises
"The pasted notes become the selection" / "The copies become the selection", so the
store lagging the flags is the bug.

## Fix

`src/core/ControlCommandsNoteClipboard.cpp:228-266`: `addSelected` now collects the
`Note*`s it adds and, after adding them, calls
`selectNotes(clipIdOf(clip), *clip, indicesOfAdded(clip, added))` (new helper at
`:228-240`), so the store holds exactly the pasted/duplicated notes' ids - the same
sync `note.select`/`note.step_input` perform. Because the store keeps ids, the
`rearrangeAllNotes()` in `finish()` that runs afterwards cannot move it. No other
behaviour changes: same checkpoint (one undo step, taken by the callers as before),
same flags, same replies; selection is view state and is not journaled
(`note.select`'s rule), so undo semantics are unchanged. This code runs on the
control/UI thread in command handlers only - nothing new on the audio thread, no new
control commands, no project/save format change.

Siblings checked: `addSelected` has exactly two callers (`note.paste` at `:303`,
`note.duplicate` at `:333` in the fixed file), both covered by the one change.
`note.remove_many`/`note.cut`/`note.slice` needed no remap code (evidence above).

## Regression test

`tests/src/core/NoteSelectionIdentityTest.cpp::pasteAndDuplicateBecomeTheSelectionStoreSelection`
(existing test file for this store): three notes; select middle, `note.copy`
(scope selection); select first (store = first); `note.paste` at 96; assert
`roll.get_state`'s `selected_notes` is exactly the pasted note's id; then
`note.duplicate` (scope selection); assert `selected_notes` is exactly the
duplicated note's id. Deterministic: no timing, no sleeps; all state is driven
through the command surface and read back through `roll.get_state`.

Test matrix: normal path (paste, duplicate - the new test); failure path (empty
clipboard paste refused, copy with empty selection refused - pre-existing
`NoteEditingCommandsTest::theClipboardCopiesCutsPastesAndDuplicates`, still passing);
reconfiguration (paste into a different clip - same `addSelected` path, covered by
that pre-existing test's flag assertions; the store switch uses `clipIdOf(clip)`);
remove/cut/slice positional path (pre-existing
`removingAnEarlierNoteManyTimesKeepsTheSelectionOnTheSameNote`, passing);
audio-thread constraints (fix is in a control handler, control thread only);
platforms (no platform-specific code; existing targets build here).

## Commands run (all output in the run log folder; EXIT codes as printed)

- `cmake --build build --target NoteSelectionIdentityTest -j4 > .../logs/build-1-red.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^NoteSelectionIdentityTest$' --output-on-failure` (from `build/tests`) `> .../logs/test-1-red.log 2>&1; echo EXIT=$?` -> EXIT=8
  (new test FAIL: "after note.paste roll.get_state reported selected note \"note-14\", but the pasted note \"note-21\" was promised as the selection", `test-1-red.log:9`; the pre-existing remove_many test PASSED, `:8`)
- `cmake --build build --target NoteSelectionIdentityTest -j4 > .../logs/build-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^NoteSelectionIdentityTest$' --output-on-failure > .../logs/test-2-green.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target zene NoteEditingCommandsTest ControlEditCommandsTest NoteShapeValidationTest -j4 > .../logs/build-3-family.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^(NoteSelectionIdentityTest|NoteEditingCommandsTest|ControlEditCommandsTest|NoteShapeValidationTest)$' --output-on-failure > .../logs/test-3-family.log 2>&1; echo EXIT=$?` -> EXIT=0 (4/4 passed)
- Proof the test catches the bug (step 4b):
  - `git diff -- src/core/ControlCommandsNoteClipboard.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
  - rebuild `> .../logs/build-4-reverted.log` -> EXIT=0; `ctest -R '^NoteSelectionIdentityTest$' > .../logs/test-4-reverted.log 2>&1; echo EXIT=$?` -> EXIT=8 (FAIL without the fix)
  - `git apply .../logs/fix.patch; echo EXIT=$?` -> EXIT=0
  - rebuild `> .../logs/build-5-reapplied.log` -> EXIT=0; `ctest -R '^NoteSelectionIdentityTest$' > .../logs/test-5-reapplied.log 2>&1; echo EXIT=$?` -> EXIT=0 (PASS with the fix)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p14-34 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0
  (RESULT: PASS - fork-sources, all-sources-reproduce, no-upstream-regression,
  check-namespace, no-tautology, doc-figures, complexity and file-length all PASS,
  `feature-check-1.log:2-10`). No registration change needed: the product file is
  already in `tests/fork-sources.txt:1874` and the test file already builds/runs as
  ctest #92; no header changed, no new file added.

## Other findings (observed, not fixed here)

- Two other commands change selection flags without writing the store, the same
  pattern as the fixed bug but outside this finding's file: `selectOnly` in
  `src/core/ControlCommandsNoteRecord.cpp:214-218` (record take) and the batch
  restore in `src/core/ControlCommandsNoteAcross.cpp:189-192`. Whether their
  selections are meant to reach `roll.get_state`/store-scoped commands is a separate
  contract question; left untouched.

## Self-check

Answers to the submit_check ASK items, with the evidence above:

- *"The regression test FAILS with your product change reverted and PASSES with it
  (exit codes)."* Yes, measured twice. Red (no product change):
  `ctest -R '^NoteSelectionIdentityTest$'` -> EXIT=8 (`test-1-red.log`, FAIL at the
  paste assertion, line 9 of the log). Green (fix applied): same command -> EXIT=0
  (`test-2-green.log`). Step 4b re-proof: `git apply -R fix.patch`, rebuild EXIT=0,
  ctest EXIT=8 (`test-4-reverted.log`); `git apply fix.patch`, rebuild EXIT=0, ctest
  EXIT=0 (`test-5-reapplied.log`). Family (NoteEditingCommandsTest,
  ControlEditCommandsTest, NoteShapeValidationTest + this one) 4/4 PASS, EXIT=0
  (`test-3-family.log`).
- *"Deterministic: no wall-clock timing, sleeps or races."* The test drives only the
  synchronous control commands (`note.add/select/copy/paste/duplicate`,
  `roll.get_state`) and asserts on their replies; no sleeps, timers, threads or
  injected-time seams are involved. Note positions/ids are created by the commands
  themselves.
- *"Fix at the cause and complete: every caller and sibling checked."* The cause is
  in `addSelected`, the one helper both selection-promising callers share
  (`note.paste` `:303`, `note.duplicate` `:333` - its only two callers, verified by
  searching `addSelected` across the tree). Fixing it there covers both. Siblings in
  the same file (`remove_many`, `cut`, `slice`) were checked and need no change:
  the store is id-based (evidence in the verdict section). The two flag-only setters
  outside this file are listed under Other findings, deliberately untouched.
- *"No collateral damage: old projects/save data, limits."* No saved format, schema
  or command registry change (feature_check PASS, including no-upstream-regression);
  no new limit or check was added - `selectNotes` is called with indices of notes
  just added to this clip, all in range by construction (out-of-range indices are
  dropped by `selectNotes` anyway, `ControlEditSupport.cpp:273-279`). Undo still
  takes exactly the one checkpoint the callers already took; selection is view
  state and is not journaled, as in `note.select`.
- *"If ALREADY-FIXED/FALSE-POSITIVE: the code that shows it."* The overall verdict
  is FIXED, but the remove/cut/slice half of the finding was already fixed on this
  branch, shown by `src/core/ControlEditSupport.cpp:254-256,270-284,293-302`
  (id-based store), `src/core/ControlCommandsNotes.cpp:208-212`, and the passing
  pre-existing test recorded in `test-1-red.log:8`.
