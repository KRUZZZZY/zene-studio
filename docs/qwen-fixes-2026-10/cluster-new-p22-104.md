FALSE-POSITIVE

new-p22-104: FALSE-POSITIVE

The finding says `recordAggregate` can report `reversible:true` with an empty class, and asks that the class be
required non-empty before the claim is made. The record can indeed read `class:'' reversible:true` — I drove it and
printed it — but that pair is the shape the registry produces **on purpose** for a command the contract table does
not describe, on the primary single-record path as well, and the claim is true where it is made: `control.undo`
takes the step back. Measured, the proposed fix replaces that true claim with a false one, refuses an undo that
works, and makes the aggregate disagree with the one-child path of the same function. What the aggregate does lose
is the child's "NO CONTRACT ROW" sentence (it is not composed into `aggregate.mechanism`); that is not what the
finding reports and it makes no false claim, so it is not changed here (see Other findings).

## Verdict and evidence

1. **The code the finding names is where it says.** `src/core/ControlRegistryRecords.cpp:147`
   (`aggregate.reversible = everyChildReversible;`) and `:150` (`aggregate.cls = aggregateClassOf(classes);`).
   `aggregateClassOf` (`:41-57`) returns an empty string for a child class that is not in
   `{irreversible, snapshot, true_inverse}` — i.e. for a child with no contract row, or one classed
   `not_mutating` — so the two fields are computed independently, exactly as the finding describes.

2. **`reversible` is not a function of the class anywhere in this code; it is the claim "control.undo takes this
   step back".** `docs/UNDO-BOUNDS.md:168` states the question the field answers: "which command is still
   reversible, and what the next Ctrl+Z will take back". `control.undo` reads only that flag to decide whether to
   unwind the journal: `src/core/ControlCommandsControl.cpp:423-429` (`answerIrreversibleTop`: `if (top.reversible)
   { return std::nullopt; }`, else a typed refusal), reached from `:473`.

3. **The primary path produces the same pair deliberately.** `src/core/ControlRegistry.cpp:681-691`
   (`stampContract`, no row): `tx->cls = QString();` and the mechanism is prefixed `"NO CONTRACT ROW for this
   command (the classification table is incomplete); "`, while the comment states the decision — "The claim is kept
   and the record says the row is missing … silently downgrading a handler's honest inverse would hide the real
   problem (a command the contract forgot)". `include/ControlRegistry.h:121-125` documents `cls` as the table's
   class, so an empty `cls` means "the table does not describe this command", not "the step is unsure".

4. **An aggregate with a single unclassed child is that same path, so the aggregate merely mirrors it.**
   `src/core/ControlRegistryRecords.cpp:82-86`: one held child is recorded by
   `recordTransactionOf(held[0].command, …)`, which keeps `reversible:true`, sets `cls = ""` and writes the
   "NO CONTRACT ROW" sentence. Probed this session (log `probe-run-1.log`):
   `one-unclassed: command='test.probe_a' class='' reversible=true mechanism=NO CONTRACT ROW for this command (the
   classification table is incomplete); test`. Requiring a non-empty class in `recordAggregate` alone would make
   the same wrapper's one-child and two-child records disagree about the same journal step.

5. **The claim in the aggregate is true where it is made: the journal step is real and control.undo reverses it.**
   Probed this session, a wrapper running two commands with no contract row (log `probe-run-1.log`):
   `two-unclassed: class='' reversible=true commands=2 undo_ok=true a=false b=false depth=0->0` — `control.undo`
   answered ok, both children's journal actions ran their undo half, and the journal depth returned to 0. The
   record's own mechanism (`:151-152`) says "one journal step covering the nested commands listed in
   inverse.children; control.undo reverts all of them", and that is what happened.

6. **Today's product surface cannot even reach an empty-class aggregate.** Every registered command has a contract
   row (`tests/src/core/ReversibilityContractTest.cpp:294-310`, `everyRegisteredCommandHasAContractRow`), and the
   only mutating commands classed `not_mutating` are the three documented refusals that refuse every call
   (`:408-425`, `theOnlyUnclassedMutatingCommandsAreTheRefusals`); a refused call records nothing, so it can never
   be a held child. The empty class is the alarm for a command the table forgot, and the anti-drift test is what
   raises it.

## What the proposed fix does, measured

I applied the finding's fix (`if (aggregate.reversible && aggregate.cls.isEmpty()) { aggregate.reversible =
false; }` after `:150`), rebuilt, and ran the same probe. The record stopped claiming reversibility, and the undo
that had worked was refused (log `probe-run-2-candidate-fix.log`):

```
PROBE two-unclassed: class='' reversible=false commands=2 undo_ok=false a=true b=true depth=0->1
PROBE two-unclassed mechanism: one journal step covering the nested commands listed in inverse.children; control.undo reverts all of them
FAIL!  : ... Compared values are not the same
   Actual   (record.value(QStringLiteral("reversible")).toBool()): 0
   Expected (true)                                               : 1
