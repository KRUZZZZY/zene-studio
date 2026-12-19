FIXED

Cluster new-p14-75: "Clip-changing wrappers are classified as not_mutating"
(src/core/ControlReversibilityTableArranger.cpp, formerly lines 86-100).

## Verdict evidence

REAL (classification only). Both handlers change clips through a nested
mutating command, and a successful call leaves a journal step and a
transaction record, while the SPEC A16 table row said `not_mutating`:

- `range.consolidate`: handler `consolidateRange` invokes `clip.consolidate`
  per covered sample track (`src/core/ControlCommandsRange.cpp:364-379`),
  registered non-mutating (`src/core/ControlCommandsRange.cpp:575-577`).
  `clip.consolidate` is `true_inverse` (`src/core/ControlReversibilityTableLive.cpp:165-170`)
  with a Track checkpoint (`src/core/ControlCommandsConsolidate.cpp:189`),
  and one track's call leaves a `clip.consolidate` record (regression test
  below reads it back: class `true_inverse`, `reversible: true`).
- `arrangement.nudge`: handler invokes `clip.move` on the selected clip
  (`src/gui/ControlCommandsArrangerView.cpp:387-404`), registered
  non-mutating with `coalescesWrapped = "clip.move"`
  (`src/gui/ControlCommandsArrangerView.cpp:497-500`). `clip.move` is
  `true_inverse` and coalescing on `clip`
  (`src/core/ControlReversibilityTableLive.cpp:151-155`).
- The class definition being violated: `NotMutating` means "the command
  changes no project state" (`include/ControlReversibility.h:61-62`),
  which neither successful call satisfies. The rows' own text already said
  the nested calls change clips ("it runs clip.consolidate ...",
  "it runs clip.move on the selected clip").

