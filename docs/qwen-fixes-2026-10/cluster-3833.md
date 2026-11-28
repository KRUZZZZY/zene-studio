FIXED

# Cluster 3833 - Soft-takeover changes cannot be undone

## Verdict: REAL

`controller.soft_takeover` recorded `reversible: false` and an inverse without `applies: "command"`, so
`control.undo` refused (`answerIrreversibleTop`, src/core/ControlCommandsControl.cpp:421-427) and the refused
record stayed the newest transaction. The earlier SKIPPED-SCOPE attempt treated the refusal as the A16 contract
(src/core/ControlReversibilityTableController.cpp, old row `RC::Snapshot, false`). That contract row was only
the absence of a journal checkpoint, not a design decision: the crash-control pair shows the sanctioned shape for
state that no JournallingObject holds, a `snapshot` row with `reversible=true` and a paired-command inverse
(src/core/ControlReversibilityTableScanAndCrash.cpp:215-237, src/core/ControlCommandsCrashControl.cpp:181-190).
`control.undo` already dispatches such inverses (`undoByCommand`, src/core/ControlCommandsControl.cpp:382-400),
and `ControlRegistry::recordTransactionOf` keeps `reversible=true` for `applies=command` with no journal step
(src/core/ControlRegistry.cpp:623-630).

## Fix

- `src/core/ControlCommandsController.cpp`: new helper `softTakeoverTransaction()` builds the transaction with
  `reversible=true` and marks the inverse `applies: "command"`; the handler uses it. The inverse args carry the
  flag and target captured before the write, so `control.undo` dispatches `controller.soft_takeover` with them.
  The inverse's own run records its own transaction, so a second `control.undo` re-applies the change.
- `src/core/ControlReversibilityTableController.cpp`: row `controller.soft_takeover` is now
  `RC::Snapshot, true` with the paired-command mechanism text (the table row has to agree, because
  `stampContract` takes the class from the table).
- No control command was added, nothing runs on the audio thread, and saved projects are unchanged (only the
  recorded transaction changes, not the serialized `softtakeover` attribute).

## Regression test

`ControllerSurfaceTest::SoftTakeoverChangesAreUndoneByControlUndo` (tests/src/core/ControllerSurfaceTest.cpp).
It binds a knob, sets flag=on/target=0.6, runs `controller.soft_takeover` enabled=false target=0.2, calls
`control.undo` and checks flag=on and target=0.6, then calls `control.undo` again and checks flag=off, target=0.2.
No timing or sleeps.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/3833.r2/logs/)

- GREEN build: `cmake --build build --target zene ControllerSurfaceTest ControlSuccessPathsTest UndoHonestyTest -j4`
  (build-1.log) EXIT=0
- GREEN test: `cd build/tests && ctest -R '^ControllerSurfaceTest$' --output-on-failure` (test-1.log) EXIT=8:
  15 passed, 1 failed. The failure is `TemplatesSaveListReadAndApply` at ControllerSurfaceTest.cpp:484
  (`saveTemplate` returned FALSE); it fails identically without the fix (test-4.log), so it is not caused by this change.
  `SoftTakeoverChangesAreUndoneByControlUndo` PASSED.
- Proof (4b): `git diff -- src/core/ControlCommandsController.cpp src/core/ControlReversibilityTableController.cpp > .../fix.patch && git apply -R .../fix.patch`
  EXIT=0; rebuild (build-3.log) EXIT=0; `ctest -R '^ControllerSurfaceTest$'` (test-4.log) EXIT=8 with
  `SoftTakeoverChangesAreUndoneByControlUndo` FAILED at ControllerSurfaceTest.cpp:614 (`'undone.ok' returned FALSE`,
  `control.undo` refused). Then `git apply .../fix.patch` EXIT=0; rebuild (build-4.log) EXIT=0;
  `ctest -R '^ControllerSurfaceTest$'` (test-6.log) EXIT=8, 15 passed, only the known `TemplatesSaveListReadAndApply` failing;
  the new test PASSED.
- Slot-level proof (the suite exit is 8 only because of the unrelated `TemplatesSaveListReadAndApply`, so the single
  slot was also run directly): `git apply -R fix.patch` EXIT=0; rebuild (build-5.log) EXIT=0;
  `cd build/tests && ./ControllerSurfaceTest SoftTakeoverChangesAreUndoneByControlUndo` (test-7-red.log) EXIT=1
  (`'undone.ok' returned FALSE`, control.undo refused); `git apply fix.patch` EXIT=0; rebuild (build-6.log) EXIT=0;
  same command (test-7-green.log) EXIT=0, `Totals: 3 passed, 0 failed`. `git status` clean afterwards.
- Family: `ctest -R 'Reversib|ControlCommandsSnapshot|ControlSuccessPaths|UndoHonesty|ControlUndo|ControlRegistry'`
  (test-2.log) EXIT=8. `UndoHonestyTest` and `ControlCommandsSnapshot` passed. Nine further binaries were built
  (build-2.log EXIT=0) and run (test-3.log EXIT=8): ControlArmReversibilityTest, ControlRegistryTest,
  ControlRegistryDisplayTest, ControlRegistryNestingTest, ControlRegistryObserverTest, ReversibilityContractTest,
  ReversibilityUndoTest, UndoHonestyStateTest passed; ReversibilityUndoDeviceTest failed 2 cases (missing `ladspaeffect` plugin).
