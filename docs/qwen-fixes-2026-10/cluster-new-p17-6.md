FIXED

# Cluster new-p17-6: `groove.quantize` accepted a reversed tick window

## Verdict: REAL

The pre-fix code at this branch's HEAD (`34b5e30a2`) selected the notes to move with

- `src/core/ControlCommandsGrooveEdit.cpp:278-290` (HEAD) - `quantizeTargets` read `start`/`end`
  itself (`:281-282`, `toInt(0)` / `toInt(INT_MAX)`) and filtered with
  `pos >= start && pos < end` (`:287`) without ever comparing the two;
- `src/core/ControlCommandsGrooveEdit.cpp:446-447` (HEAD) - both bounds are `tickProperty()`,
  i.e. an integer tick in `0..INT_MAX` (`src/core/ControlVocabulary.cpp:117-120`), so
  `{start: 1000, end: 500}` passes the args schema that `ControlRegistry::invoke` validates before
  the handler (`src/core/ControlRegistry.cpp:251`);
- `src/core/ControlCommandsGrooveEdit.cpp:355` (HEAD) - `clip->addJournalCheckPoint()` ran BEFORE
  `quantizeTargets` (`:356`), so the no-op call still took an undo step.

The finding is therefore accurate, including "the command succeeds with zero moved notes and has
already checkpointed the clip". It is not ALREADY-FIXED (the filter above is what HEAD runs; the
RED run below shows it) and not FALSE-POSITIVE. The same defect was already recorded as an open
leftover by an earlier pass on the neighbouring cluster: `docs/bunny-fixes-2026-10-05/theory/batch-03.md:104-109`
("a REVERSED but well-typed quantize range ... passes the schema and selects no notes at all ...
closing it would need an explicit `start < end` refusal").

RED evidence (test written first, product code untouched): `logs/test-1-red.log` and the 4b re-run
`logs/test-5-red-proof.log`, both `EXIT=8`, with
`FAIL! : ControlGrooveCommandsTest::quantizeRefusesAReversedWindow() '!reversed.ok' returned FALSE. (a reversed quantise window was accepted)`.

## Fix (at the cause)

- `src/core/ControlCommandsGrooveEdit.cpp:132-153` - new `QuantizeWindow` + `readQuantizeWindow`:
  reads `scope`/`start`/`end` once and refuses a SUPPLIED window whose `end <= start` with
  `InvalidArgs`, naming both bounds. A window is "supplied" when either bound is present, so the
  one-sided cases are covered too (`{end: 0}` is `[0, 0)`).
- `src/core/ControlCommandsGrooveEdit.cpp:313-325` - `quantizeTargets` takes the already-validated
  window instead of re-parsing the args, so the filter can no longer be reached with an
  unvalidated pair (one definition, one caller).
- `src/core/ControlCommandsGrooveEdit.cpp:380-383` - the window is read in `grooveQuantize`
  BEFORE `snapshotNotes` / `clip->addJournalCheckPoint()` (`:392-395`): a refusal moves nothing and
  leaves no undo step.
- `src/core/ControlCommandsGrooveEdit.cpp:478-481` - the wire description states the rule
  ("a window must be FORWARD ('end' greater than 'start') - a reversed or empty one is refused").
  No command was added or removed; the arg/result schemas are unchanged.

Siblings and callers checked:

- `quantizeTargets` has exactly one caller (`grooveQuantize`); no other translation unit sees it
  (anonymous namespace).
- The other five mutating groove verbs (`groove.apply`, `groove.extract`, `groove.set`,
  `groove.remove`, `groove.rename`) take no note window, so nothing else in the group needed the
  check.
- The neighbouring families already refuse a reversed range, which is the rule this fix applies:
  `comp.*` refuses `end <= begin` (`src/core/ControlCommandsCompEdits.cpp:91`), and the
  `note.*_where` filter refuses a reversed `*_min > *_max` pair
  (`src/core/ControlCommandsNoteShape.cpp:282-292`).
- No `src/gui` caller issues `groove.quantize` (searched: only the registration site, the tests,
  and `tools/`), the crashbot scenario `tools/crashbot/scenarios/groove-basics-0001.json:118-125`
  passes no window, and the existing forward-window test
  (`tests/src/core/NoteEditingCommandsTest.cpp:269-274`, window `[24, 48)`) still passes.
- No audio-thread code touched: this is a control command that edits a `MidiClip`'s note list on
  the command thread; no allocation, lock, wait or log was added to render code.
- Undo is still one honest step: with a valid window the command takes one checkpoint as before;
  a refused window takes none (`QCOMPARE(undoDepth(), depth)` in the test).

## Test matrix

- normal path: a forward window `[0, 12)` moves the one note inside it and leaves the other
  alone; exactly one undo step is added and one `control.undo` restores the take (in the new
  test).
- failure path: reversed `[1000, 500)` and empty `[12, 12)` / `{end: 0}` are refused with
  `InvalidArgs`, the note list is unchanged and the undo depth does not move (new test).
- exhaustion / reconfiguration: no new limit or pool is introduced and no state is reconfigured;
  the existing `overlongNamesAreRefusedOnSetAndExtract` / `refusalsAreTypedAndChangeNothing`
  tests still pass, and `NoteEditingCommandsTest`'s scope/range test passes.
- audio thread: untouched (command-thread edit of a note list; no render-path change).
- supported platforms: the change is plain C++20 in a core translation unit - no Qt-6-only API,
  no platform-specific code; the test uses `Engine::projectJournal()->undoDepth()`, which the
  tree already compiles on every supported target.

## Commands and their EXIT codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-6.r1/logs`.

- RED (test first, product code at HEAD): `cmake --build build --target ControlGrooveCommandsTest -j4` > `build-1-red.log` EXIT=0; `cd build/tests && ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` > `test-1-red.log` **EXIT=8** (1 failed: `quantizeRefusesAReversedWindow`).
- GREEN: `cmake --build build --target zene ControlGrooveCommandsTest -j4` > `build-2-green.log` EXIT=0 (compiled `core/ControlCommandsGrooveEdit.cpp`, relinked `zene`); `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` > `test-2-green.log` EXIT=0; `ctest -R '^ControlGrooveCommandsTest$' -V` > `test-2b-green-verbose.log` EXIT=0 - `PASS : ControlGrooveCommandsTest::quantizeRefusesAReversedWindow()`, `Totals: 19 passed, 0 failed, 0 skipped`.
- Family: `cmake --build build --target GrooveTemplateTest NoteTransformTest NoteEditingCommandsTest -j4` > `build-3-family.log` EXIT=0; `ctest -R '^(GrooveTemplateTest|ControlGrooveCommandsTest|NoteTransformTest|NoteEditingCommandsTest)$' --output-on-failure` > `test-4-family.log` EXIT=0 (4/4 passed).
- Socket end-to-end for the group: `ctest -R '^(ControlGrooveCommands|ControlNoteEditor)$' --output-on-failure` > `test-7-e2e.log` EXIT=8 - `ControlGrooveCommands` **Passed** (3.53 s); `ControlNoteEditor` fails on one environment check, `a real instrument is available for the conversion (devices=[])`, i.e. no instrument plugin on this box (unrelated to this fix; noted under Other findings).
- 4b, patch off: `git diff -- src/core/ControlCommandsGrooveEdit.cpp > fix.patch` EXIT=0 (101 lines, the test file excluded); `git apply -R fix.patch` EXIT=0; `cmake --build build --target zene ControlGrooveCommandsTest -j4` > `build-4-red-proof.log` EXIT=0; `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` > `test-5-red-proof.log` **EXIT=8**.
- 4b, patch back on: `git apply fix.patch` EXIT=0; `cmake --build build --target zene ControlGrooveCommandsTest -j4` > `build-5-green-proof.log` EXIT=0; `ctest -R '^ControlGrooveCommandsTest$' --output-on-failure` > `test-6-green-proof.log` **EXIT=0**.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` > `gates-1.log` **EXIT=0**:

```
feature-check kads-new-p17-6 (base 34b5e30a2, 2 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Complexity of the touched functions (`lizard`): `readQuantizeWindow` CCN 4, `quantizeTargets` CCN 6,
`grooveQuantize` CCN 10 (all at or under the target 10; neither is in
`tests/complexity-baseline.tsv`, so no ratchet moved).

## Self-check

- **? The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
  Reverted (test only): `test-5-red-proof.log` `EXIT=8`, `FAIL! : ControlGrooveCommandsTest::quantizeRefusesAReversedWindow() '!reversed.ok' returned FALSE. (a reversed quantise window was accepted)`.
  Restored: `test-6-green-proof.log` `EXIT=0`, `100% tests passed out of 1`; the verbose run
  `test-2b-green-verbose.log` names the case: `PASS : ControlGrooveCommandsTest::quantizeRefusesAReversedWindow()`
  with `Totals: 19 passed, 0 failed, 0 skipped, 0 blacklisted`.
- **? The test is deterministic: no wall-clock timing, sleeps or races.**
  It drives the command registry synchronously (`ControlRegistry::instance()->invoke`) and asserts
  only values: `errorKind`/`errorMessage`, the note take read back through `roll.get_state`, and
  `Engine::projectJournal()->undoDepth()`. No timer, sleep, thread, signal or file is involved; the
  fixture notes are fixed positions (5 and 17 ticks) and the grid/strength are literals. The
  "did the refusal checkpoint?" question is answered by the journal's own counter (injected state),
  not by timing.
- **? The fix is at the cause and complete: every caller and sibling checked.**
  The unvalidated pair is read in one place and filtered in one place; both now sit behind
  `readQuantizeWindow` (`src/core/ControlCommandsGrooveEdit.cpp:132-153`), which is called before
  the checkpoint (`:380-383`) and whose result is the only thing `quantizeTargets` (`:313-325`)
  accepts. The single caller is `grooveQuantize`; the other groove verbs take no window; the
  `comp.*` and `note.*_where` families already refuse a reversed range, and the forward-window
  cases (`NoteEditingCommandsTest.cpp:269-274`, `ControlGrooveCommandsTest`'s own quantise tests,
  `tests/control-groove-commands.py`) were re-run and pass.
- **? No collateral damage: old projects and saved data load as before; the new check does not
  hit legitimate callers.** No serialisation, schema bound or default changed: `start`/`end`
  remain the same `tickProperty()` integers, and a call with no window still quantises the whole
  clip (the existing tests and the socket e2e `ControlGrooveCommands` cover exactly that and pass).
  The refusal only fires when a bound is supplied AND the window is empty or reversed - the case
  that used to move nothing. Nothing on disk is read or written by this code path.
- **? If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it.** Not
  applicable - the verdict is FIXED, and the pre-fix code that proves the defect is quoted above
  (`git show HEAD:src/core/ControlCommandsGrooveEdit.cpp` lines 281-282, 287, 355-356).
- **? Sibling commands in the command files you changed - confirm each is consistent with your fix
  (or say why it is not affected): groove.apply, groove.extract, groove.list, groove.quantize,
  groove.remove, groove.rename, groove.set.**
  - `groove.quantize` - the verb that changed: it now takes `end > start` for a supplied window
    (`src/core/ControlCommandsGrooveEdit.cpp:132-153`, called at `:380-383`).
  - `groove.apply` (`ControlCommandsGrooveEdit.cpp:246-308`) - the other verb in this translation
    unit; its schema has no `start`/`end` (it moves every note by the named groove), so the check
    does not apply to it. It still passes its own tests (`applyMovesNotesReally`,
    `quantizeStrengthAndHumaniseAreMeasured`'s apply half, the pool undo test).
  - `groove.list`, `groove.extract`, `groove.set`, `groove.remove`, `groove.rename`
    (`ControlCommandsGroovePool.cpp`) - a read-only verb and pool-editing verbs. None takes a
    note window: `extract` reads a whole clip (`grid`/`length` only), `set`/`remove`/`rename`
    edit the pool by name, `list` reads it. Not affected, and unchanged - `requiredCommandsAreRegistered`,
    `poolEditsAreReversibleThroughTheRecordedAction`, `refusalsAreTypedAndChangeNothing` and the
    e2e `ControlGrooveCommands` all pass on the fixed binary.
  - The shared helpers this file uses (`readTicks`, `readStrength`, `resolveGrooveClip`) are
    untouched, so no other command's refusal order changed.

## Other findings

- `ControlNoteEditor` (ctest 922) fails on this box on one environment check,
  `a real instrument is available for the conversion (devices=[])` - no instrument plugin is
  visible to the driver here. It is unrelated to this change (the driver quantises with no window;
  `tests/control-note-editor.py:285`) and was already recorded as an environment failure by an
  earlier cluster (`docs/qwen-fixes-2026-10/cluster-new-p16-242.md:19,33`). Not fixed here.
- `tests/fork-sources.txt`/`upstream-modifications.txt` needed no new entry: the product file is
  already a fork source (`tests/fork-sources.txt:1813`) and the test file is already a registered
  upstream modification (`tests/upstream-modifications.txt:5662`).
