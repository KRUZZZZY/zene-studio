FALSE-POSITIVE

# Cluster new-p21-45: note.select does not deduplicate note ids

Finding: `src/core/ControlCommandsNoteSelect.cpp:107` - "repeated ids in `notes` append the same position multiple
times, so the selection store and reported selection contain duplicates."

## Verdict: FALSE-POSITIVE

Repeated ids do append the same position twice to the handler's local `wanted` vector, but that vector has only two
consumers and neither can carry a duplicate outward:

- `control::selectNotes` maps every position to the note's own `Note::id()` and collapses the list with `std::sort`
  + `std::unique` (`src/core/ControlEditSupport.cpp:270-284`), so the store `s_selectedNoteIds` holds each id once.
- `markSelected` only sets a boolean flag (`src/core/ControlCommandsNoteSelect.cpp:45-49`): a repeated position
  writes `selected = true` to the same note twice, which is the same state.
- The reply is built from `control::selectedNoteIndices` (`src/core/ControlCommandsNoteSelect.cpp:133-139`), which
  walks the clip's note list once per note (`src/core/ControlEditSupport.cpp:293-302`), so it names each selected
  note once. `previous_notes` comes from the flags the same way (`:54-62`).

No product code changed. A contract test was added that pins the behaviour and fails if the reply is ever built from
the requested positions (the symptom the finding describes); that failure was demonstrated with a temporary mutation,
see RED/GREEN below.

## Evidence (file:line at HEAD 005dcb2171)

1. The finding's line has moved: `wanted.append(position)` is `src/core/ControlCommandsNoteSelect.cpp:118`; `:107` is
   now the `for` over the argument list.
2. Only two consumers of `wanted`: `control::selectNotes(clipText, *clip, wanted)` at `:121` and
   `markSelected(clip, wanted)` at `:126`.
3. The store collapses duplicates by id: `src/core/ControlEditSupport.cpp:277` appends `notes[index]->id()`, `:280`
   sorts, `:281` erases the duplicate range, `:282-283` assigns.
4. The reply enumerates notes, not requested ids: `src/core/ControlCommandsNoteSelect.cpp:133` iterates
   `control::selectedNoteIndices(clipText, *clip)`, and that function (`src/core/ControlEditSupport.cpp:297-300`)
   appends each matching index at most once.
5. `markSelected` is idempotent per note: `src/core/ControlCommandsNoteSelect.cpp:47` clears every flag, `:48` sets
   `selected = true` for each position - setting the same note twice leaves one flag set.
6. The sibling path already deduplicates its own list: `note.select_where` builds `wanted` with
   `if (!wanted.contains(index)) { wanted.append(index); }` (`src/core/ControlCommandsNoteShape.cpp:505`) before the
   same `control::selectNotes` call (`:510`). `note.step_input` (`src/core/ControlCommandsNoteStepInput.cpp:205`)
   also feeds into the same collapsing store.
7. History: the store has collapsed duplicates since it was introduced. `git log -L 270,286:src/core/ControlEditSupport.cpp`
   shows `std::sort` + `std::unique` in the file's first commit `79c5c369a8`, and
   `git diff 2f76c4654f HEAD -- src/core/ControlCommandsNoteSelect.cpp` shows the reply has always been built from
   `control::selectedNoteIndices`. So the reported symptom never existed on this branch - this is FALSE-POSITIVE, not
   ALREADY-FIXED.

## Test matrix