- Baseline without the fix (test-5.log EXIT=8): ControlSuccessPathsTest (3 cases, template dir / mkpath not writable),
  ControlSuccessPaths (no .mid import/export filter), ControlUndoStructuralTranscript and ControlReversibilityTranscript
  (`plugin.load`/ladspaeffect missing) and ReversibilityUndoDeviceTest all fail in the same way with the fix reversed.
  These are environment failures present before this change; they are not touched by it.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (gates-1.log) EXIT=1.
  BLOCKED: the script runs `git -C .../gate-baselines/tree checkout -q --detach <base>`, which the lane guard refuses
  ("bunny-guard: ... is not allowed in a Bunny lane"). Not worked around. No table was produced, so the complexity,
  file-length and registration gates are unverified by that script. By inspection: the new function has CCN 1,
  no new file was added, and both changed product files are already listed in tests/fork-sources.txt.

## Not changed on purpose

`controller.feedback` has the same `reversible=false` row, but its flag change also borrows and returns the MIDI
port mode (MidiController::setFeedbackEnabled, m_tookOverPortMode), so a plain "enabled=<was>" inverse is not an exact
restore. It was outside this finding and is listed below.

## Other findings

- `controller.feedback` (src/core/ControlCommandsController.cpp, row in ControlReversibilityTableController.cpp)
  still refuses `control.undo` and leaves itself as the newest transaction; fixing it needs the port mode captured too.
- Environment: this box cannot write `~/Documents/Zene Studio/presets/controller-templates/` or the cache dirs, has no
  `ladspaeffect` plugin and no MIDI import/export filter, so the tests listed above fail here regardless of this change.

Delegation: Haiku ran every build and ctest run (GREEN, family, RED-with-fix-reversed, GREEN again); I wrote the fix, the test, the patch handling and this report.

## Self-check

- **Red without the fix, green with it.** Without the product change the slot fails: `./ControllerSurfaceTest
  SoftTakeoverChangesAreUndoneByControlUndo` EXIT=1 (test-7-red.log: `'undone.ok' returned FALSE`, undo refused). With it
  EXIT=0, `Totals: 3 passed, 0 failed` (test-7-green.log). The whole-suite ctest run exits 8 in both states only because of
  the unrelated, already failing `TemplatesSaveListReadAndApply` (ControllerSurfaceTest.cpp:484; test-4.log vs test-6.log).
- **Deterministic.** The test drives `ControlRegistry::invoke` in-process on a FloatModel bound through the MIDI-learn path
  with fixed values (0.6, 0.2); no timers, sleeps, threads or wall-clock values.
- **Cause and completeness.** The cause was the transaction (reversible=false, no `applies: command`) together with the table
  row that `stampContract` takes the class from; both are changed. The only writer of the transaction is the
  `controller.soft_takeover` handler (the one call site of `softTakeoverTransaction`). Other code that sets the flag
  (`bindTo` in ControlCommandsControllerMap.cpp:88-96, ControllerSurface.cpp:188-196) is part of `controller.map` /
  template apply, which have their own undo, and does not go through this handler.
- **Collateral damage.** No project serialization changes (`softtakeover` attribute is written by MidiController::saveSettings,
  untouched), so old projects load the same. No limit or check was added. Only the recorded transaction and the
  `control.undo` result for this command change. The inverse is dispatched through the registry like any command, so its own
  transaction is recorded and a second `control.undo` re-applies the change (asserted in the test). Nothing runs on the audio
  thread; the handler runs on the control thread as before. No control command was added (ControlCommandsSnapshot passed, test-2.log).
- **Verdict is REAL**, not ALREADY-FIXED/FALSE-POSITIVE (evidence at the top of this report).
- **Sibling commands** (ControlCommandsController.cpp, ControlCommandsControllerMap.cpp, ControlCommandsControllerScripts.cpp,
  ControlCommandsControllerTemplates.cpp): `controller.surface_state` and `controller.template_list` are not mutating
  (table rows :66, :74), unaffected. `controller.map` / `controller.unmap` are `TrueInverse, true` journal steps
  (ControlReversibilityTableCustomisation.cpp:62-64) and do not use this handler, unaffected; UndoHonestyTest, which
  includes the remap-keeps-takeover-target case, passed. `controller.script_start` / `script_state` / `script_stop`
  are not project writes (ControlCommandsControllerScripts.cpp:99-102), unaffected. `controller.template_save` /
  `template_apply` / `template_delete` act on files in the user config dir (rows :103-:126), unaffected.
  `controller.feedback` is the one sibling with the same refusal; it is deliberately left as is because its change also
  borrows the MIDI port mode, so an `enabled=<was>` inverse would not be exact (see Other findings). `controller.soft_takeover`
  is the fix itself.
- **Gates (feature_check.py): BLOCKED by the lane guard**, not by a finding. The script's internal
  `git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` is refused (`bunny-guard ... not allowed in a Bunny lane`,
  gates-1.log, EXIT=1), so there is no PASS/FAIL table and `submit_check.py` reports the same gate as FAIL (submit-1.log).
  Not worked around. Verified by hand instead: the one new function (`softTakeoverTransaction`) has no branches (CCN 1); no
  new file besides this report; both changed product files are already in tests/fork-sources.txt (lines 1748 and the table file's
  existing entry) so no registration edit was needed.
