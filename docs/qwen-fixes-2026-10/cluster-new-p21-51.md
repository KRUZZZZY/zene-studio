FALSE-POSITIVE

# cluster new-p21-51: note.add_many leaves a half-built note vector on validation failure

## Verdict evidence

The finding claims `note.add_many` builds a note list incrementally and a
mid-list validation failure returns before the checkpoint, leaving clip state
mutated. The handler on this branch already does exactly what the finding
prescribes as the fix (validate every entry into a separate temporary vector
before touching the clip), and has done since the command was introduced, so
this is a false positive, not an already-fixed regression:

- `src/core/ControlCommandsNoteShape.cpp:222-240` (`addNotes`): entries are
  read into a local `QVector<Note> notes(entries.size())` (line 230). The loop
  at lines 231-234 returns the validation error immediately on the first bad
  entry. `clip->addJournalCheckPoint()` is only called at line 235, after the
  whole loop succeeds, and `clip->addNote(...)` only at line 237. A refused
  batch therefore takes no journal checkpoint and adds no note; the partial
  temporary vector is a stack-local RAII object destroyed on return, which is
  the correct outcome, not leaked clip state.
- `src/core/ControlCommandsNoteShape.cpp:204-220` (`readNewNote`): validation
  writes only into the caller's temporary `Note* out`; it takes no clip
  pointer at all, so validation cannot mutate the clip indirectly.
- `src/core/ControlEditSupport.cpp:198-214` (`resolveMidiClip`): resolves via
  `resolveClip` enumeration plus a `dynamic_cast`; read-only, no clip mutation
  before validation.
- `git log --oneline -S 'QVector<Note> notes' -- src/core/ControlCommandsNoteShape.cpp`
  shows the introducing commit `e55278a81d` ("wip(050 L07): note editor ..."),
  and `git show e55278a81d:src/core/ControlCommandsNoteShape.cpp` shows the
  same temporary-vector-before-checkpoint structure in that first version.
  The pattern was never the incremental-clip-mutation form the finding
  describes.
- The one indirect effect of building temporary notes is id allocation:
  `src/core/Note.cpp:188` calls `ProjectIds::allocate()` in the constructor.
  That is a monotonic counter (`include/ProjectIds.h:40-44`: a handed-out
  number is never handed out again); destroyed temporaries burn ids, which
  the invariant explicitly allows. No live note, clip entry, checkpoint or
  saved data results from a refused batch.
- Existing deterministic regression coverage already asserts the exact
  scenario: `tests/src/core/NoteEditingCommandsTest.cpp:175-193`
  (`addManyIsOneEditAndAllOrNothing`) appends a third entry with `key: 128`
  after two valid entries and asserts `InvalidArgs` and an empty clip
  ("a refused batch added some of its notes"). The first half of the same
  test asserts the normal path adds both notes as one undo step.
  `tests/src/core/NoteShapeValidationTest.cpp:126-150` additionally asserts
  a batch whose only entry ends past `MaxSongLength` is refused and leaves
  the pre-existing notes untouched (`before == noteIds()`).

No product code was changed, so there is no red/green pair to produce: a test
added now would pass with and without any change because the behaviour was
already correct (claim-only closure).

## Siblings checked (same file / same pattern)

All commands in `ControlCommandsNoteShape.cpp` validate before their
checkpoint, consistent with `note.add_many`: `note.scale` checks
`scaledFits` before `checkpointNoteEdit` (lines 125-131), `note.ratchet`
refuses an empty scope before `addJournalCheckPoint` (lines 153-157),
`note.restore_timing` returns before the checkpoint when nothing has timing
(lines 250-255), `note.transform_where` parses filter and amount before
`checkpointNoteEdit` (lines 551-569), and `note.select_where` parses the
filter before touching selection flags (line 478). The batch paste sibling
`src/core/ControlCommandsNoteClipboard.cpp:273-278` likewise refuses when
`!fits(...)` before `addJournalCheckPoint()`. None is affected by this
finding, and none was changed.

## Commands run (logs in the run log folder)

- `git log --oneline -S 'addNotes' -- src/core/ControlCommandsNoteShape.cpp` - EXIT=0
- `git show e55278a81d:src/core/ControlCommandsNoteShape.cpp | sed -n '120,200p'` - EXIT=0 (same temp-vector structure at introduction)
- `cmake --build build --target zene NoteEditingCommandsTest NoteShapeValidationTest -j4 > .../logs/build-1.log 2>&1` - EXIT=0
- `ctest -R '^(NoteEditingCommandsTest|NoteShapeValidationTest)$' --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) - EXIT=0, 2/2 passed
- `./NoteEditingCommandsTest addManyIsOneEditAndAllOrNothing > .../logs/test-2.log 2>&1` (from `build/tests`) - EXIT=0, PASS (3 passed, 0 failed)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-1.log 2>&1` - EXIT=0, RESULT: PASS (all 8 gates PASS, 0 changed files at that point)

## Self-check

- Regression test fails-without / passes-with: not applicable to a
  FALSE-POSITIVE with no product change; instead the pre-existing test
  `NoteEditingCommandsTest::addManyIsOneEditAndAllOrNothing` was built and
  run this session (test-1.log EXIT=0, test-2.log EXIT=0 direct run) and it
  asserts the late-invalid-entry batch adds nothing. Reverting any product
  change is vacuous because the diff changes no product file.
- Deterministic: the test drives `ControlRegistry::invoke` with fixed JSON
  arguments; no timing, sleeps, or races (`tests/src/core/NoteEditingCommandsTest.cpp:175-193`).
- Cause and completeness: the alleged cause (incremental construction into
  clip state) does not exist at `src/core/ControlCommandsNoteShape.cpp:230-237`;
  validation targets a local temporary only (`readNewNote`, lines 204-220,
  takes no clip pointer). Every sibling command in the file and the paste
  sibling were checked and already validate before checkpointing (see
  "Siblings checked" above).
- No collateral damage: no product code, schema, or saved-data path was
  touched, so old projects load exactly as before and no new limit was added.
- FALSE-POSITIVE evidence: `src/core/ControlCommandsNoteShape.cpp:230-237`
  (temporary vector, checkpoint and `addNote` only after full validation),
  corroborated by the introducing commit `e55278a81d` having the same shape.
- Realtime / undo / commands: no code added anywhere; `note.add_many` keeps
  its single `addJournalCheckPoint()` on the success path only (line 235),
  and no control command was added (ControlCommandsSnapshot canary unmoved).
- Audio thread: nothing added; the handler is a control-surface command, not
  per-period code. Local TSan does not run on this box; no concurrency was
  introduced, so there is no new race to reason about beyond the untouched code.

## Other findings

None.