| Path | What proves it | Where | Result |
|------|----------------|-------|--------|
| Normal: repeated ids | `note.select` with `[a, a, b, b]` reports 2 ids | new test | PASS (`test-9.log`) |
| Reply shape | `selected_notes` has one entry per selected note; `previous_notes` empty | new test | PASS |
| Store | `roll.get_state` reports 2 selected ids, none twice | new test | PASS |
| Untouched note | the third note is not selected, by id and by flag | new test | PASS |
| Empty list (clear) | `wanted` empty -> `selectNotes` stores an empty id set and `markSelected` clears every flag (`ControlEditSupport.cpp:282-283`, `ControlCommandsNoteSelect.cpp:47-48`) | code read; behaviour unchanged | not re-run (no product change) |
| Unknown id | `resolveNote` returns `NotFound` before anything is written (`ControlCommandsNoteSelect.cpp:116-117`) | code read | not re-run |
| Exhaustion / limits | none added or involved | n/a | n/a |
| Audio thread | handler runs through `ControlRegistry::invoke` on the UI thread; no production code changed | code read | n/a |
| Platform | test uses QtTest and QJsonArray only, in an existing target | `build-8.log` | PASS |

## RED/GREEN: the new test catches the described symptom

There is no product fix, so the RED run was produced by temporarily making the code behave as the finding describes:
the reply loop was changed from `control::selectedNoteIndices(clipText, *clip)` to the raw `wanted` positions, which
appends one id per requested id. The mutation is kept in `mutation.patch` (584 bytes) in the log folder.

`build-8.log` / `test-9.log` are the final, committed tree. `test-7.log` is the same test against the mutated reply.

| Step | Command | EXIT | Log |
|------|---------|------|-----|
| build (mutated reply) | `cmake --build <worktree>/build --target NoteSelectionIdentityTest -j4` | `BUILD_EXIT=0` | `build-6.log` |
| test (mutated reply) | `cd build/tests && ctest -R NoteSelectionIdentityTest --output-on-failure` | `CTEST_EXIT=8` | `test-7.log` - `Actual (reported.size()): 4`, `Expected (2): 2` |
| revert | `git apply -R <logs>/mutation.patch` | `APPLY_REVERSE_EXIT=0` | `apply-reverse.log` |
| verify revert | `git diff --stat -- src/` | `SRC_DIFF_EXIT=0` (empty diff) | `src-diff-after-reverse.log` |
| build (restored) | `cmake --build <worktree>/build --target NoteSelectionIdentityTest -j4` | `BUILD_EXIT=0` | `build-7.log` |
| test (restored) | `cd build/tests && ctest -R NoteSelectionIdentityTest --output-on-failure` | `CTEST_EXIT=0` | `test-8.log` - `100% tests passed out of 1` |
| build (final test edit) | `cmake --build <worktree>/build --target NoteSelectionIdentityTest -j4` | `BUILD_EXIT=0` | `build-8.log` |
| test (final tree) | `cd build/tests && ctest -R NoteSelectionIdentityTest --output-on-failure` | `CTEST_EXIT=0` | `test-9.log` |

## Commands run (all logs in the run's log folder)

| # | Command | EXIT | Log |
|---|---------|------|-----|
| 1 | `cmake --build <worktree>/build --target zene NoteSelectionIdentityTest -j4` | `BUILD_EXIT=0` | `build-5.log` |
| 2 | `cd build/tests && ctest -R 'NoteSelectionIdentityTest\|ControlEditCommandsTest\|NoteShapeValidationTest\|NoteEditingCommandsTest\|ControlNoteScaleVerbsTest' --output-on-failure` | `CTEST_EXIT=0` | `test-6.log` - 5/5 passed |
| 3 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `GATES_EXIT=0` | `gates-2.log` - `RESULT: PASS` |

Gate table (`gates-2.log`): fork-sources PASS, all-sources-reproduce PASS, no-upstream-regression PASS,
check-namespace PASS, no-tautology PASS, doc-figures PASS, complexity PASS (no new item in your files), file-length
PASS (no new item in your files). `RESULT: PASS`.

Note on the first family run (`test-4.log`, `TEST_EXIT=8`): the four sibling test binaries had never been built in this
build tree, so ctest reported "Could not find executable" for them. `build-4.log` (`BUILD_EXIT=0`) built them, and the
rerun in `test-6.log` passed 5/5. Not a test failure.

## Files committed

