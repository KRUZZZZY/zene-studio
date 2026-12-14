FIXED

Cluster new-p8-55: the snap inverse supplies arguments to the no-argument undo command.

## Verdict evidence (REAL, fixed)

- `src/core/ControlCommandsScaleEdit.cpp:141-149` (pre-fix): `snapNotes` built
  `inverseArgs{clip, scope}` and passed it to
  `transactionPayload(before, "control.undo", inverseArgs, ...)`.
- `control.undo` takes no arguments: `src/core/ControlCommandsControl.cpp:542`
  `cmd.argsSchema = objectSchema();` and `src/core/ControlVocabulary.cpp:60-68`
  `objectSchema()` inserts `"additionalProperties": false` with empty properties.
- Validation is before the handler (`src/core/ControlRegistry.cpp:251`-area
  `validateArgs`; `src/core/ControlSchema.cpp:130-148` `checkProperties` returns
  `unexpected property` for any key when `additionalProperties` is false and
  `src/core/ControlSchema.cpp:178-186` short-circuits only empty schema/args),
  so replaying the recorded `{clip,scope}` inverse fails with `InvalidArgs`.
  The sibling comment at `src/core/ControlCommandsNoteShared.h:78-86` states the
  same contract for the note family, and `ControlCommandsNoteTransform.cpp:195`,
  `ControlCommandsNoteRandom.cpp:415`, `ControlCommandsGrooveEdit.cpp:103` pass
  `{}`/`QJsonObject()` to `control.undo`.

### Fix (minimal, at the cause)

`src/core/ControlCommandsScaleEdit.cpp` `snapNotes`: deleted the `inverseArgs`
construction and pass `QJsonObject()` to `transactionPayload` for
`control.undo`. The `before{clip,track,note_count,root,scale}` object and the
`if (changes)` guard are untouched; `control.undo`'s schema is NOT widened.
One undo step, no new command, no audio-thread code.

### Regression test (RED -> GREEN)

Extended `snapMovesOnlyTheOutOfScaleNotesAndTheCheckpointTakesThemBack` in
`tests/src/core/ControlNoteScaleVerbsTest.cpp` (W9, after line 1069 pre-fix)
modelled on `transformInverseCanBeReissuedThroughControlUndo` (`:824-862`) and
`randomizeInverseCanBeReissuedThroughControlUndo` (`:432-459`): copies
`lastTransaction()->inverse` before invoking (the invoke appends its own
record, cf. the dangling-pointer comment at
`src/core/ControlCommandsControl.cpp:500-518`), asserts `op == "control.undo"`
and `args.isEmpty()`, replays it through `ControlRegistry::invoke`, asserts the
out-of-scale note 61 is restored, then re-snaps so the existing trap/undo
checks below run unchanged. Deterministic: no timing, sleeps or races.

