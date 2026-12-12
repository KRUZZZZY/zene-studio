FIXED

## Verdict evidence

The reported mismatch is real at the helper-contract level.

- `src/core/ControlGrooveSupport.cpp:280` (`snapshotNotes`) skipped null notes, while `addMoveCounts` compared by the original clip index. With a null at index 1 and a moved note behind it, the moved note was compared with the preceding note's before-state.
- The same index comparison was also exposed to the callers' post-edit `rearrangeAllNotes()` calls: `groove.apply` at `src/core/ControlCommandsGrooveEdit.cpp:269`, `groove.quantize` at `src/core/ControlCommandsGrooveEdit.cpp:375`, and `note.randomize` at `src/core/ControlCommandsNoteRandom.cpp:386`. A note can therefore be compared with a different note after sorting even when no position changed.
- `Note::lessThan` orders by position, then descending key (`include/Note.h:304`). `Note::id()` is the documented stable identity that does not change when the list is re-sorted (`include/Note.h:120`).

Fix:

- `include/ControlGrooveSupport.h:145`: `NoteSnapshot` now stores `ids` alongside positions and velocities.
- `src/core/ControlGrooveSupport.cpp:280`: `snapshotNotes` stores one entry per clip slot, including a placeholder for a null, and stores the real note id for each real note.
- `src/core/ControlGrooveSupport.cpp:295`: `addMoveCounts` looks up each current note by `Note::id()` and skips nulls consistently.

Visibility note: a null note cannot be produced through the public `MidiClip` writers I could find (`addNote`, clone, load, and linked mirroring all insert real `Note*` objects), and `resolveGrooveClip` rejects only an empty clip. The null case is therefore exercised directly through the helper contract in the regression test; the reordering case is reachable through the public command flow.

## Regression tests

Added to `tests/src/core/ControlGrooveCommandsTest.cpp`:

- `nullNoteDoesNotShiftSnapshotCounts`: inserts a null at clip index 1, moves the following real note, and asserts exactly one position move, one velocity move, and one moved note.
- `reorderedNotesStillCompareByIdentity`: swaps the first and last notes without changing their positions or velocities and asserts all three move counts remain zero.

Test matrix covered:

- Normal path: unchanged notes and one changed note behind a null.
- Reconfiguration path: note order changed by the same rearrangement the real callers perform.
- Failure/negative path: moved counts are not inflated by comparing a note with a neighbour.
- Audio thread: no product code in this change runs on the audio thread; the helpers are control-command reporting helpers and add no lock, log, wait, or realtime allocation.
- Undo/commands: no command was added or removed; the existing checkpoint/undo behaviour is unchanged.

## Exact commands and EXIT codes

Builds and tests were logged under `/home/kruzzzzy/.config/kads/zene/state/runs/new-p23-48.r1/logs`.

1. Initial test build hit a missing complete type in the new test and was corrected by including `MidiClip.h`:
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-1.log 2>&1; echo EXIT=$?` -> `EXIT=2`
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> `EXIT=0`

2. RED before the product fix:
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-red-1.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=8`
   - Both new tests reported `FAIL!`.

3. GREEN after the fix and test cleanup:
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-green-2.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

4. Product and sibling builds/tests:
   - `cmake --build build --target zene -j4 > .../logs/build-zene-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `cmake --build build --target ControlNoteScaleVerbsTest ControlNoteNoOpUndoTest -j4 > .../logs/build-siblings-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^(ControlNoteScaleVerbsTest|ControlNoteNoOpUndoTest)$' --output-on-failure > .../logs/test-siblings-1.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

5. Formal RED/GREEN proof with the saved product patch:
   - `git diff -- src/core/ControlGrooveSupport.cpp include/ControlGrooveSupport.h > .../logs/fix.patch; echo EXIT=$?` -> `EXIT=0`
   - `git apply -R .../logs/fix.patch > .../logs/revert-apply.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `cmake --build build --target ControlGrooveCommandsTest -j4 > .../logs/build-red-proof.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-red-proof.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=8`
   - `git apply .../logs/fix.patch > .../logs/reapply.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `cmake --build build --target ControlGrooveCommandsTest zene -j4 > .../logs/build-green-proof.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure > .../logs/test-green-proof.log 2>&1; echo EXIT=$?` from `build/tests` -> `EXIT=0`

6. Gates:
   - `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p23-48 > .../logs/feature-check-1.log 2>&1; echo EXIT=$?` -> `EXIT=0`
   - Result: `RESULT: PASS`, including fork-sources, all-sources, upstream-regression, namespace, no-tautology, doc-figures, complexity, and file-length.

## Self-check

- Is the verdict backed by code evidence? Yes: the old helpers disagreed at `src/core/ControlGrooveSupport.cpp:280` and `:295`; the fix and identity contract are at `src/core/ControlGrooveSupport.cpp:280`, `:295`, `include/ControlGrooveSupport.h:145`, and `include/Note.h:120`.
- Does a deterministic regression test fail without the fix and pass with it? Yes: formal proof above, `EXIT=8` without the product patch and `EXIT=0` with it.
- Are all callers consistent? Yes: `groove.apply`, `groove.quantize`, and `note.randomize` all use the same `snapshotNotes`/`addMoveCounts` pair and all rearrange notes before counting.
- Is there collateral damage? No saved-data format, command, schema, or undo mechanism changed. `NoteSnapshot` is an internal reporting struct; its new `ids` vector is not serialized.
- Realtime/undo: no audio-thread code changed and no command was added. The lookup is control-thread reporting work only.
- Registration/gates: `feature_check.py` passed with `EXIT=0`; this report and the test/product files are committed together for cluster `new-p23-48`.

## Other findings

None.