- `tests/src/core/NoteSelectionIdentityTest.cpp` - one new test case (`selectingTheSameNoteTwiceReportsItOnce`,
  `:178-224`). The file already exists and is already registered (`tests/fork-sources.txt:2988`,
  `tests/CMakeLists.txt:292`), so no registration change is needed.
- `docs/qwen-fixes-2026-10/cluster-new-p21-45.md` - this report.

No product file changed: `git diff --stat -- src/` is empty after the mutation was reverted
(`src-diff-after-reverse.log`).

## Self-check

1. **The regression test FAILS with your product change reverted and PASSES with it.**
   There is no product change, so the RED run was made by mutating the reply to the behaviour the finding describes
   (`for (int position : wanted)` instead of `selectedNoteIndices`): `test-7.log`, `CTEST_EXIT=8`, failure
   `reported.size(): 4` vs expected `2`. Reverted with `git apply -R mutation.patch` (`APPLY_REVERSE_EXIT=0`,
   `src-diff-after-reverse.log` empty), rebuilt, and the test passes: `test-8.log`, `CTEST_EXIT=0`. The final tree
   was rebuilt and rerun after the last comment edit: `build-8.log` / `test-9.log`, `CTEST_EXIT=0`. What this shows:
   the test detects the exact duplicate-selection symptom; the unchanged product code does not produce it.
2. **The test is deterministic.** No wall-clock timing, sleeps, threads or randomness. It drives
   `ControlRegistry::invoke` synchronously, creates its own track, clip and three notes, and asserts on the returned
   JSON and on `roll.get_state`. No timestamps or seeds are involved.
3. **The fix is at the cause and complete / every caller and sibling checked.** No fix was needed at the cause: the
   store collapses duplicates by id (`ControlEditSupport.cpp:280-281`) and the reply enumerates notes
   (`ControlCommandsNoteSelect.cpp:133`). Siblings checked: `note.select_where`
   (`ControlCommandsNoteShape.cpp:505,510` - dedupes its own list), `note.step_input`
   (`ControlCommandsNoteStepInput.cpp:205` - same collapsing store), `roll.get_state`'s selection
   (`ControlNoteShared.cpp:57` - same `selectedNoteIndices`), and `previous_notes`
   (`ControlCommandsNoteSelect.cpp:54-62` - one entry per note's flag).
4. **No collateral damage.** No product code changed, so saved projects, old files and other callers are untouched.
   The test only reads through the registry and adds one test case to an existing binary; no limit, assertion or
   existing test was changed or weakened.
5. **Verdict FALSE-POSITIVE: the code that shows it.** `src/core/ControlEditSupport.cpp:270-284` (ids + sort +
   `std::unique`), `:293-302` (one index per note), `src/core/ControlCommandsNoteSelect.cpp:45-49` (idempotent flag
   write), `:133-139` (reply from `selectedNoteIndices`), `:121`/`:126` (the only consumers of `wanted`), and
   `src/core/ControlCommandsNoteShape.cpp:505` for the sibling's explicit dedupe. History:
   `git log -L 270,286:src/core/ControlEditSupport.cpp` shows the collapse in the store's first commit `79c5c369a8`,
   and `git diff 2f76c4654f HEAD -- src/core/ControlCommandsNoteSelect.cpp` shows the reply has always used
   `selectedNoteIndices`.
6. **Sibling commands.** No command file was changed (the diff touches `tests/` and `docs/` only), so the sibling
   list does not apply; the sibling paths were still traced in item 3.
7. **Realtime and undo.** Nothing added runs on the audio thread: only a Qt test was added. `note.select` remains
   `mutating = false` (selection is view state, SPEC A16), so undo depth is unchanged. No control command was added.

## Other findings

- The handler's local `wanted` still holds a position twice for a repeated id. It has no observable effect (items 3
  and 5 above), so it was not changed - a guard there would alter nothing and this job changes only buggy behaviour.
  If it is ever worth making the intent explicit, `note.select_where`'s `if (!wanted.contains(index))` at
  `src/core/ControlCommandsNoteShape.cpp:505` is the pattern.