Totals: 2 passed, 1 failed, 0 skipped, 0 blacklisted, 1014ms
```

The step stayed on the journal (`depth=0->1`) and both children's edits stayed applied (`a=true b=true`), while the
record's own mechanism still promised "control.undo reverts all of them". The GUI reads the flag the same way:
`src/gui/UndoHistoryPanel.cpp:94` appends " - cannot be undone" for a false flag, so the Undo History panel would
label an undoable step un-undoable. That is a false claim where the finding asked me to remove a true one.

## Commands and exit codes (this session)

All output is in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-104.r1/logs`.

| What | Command | Log | EXIT |
| --- | --- | --- | --- |
| Build the probe | `cmake --build build --target ControlRegistryNestingTest -j4` | `probe-build-1.log` | 0 |
| Run the probe (product unchanged) | `cd build/tests && ./ControlRegistryNestingTest probeUnclassedChildrenInAnAggregate` | `probe-run-1.log` | 0 |
| Apply the finding's fix, rebuild | `cmake --build build --target ControlRegistryNestingTest -j4` | `probe-build-2-candidate-fix.log` | 0 |
| Run the probe with that fix | same as above | `probe-run-2-candidate-fix.log` | 1 (the `reversible` assertion fails) |
| Revert both temporary edits, rebuild | `git checkout -- src/core/ControlRegistryRecords.cpp tests/src/core/ControlRegistryNestingTest.cpp`, then the build | `build-3-restored.log` | 0 |
| The area's own test family, clean tree | `cd build/tests && ctest -R ControlRegistryNestingTest --output-on-failure` | `test-3-restored.log` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-final.log` | 0 |

The probe was a temporary test function (never committed): `git status --porcelain` printed nothing after the
revert, and the product file is back at its original text (`ControlRegistryRecords.cpp:147-150`, re-read with the
search tool after the revert). No product file, no test and no command changed in this session's commit.

## Registration

No product or test file changed, so `tests/fork-sources.txt` and `tests/upstream-modifications.txt` are unchanged.
The only file this job adds is this report.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not applicable:
  the verdict is FALSE-POSITIVE and no product change exists, so there is no fix to revert. What I did instead is
  the reverse test: the probe (which asserts the record reads `class:'' reversible:true` and that `control.undo`
  then works) PASSES on the current tree (`probe-run-1.log`, EXIT=0) and FAILS with the finding's proposed fix
  applied (`probe-run-2-candidate-fix.log`, EXIT=1). Both runs are logged; no test was added to the tree.
- **The test is deterministic: no wall-clock timing, sleeps or races.** The probe is a synchronous QtTest slot that
  registers two test commands, invokes one wrapper and reads `ControlRegistry::transactions()`; it uses no timers,
  no threads, and asserts journal depth instead of elapsed time. It was removed before the commit.
- **The fix is at the cause and complete: every caller and sibling checked and consistent.** No fix. The siblings I
  read are `flushNestedRecords` (`ControlRegistryRecords.cpp:64-87`, incl. the one-child `recordTransactionOf` at
  `:84`), `extendForMergedStep` (`:90-119`, which sets `top.cls = aggregateClassOf({top.cls, stamped.cls})` at
  `:109` and would fail the finding's invariant in exactly the same way), `recordTransactionOf`/`stampContract`
  (`ControlRegistry.cpp:601-707`), `answerIrreversibleTop`/`undoLastCommand`
  (`ControlCommandsControl.cpp:421-473`) and `UndoHistoryPanel::transactionText` (`UndoHistoryPanel.cpp:89-96`).
  They agree: an unclassed command keeps its reversible claim and the record says the row is missing.
- **No collateral damage.** Nothing changed, so old projects, saved data and every caller behave as before. The
  collateral question was asked of the proposed fix instead, and it fails it: it turns an undo that works into a
  typed refusal and an Undo History row that says "cannot be undone" (see "What the proposed fix does, measured").
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** `src/core/ControlRegistry.cpp:681-691` (the no-row branch keeps the claim and writes "NO CONTRACT ROW"), the
  same pair produced by the one-child path at `src/core/ControlRegistryRecords.cpp:82-86`, `reversible`'s meaning at
  `src/core/ControlCommandsControl.cpp:423-429` and `docs/UNDO-BOUNDS.md:168`, and the measured undo in
  `probe-run-1.log` (`undo_ok=true`, `a=false b=false`, `depth=0->0`).
- **Realtime, undo and commands.** No product change; nothing runs on the audio thread; no control command, id,
  result schema or reversibility row was added, so the `ControlCommandsSnapshot` canary cannot move.
- **Gates.** `feature_check.py` on this tree: all eight rows PASS, `RESULT: PASS`, EXIT=0 (`gates-final.log`).

## Other findings

- `recordAggregate` does not compose the children's mechanisms, so a child's "NO CONTRACT ROW for this command (the
  classification table is incomplete)" sentence appears only in the child's own record and not in the aggregate that
  stands for it (`ControlRegistryRecords.cpp:151-155` builds `aggregate.mechanism` from two fixed sentences). It is a
  diagnostic gap, not the false claim the finding reports; fixing it would change record text and is out of scope
  here.