Behaviour (undo steps/records) was already correct and is unchanged:
nested calls record under their own names, several tracks aggregate into
one step, and a nudge burst coalesces into one step. That machinery is
keyed on `cmd.mutating` (registration), not on the table class:
`recordsItsOwnStep`/`recordCall`/`flushNestedRecords`
(`src/core/ControlRegistry.cpp:392-395,588-611`;
`src/core/ControlRegistryRecords.cpp:64-88`). Making the registrations
mutating instead would fold nested records into the outer call and mark
them irreversible (`markFoldedNestedChanges`,
`src/core/ControlRegistry.cpp:451-465`; proven by
`ControlRegistryNestingTest::foldedNestedChangeIsNotClaimedReversible`),
break the nudge burst (`flushNestedRecords`' coalescing-wrapper branch),
and forward bare selection wrappers to collaboration hosts
(`src/core/CollabPolicy.cpp:204,219,236`, `src/core/CollabCommandTap.cpp:61-70`).
So the fix reclassifies the two table rows only.

## Fix

- `src/core/ControlReversibilityTableArranger.cpp`: `range.consolidate`
  `NotMutating/false` -> `TrueInverse/true` (mechanism text unchanged);
  `arrangement.nudge` `NotMutating` -> `TrueInverse` (coalesce target
  `"clip"` kept), mechanism now names clip.move's Clip checkpoint.
- `include/ControlReversibility.h`: the `NotMutating` definition now
  states the wrapper case (non-mutating registration, true_inverse row).
- `docs/RELEASE-NOTES-v0.3.0-alpha.md`: A16-HISTOGRAM re-taken
  (`true_inverse=470 -> 472`, `not_mutating=413 -> 411`).
- `docs/UNDO-BOUNDS.md`: the wrapper paragraph now distinguishes the
  (unchanged) non-mutating registration from the corrected row.

Siblings checked and left alone, with reason: the other
`NotMutating` wrappers run different nested commands whose records already
state the truth (`shortcuts.bind_plugin` -> `shortcuts.set`,
`plugin.selected_load` -> `plugin.load` snapshot with per-call
`reversible:false`, `workflow.run`/`workflow.resume` queue steps that
record as themselves) — `src/core/ControlReversibilityTableCustomisation.cpp:68-74,124-132`.
`note.across` is the mutating, own-payload end of the same family
(`src/core/ControlCommandsNoteAcross.cpp:318`,
`src/core/ControlReversibilityTableArranger.cpp:171`). No command was
added; the `commands_snapshot.json` canary (`mutating` per id) is
unaffected because no registration changed.

## Regression test

`tests/src/core/ReversibilityContractTest.cpp`:
`clipChangingWrappersAreClassedTrueInverse` (both rows are
`TrueInverse` + `reversible`, registrations stay non-mutating) and
`rangeConsolidateIsOneUndoStepThroughItsNestedRecord` (real sample
tracks: one undo step, nested record classed `true_inverse` and
reversible, `control.undo` restores both clips). No timing, sleep or
skip; the burst behaviour stays covered by
`ControlRegistryNestingTest::aBurstOfWrapperCallsIsOneUndoStep` and
`ArrangerTimelineTest::aBurstOfRealNudgesIsOneUndoStep`.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-75.r1/logs/`

- `cmake --build build --target ReversibilityContractTest -j4 > .../logs/build-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^ReversibilityContractTest$' --output-on-failure > .../logs/test-red-1.log 2>&1; echo EXIT=$?` (in build/tests) -> EXIT=8
  (`clipChangingWrappersAreClassedTrueInverse` FAIL: Actual 0, Expected 1)
- `cmake --build build --target ReversibilityContractTest -j4 > .../logs/build-3.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^ReversibilityContractTest$' --output-on-failure > .../logs/test-green-1.log 2>&1; echo EXIT=$?` -> EXIT=0
- `cmake --build build --target zene RangeEditsTest ControlRegistryNestingTest ClipConsolidateTest ControlRegistryTest ReversibilityUndoTest -j4 > .../logs/build-4.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^(RangeEditsTest|ControlRegistryNestingTest|ClipConsolidateTest|ControlRegistryTest|ReversibilityUndoTest)$' --output-on-failure > .../logs/test-family-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (5/5)
- `cmake --build build --target ControlSurfaceReferenceTest -j4 > .../logs/build-5.log 2>&1; echo EXIT=$?` -> EXIT=0
- `ctest -R '^ControlSurfaceReferenceTest$' --output-on-failure > .../logs/test-surface-2.log 2>&1; echo EXIT=$?` -> EXIT=0
- `git diff -- src/core/ControlReversibilityTableArranger.cpp include/ControlReversibility.h docs/RELEASE-NOTES-v0.3.0-alpha.md > .../logs/fix.patch` -> EXIT=0; `git apply -R .../logs/fix.patch` -> EXIT=0; rebuild -> EXIT=0; `ctest -R '^ReversibilityContractTest$' ... > .../logs/test-red-proof.log` -> EXIT=8; `git apply .../logs/fix.patch` -> EXIT=0; rebuild -> EXIT=0; `ctest ... > .../logs/test-green-proof.log` -> EXIT=0
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/feature-check-2.log 2>&1; echo EXIT=$?` -> EXIT=0 (all PASS)
- Final family run: `ctest -R '^(ReversibilityContractTest|ControlRegistryNestingTest|RangeEditsTest|ClipConsolidateTest|ControlRegistryTest|ReversibilityUndoTest|ControlSurfaceReferenceTest)$' ... > .../logs/test-final.log` -> EXIT=0 (7/7)

## Self-check

- REAL with evidence: handlers, registrations and the nested commands'
  true_inverse rows cited above; the header definition at
  `include/ControlReversibility.h:61-62` is what the rows violated.
- Test fails without the fix (EXIT=8, both the initial RED and the
  patch-reversal red-proof) and passes with it (EXIT=0); no wall-clock,
  sleep, race or skip in the new tests.
- Cause fixed, siblings checked: only the two named rows changed class;
  the other wrapper rows were read and left with reasons (Fix section);
  registrations, recording, coalescing and collaboration routing are
  untouched, so undo stays one honest step and nothing reaches the
  audio thread.
- No collateral: no project/save format change (table data only);
  `control.commands_list` output unchanged (no registration change, so
  the snapshot canary is unmoved); family ctests green (7/7).
- Gates: `feature_check.py` EXIT=0, all PASS (feature-check-2.log).
- Red/green exit codes: without the product change the regression test
  FAILS (EXIT=8, `test-red-1.log` and the patch-reversal `test-red-proof.log`);
  with it PASS (EXIT=0, `test-green-1.log` / `test-green-proof.log`).
- Determinism: no wall-clock, sleep or race; the behavioural half drives
  real commands and reads the journal depth and the project model back
  (`rangeConsolidateIsOneUndoStepThroughItsNestedRecord`), and the class
  half reads the table directly. No skip in either test.
- No collateral: table data only, so saved projects load identically;
  no limit or check was added; no registration changed, so
  `control.commands_list` / the snapshot canary are unmoved.
- Sibling commands in `src/gui/ControlCommandsArrangerView.cpp` (read
  alongside `arrangement.nudge`): `arrangement.fit_tracks` is mutating
  with its own undo step and a matching true_inverse row (unchanged);
  `arrangement.get_state`, `arrangement.set_tool`, `arrangement.zoom*`,
  `arrangement.scroll`, `arrangement.select_clip`,
  `arrangement.modifier_tools`, `arrangement.navigator`,
  `arrangement.ruler_lanes` and `arrangement.modes` write no project
  state (view/config state) and stay `not_mutating` (unchanged);
  `arrangement.next_transient` was not touched. Only `arrangement.nudge`
  in that file changed class, because only it moves a clip.

## Other findings

- None.