Commands and EXIT codes (logs in
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-55.r2/logs/`):

- `cmake --build build --target ControlNoteScaleVerbsTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cd build/tests && ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure > .../test-red-1.log 2>&1; echo EXIT=$?` -> EXIT=8 (RED before fix: `FAIL! ... 'inverseArgs.isEmpty()' returned FALSE ... ControlNoteScaleVerbsTest.cpp(1084)`, 30 passed / 1 failed)
- `cmake --build build --target ControlNoteScaleVerbsTest -j4 > .../build-2.log 2>&1; echo EXIT=$?` -> EXIT=0 (after product fix)
- `ctest -R '^ControlNoteScaleVerbsTest$' --output-on-failure > .../test-green-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (GREEN)
- Step 4b prove-it-catches-the-bug:
  - `git diff -- src/core/ControlCommandsScaleEdit.cpp > .../fix.patch` -> EXIT=0; `git apply -R .../fix.patch` -> EXIT=0; rebuild `.../build-3-reverted.log` EXIT=0; `ctest -R ControlNoteScaleVerbsTest > .../test-4b-red.log` -> EXIT=8 (same FAIL at line 1084)
  - `git apply .../fix.patch` -> EXIT=0; rebuild `.../build-4-restored.log` EXIT=0; `ctest -R ControlNoteScaleVerbsTest > .../test-4b-green.log` -> EXIT=0
  - A one-word comment correction after 4b required regenerating `fix.patch` (EXIT=0) and a final rebuild+GREEN: `.../build-5-final.log` EXIT=0, `.../test-final-green.log` EXIT=0. The 4b red/green pair above was run against the functionally identical patch (comment text only differs).
- Family check: `cmake --build build --target ControlNoteNoOpUndoTest -j4 > .../build-family.log` EXIT=0; `ctest -R ControlNoteNoOpUndoTest > .../test-noop.log` EXIT=0. (An earlier combined `ctest -R 'ControlNoteScaleVerbsTest|ControlNoteNoOpUndoTest'` run exited 8 only because the NoOp binary was not yet built — `.../test-family.log`; built and re-run above, EXIT=0.)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../feature-check.log 2>&1; echo EXIT=$?` -> EXIT=0, all 8 gates PASS (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).

### Sibling scan (same pattern, not fixed here — out of scope)

A scan of every `transactionPayload(... "control.undo", <args> ...)` call in
`src/core/*.cpp|h` (python scan, EXIT=0) shows most sites correctly pass
`{}`/`QJsonObject()`. Non-empty inverse args also found at:
`src/core/ControlCommandsClip.cpp:371-374` (clip.split `{left,right}`),
`src/core/ControlCommandsClipFrames.cpp:137` (slicer split `{left,right,frame,...}`),
`src/core/ControlCommandsClipEdits.cpp:606` (`inverseArgs`, needs inspection),
`src/core/ControlCommandsComp.cpp:222` (`{track,lane,name}`),
`src/core/ControlCommandsCompGroup.cpp:377,422`, `src/core/ControlCommandsMixerRoutes.cpp:248`
(`inverseArgs`), `src/core/ControlCommandsRack.cpp:238` (`args`),
`src/core/ControlChordSupport.cpp:116` (`target`). These are the same defect
shape and each needs its own cluster fix + regression test; this unit fixes
only `scale.snap_notes` as reported. Noted under Other findings below.

No saved-data/provenance change beyond the recorded inverse args becoming
empty (the `before` object is unchanged); old projects load as before. No
change under `src/gui`, `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`,
`Take*` or `AudioEngine*`, so no screenshot/state-sequence artifact applies.

## Self-check

- REAL-ness / evidence: pre-fix `ControlCommandsScaleEdit.cpp:141-149` vs
  empty `additionalProperties:false` schema (`ControlCommandsControl.cpp:542`,
  `ControlVocabulary.cpp:60-68`) and pre-handler validation
  (`ControlSchema.cpp:130-186`). RED log `test-red-1.log` EXIT=8.
- Regression test fails without / passes with: step 4b pair
  `test-4b-red.log` EXIT=8 (patch reverted) and `test-4b-green.log` EXIT=0
  (patch restored), plus final `test-final-green.log` EXIT=0.
- Smallest fix at the cause; siblings checked: snap has the single
  `transactionPayload(control.undo)` site; wider same-pattern sites listed
  above are separate clusters (not silently expanded here).
- No collateral damage: `before` object and `if(changes)` guard unchanged;
  no schema widening; no new command; full `ControlNoteScaleVerbsTest`
  (31 cases) passes; `ControlNoteNoOpUndoTest` passes.
- Realtime/undo/commands: control-thread handler only; undo stays one
  journal step (`checkpointNoteEdit` untouched); no command added/removed.
- Registration/gates: `feature_check.py` EXIT=0, all PASS (see above);
  no new product file, no header change, no `fork-sources.txt` /
  `upstream-modifications.txt` entry needed (inherited file already listed;
  test file already registered).
- Determinism: no sleeps/timing; inverse copied before replay (vector
  reallocation hazard documented at `ControlCommandsControl.cpp:500-518`).
- TSan: not run (does not run on this box); change is a pure JSON payload
  value on the control thread, no shared-state/race surface added.
- `submit_check.py` ASK answers (run: `python3 .../submit_check.py <worktree> new-p8-55 > .../logs/submit-check-1.log 2>&1; echo EXIT=$?` -> EXIT=0, RESULT: PASS - submit):
  - FAILS-without / PASSES-with (exit codes): `test-4b-red.log` EXIT=8 with the
    product patch reverted (`git apply -R .../fix.patch`, rebuild EXIT=0) and
    `test-4b-green.log` EXIT=0 with it restored (`git apply`, rebuild EXIT=0);
    final green `test-final-green.log` EXIT=0. Same FAIL line:
    `'inverseArgs.isEmpty()' returned FALSE ... ControlNoteScaleVerbsTest.cpp(1084)`.
  - Deterministic: no wall-clock, sleeps or races. Seam: the test copies the
    recorded `lastTransaction()->inverse` (value copy before the replay invoke,
    avoiding the `m_transactions` reallocation hazard at
    `ControlCommandsControl.cpp:500-518`) and replays it through
    `ControlRegistry::invoke`, i.e. through the same pre-handler validation a
    client hits. Fixed fixture keys {60,61,62}; snap tie rule is the engine's
    documented downward resolution.
  - At the cause / complete: the defect was the recorded inverse payload in
    `snapNotes` itself; fixed there (`QJsonObject()`), not by widening
    `control.undo`'s schema. The only other transaction site in this file is
    none — `scale.snap_notes` is the sole id in `ControlCommandsScaleEdit.cpp`.
  - No collateral damage: `before{clip,track,note_count,root,scale}` and the
    `if (changes)` guard unchanged; provenances still record the same
    before-state; no limit/check added, so no legitimate caller is newly
    rejected; old projects/saves are unaffected (no persisted format change).
    Full `ControlNoteScaleVerbsTest` (31 cases) + `ControlNoteNoOpUndoTest`
    pass (EXIT=0 each).
  - ALREADY-FIXED/FALSE-POSITIVE: N/A (verdict is FIXED/REAL; evidence above).
  - Sibling commands in the changed command files — all consistent, none
    affected by (or needing) this change:
    - Same file `ControlCommandsScaleEdit.cpp`: only `scale.snap_notes` (fixed).
    - `ControlCommandsScale.cpp`: `scale.list` (:296, mutating=false, no
      transaction), `scale.get_state` (:325, mutating=false, no transaction),
      `scale.root_set` (:360), `scale.set` (:385), `scale.from_detected_key`
      (:408) all record via `contextTransaction` (:169-198), which already
      passes EMPTY inverse args when the op is `control.undo`
      (`:184-192`: "control.undo takes no arguments ... so the saved pair
      travels in `before` only") and root/scale args only for the forward
      writers `scale.root_set`/`scale.set`, which accept them. Untouched
      and already correct — this is the pattern the snap fix now matches.
    - `scale.custom` / `scale.define` live in
      `ControlCommandsNoteHarmony.cpp` (:212-216), not a changed file:
      `scale.custom` is read-only (`mutating=false`); `scale.define`'s handler
      records `transactionPayload(..., "control.undo", {}, ...)` at `:186-188`
      (already argument-free). Untouched, already consistent.
    - `scale.detect` lives in `ControlCommandsNoteMoves.cpp` (:228),
      read-only, records no transaction. Untouched, not affected.

## Other findings

Same-shape `control.undo` inverses carrying non-empty args (each would fail
the same pre-handler validation on replay); candidates for their own
clusters, verified by the scan above but NOT fixed or tested here:
`src/core/ControlCommandsClip.cpp:371`, `src/core/ControlCommandsClipFrames.cpp:137`,
`src/core/ControlCommandsClipEdits.cpp:606`, `src/core/ControlCommandsComp.cpp:222`,
`src/core/ControlCommandsCompGroup.cpp:377`, `src/core/ControlCommandsCompGroup.cpp:422`,
`src/core/ControlCommandsMixerRoutes.cpp:248`, `src/core/ControlCommandsRack.cpp:238`,
`src/core/ControlChordSupport.cpp:116`. A shared guard (e.g. registry-side
validation of recorded inverses against the target schema, or a test that
replays every recorded inverse) would catch the whole family; proposed as a
follow-up rather than added here, per scope.
