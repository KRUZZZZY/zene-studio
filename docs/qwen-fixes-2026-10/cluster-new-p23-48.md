FIXED

## Verdict evidence

The reported mismatch is real at the helper-contract level, and round 2
corrects the round-1 implementation's own flaw.

Original defect:

- `src/core/ControlGrooveSupport.cpp:280` (`snapshotNotes`) skipped null
  notes, while `addMoveCounts` compared by the original clip index. With a
  null at index 1 and a moved note behind it, the moved note was compared
  with the preceding note's before-state.
- The same index comparison was exposed to the callers' post-edit
  `rearrangeAllNotes()` calls: `groove.apply` at
  `src/core/ControlCommandsGrooveEdit.cpp:269`, `groove.quantize` at
  `src/core/ControlCommandsGrooveEdit.cpp:375`, and `note.randomize` at
  `src/core/ControlCommandsNoteRandom.cpp:386`. A note could be compared
  with a different note after sorting even when no position changed.

Round-1 flaw corrected here:

- Round 1 keyed the snapshot by `Note::id()`. A project file can carry two
  distinct notes with the same id: `Note::setId` accepts any nonnegative
  value a file spells (`src/core/Note.cpp:712`), so the first-match lookup
  compared a note against another note's before-state and reported a move
  that never occurred.

Fix:

- `include/ControlGrooveSupport.h:142`: `NoteSnapshot` now stores the note
  objects themselves (`const Note*`) alongside positions and velocities.
- `src/core/ControlGrooveSupport.cpp:280`: `snapshotNotes` stores one entry
  per clip slot, including a placeholder for a null.
- `src/core/ControlGrooveSupport.cpp:305`: `addMoveCounts` matches each
  current note by object pointer and skips nulls consistently. The snapshot
  is short-lived (taken before one edit, consumed by the count that follows
  it while the note objects are alive), so the pointer is an exact key that
  neither an index, a sort, nor a duplicate id can shift.

Visibility note: a null note cannot be produced through the public
`MidiClip` writers (`addNote`, clone, load, and linked mirroring all insert
real `Note*` objects), and `resolveGrooveClip` rejects only an empty clip.
The null case is therefore exercised directly through the helper contract
in the regression test; the reordering and duplicate-id cases are reachable
through real clips and loaded files.

## Regression tests

In `tests/src/core/ControlGrooveCommandsTest.cpp`:

- `nullNoteDoesNotShiftSnapshotCounts`: inserts a null at clip index 1,
  moves the following real note, and asserts exactly one position move, one
  velocity move, and one moved note. The snapshot-size and per-index
  position/velocity assertions from round 1 are retained verbatim.
- `reorderedNotesStillCompareByIdentity`: swaps the first and last notes
  without changing their positions or velocities and asserts all three move
  counts remain zero.
- `duplicateNoteIdsStillCompareByObject` (new in round 2): gives two
  distinct notes the same id, swaps them, and asserts all three move counts
  remain zero. On the round-1 ID-keyed code this test failed with
  `positions_moved` 1 instead of 0.

Test matrix covered:

- Normal path: unchanged notes and one changed note behind a null.
- Reconfiguration paths: note order changed by rearrangement, and two
  distinct notes sharing one id.
- Failure/negative path: moved counts are not inflated by comparing a note
  with a neighbour or with the other holder of its id.
- Audio thread: no product code in this change runs on the audio thread;
  the helpers are control-command reporting helpers and add no lock, log,
  wait, or realtime allocation.
- Undo/commands: no command was added or removed; the existing
  checkpoint/undo behaviour is unchanged.

## Exact commands and EXIT codes

Builds and tests were logged under
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-48.r2/logs`.

1. RED for the duplicate-ID regression on the round-1 code:
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-red-duplicate-id.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=8`
   - `duplicateNoteIdsStillCompareByObject` reported `FAIL!`.

2. GREEN after switching the snapshot key to the note objects:
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-green-1.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

3. Product and sibling builds/tests:
   - `cmake --build build --target zene ControlNoteScaleVerbsTest ControlNoteNoOpUndoTest -j4 > .../logs/build-siblings-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^(ControlNoteScaleVerbsTest|ControlNoteNoOpUndoTest)$' --output-on-failure > .../logs/test-siblings-1.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

4. Formal RED/GREEN proof with the saved round-2 product patch:
   - `git diff -- src/core/ControlGrooveSupport.cpp include/ControlGrooveSupport.h > .../logs/fix.patch; echo EXIT=$?` -> `EXIT=0`
   - `git apply -R .../logs/fix.patch > .../logs/revert-apply.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-red-proof.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-red-proof.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=8`
   - `git apply .../logs/fix.patch > .../logs/reapply.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `cmake --build build --target ControlGrooveCommandsTest zene -j4 > .../logs/build-green-proof.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-green-proof.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

5. Gates:
   - `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-48 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - Result: `RESULT: PASS`, including fork-sources, all-sources,
     upstream-regression, namespace, no-tautology, doc-figures, complexity,
     and file-length.

## Self-check

- Is the verdict backed by code evidence? Yes: the original helpers
  disagreed at `src/core/ControlGrooveSupport.cpp:280`; the fix is at
  `src/core/ControlGrooveSupport.cpp:280` and `:305` with the struct at
  `include/ControlGrooveSupport.h:142`. The round-1 ID flaw is evidenced at
  `src/core/Note.cpp:712` and corrected by keying on the note object.
- Does a deterministic regression test fail without the fix and pass with
  it? Yes: formal proof above, `EXIT=8` without the product patch and
  `EXIT=0` with it; the duplicate-ID case also failed (`EXIT=8`) on the
  round-1 ID-keyed code before the correction.
- Is the test deterministic (no wall-clock timing, sleeps or races)? Yes:
  it drives fixed note values, a directly inserted null entry, a direct
  vector swap, and direct `setId` calls on live note objects - no timing,
  no threads, no sleeps.
- Are all callers consistent? Yes: `groove.apply`, `groove.quantize`, and
  `note.randomize` all use the same `snapshotNotes`/`addMoveCounts` pair
  and all rearrange notes before counting.
- Is there collateral damage? No saved-data format, command, schema, or
  undo mechanism changed. `NoteSnapshot` is an internal reporting struct;
  its key vector is not serialized, and old projects (including ones with
  duplicate note ids) load exactly as before.
- Realtime/undo: no audio-thread code changed and no command was added.
  The pointer lookup is control-thread reporting work only.
- Registration/gates: `feature_check.py` passed with `EXIT=0`; this report
  and the test/product files are committed together for cluster
  `new-p23-48`.

## Other findings

None.
