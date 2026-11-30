FALSE-POSITIVE

# cluster new-p11-23 - "Undoing a trim can snap the clip to a different frame"

Finding: `src/core/ControlCommandsClipTrim.cpp:191` (historical). It says the tick trim's inverse
omits `zero_crossing:false`, so "undo dispatches `clip.trim` again" and the omitted option falls back
to `arrangement.modes`' zero-crossing snap. The second half of that chain does not exist on this
branch: `control.undo` never dispatches this inverse, so a trim's undo cannot snap anything. Nothing
in `src/`, `include/`, `plugins/` or `tests/` is changed by this report.

Branch `bugs/qwen-new-p11-23`, base `34b5e30a245fd42db92770b54f8079204dad0a45`.

## The mechanism the finding relies on, checked against the code

| Step the finding assumes | What the code does |
|---|---|
| The recorded inverse is dispatched by undo | `transactionPayload` writes `before`, `inverse.{op,args}`, `reversible` and `mechanism` - and never `applies` (`src/core/ControlEditSupport.cpp:519-531`). |
| - | `control.undo` dispatches an inverse command ONLY when `inverse.applies == "command"`; the default is `"journal"` (`src/core/ControlCommandsControl.cpp:387-388`), and the dispatch is `registry.invoke(op, ...)` at `:391` (`undoByCommand`, `:383`). |
| - | With no `applies`, the record is undone through the engine's own journal: `undoLastCommand` falls through `undoByCommand` to `undoRecordedJournalStep` (`src/core/ControlCommandsControl.cpp:509-510`, `:431-443`) and `undoThroughJournal` (`:345-356`, the `journal->undo()` at `:354`) calls `ProjectJournal::undo()`. |
| `clip.trim` records an inverse this family would dispatch | The tick trim takes the Clip checkpoint BEFORE any write (`src/core/ControlCommandsClipTrim.cpp:208`), writes `pos`/`len`/`off`/`autoresize` at `:209-212`, and records `inverse = {op: clip.trim, args: {clip,start,end}}` with no `applies` at `:213-220`, under the clause that names the checkpoint mechanism (`:83-86`). |
| the frame path (what a re-dispatched `clip.trim` would take) | It takes its own Clip checkpoint too (`src/core/ControlCommandsClipFrames.cpp:157`) and records `op: control.undo` (`:161-163`). Its `zeroCrossing()` default reads the global mode (`:47-50`) and `wanted()` decides the path (`:116-122`) - but only when the command is INVOKED, never on undo. |
| `applies: command` is used by clip verbs | Only the browser, crash-control and livecode families set it: `src/core/ControlBrowserSupport.cpp:497` and `:515`, `src/core/ControlCommandsCrashControl.cpp:187`, `src/core/ControlCommandsLivecode.cpp:72`. No `clip.*` command does. |

`ControlRegistry::Transaction::inverse` is "the inverse operation, serialised"
(`include/ControlRegistry.h:118`); for a journal record the mechanism is the checkpoint the handler
took, which is what `mechanism` and `step` say. `clip.move` (`src/core/ControlCommandsClip.cpp:229-231`)
and `clip.slip` (`src/core/ControlCommandsClipTrim.cpp:264-274`) record the same descriptive inverse, so
the trim is consistent with its siblings.

## Reproduced before deciding: a probe against the unmodified product code

The probe was added as one slot to the area's existing test file
(`tests/src/core/ArrangingCatchUpTest.cpp`, next to `aTrimMovesTheStartToAFrameAndUndoesWholly`), built,
and run against the tree as it is - no product change. It drives the finding's exact "when": the global
zero-crossing snap is ON, the trim is a tick trim that passes `zero_crossing:false`, then `control.undo`.

```cpp
	void aTickTrimUndoesItsOwnEdgesWhileTheGlobalSnapIsOn()
	{
		SampleClip* clip = freshClip();
		const int endBefore = clip->endPosition().getTicks();
		const bool snapBefore = arrangement::modes().snapToZeroCrossings;
		QVERIFY(run(QStringLiteral("arrangement.modes"),
			{{QStringLiteral("snap_to_zero_crossings"), true}}).ok);
		const ControlResult trimmed = run(QStringLiteral("clip.trim"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("start"), 37},
				{QStringLiteral("end"), 51}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY2(trimmed.ok, qPrintable(trimmed.errorMessage));
		QCOMPARE(clip->startPosition().getTicks(), 37);
		QCOMPARE(clip->endPosition().getTicks(), 51);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});  // the tick path writes no window
		QCOMPARE(clip->leadFrames(), f_cnt_t{0});
		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(), QStringLiteral("clip.trim"));
		QVERIFY2(!undone.result.contains(QStringLiteral("restored_by")),
			"control.undo dispatched the recorded inverse command instead of unwinding the journal");
		QCOMPARE(undone.result.value(QStringLiteral("mechanism")).toString(), QStringLiteral("lmms::ProjectJournal"));
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->endPosition().getTicks(), endBefore);
		QCOMPARE(clip->startTimeOffset().getTicks(), 0);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});
		QCOMPARE(clip->leadFrames(), f_cnt_t{0});
		QVERIFY(run(QStringLiteral("arrangement.modes"),
			{{QStringLiteral("snap_to_zero_crossings"), snapBefore}}).ok);
	}
```

Result: `PASS   : ArrangingCatchUpTest::aTickTrimUndoesItsOwnEdgesWhileTheGlobalSnapIsOn()`,
`Totals: 3 passed, 0 failed, 0 skipped`, EXIT=0 (`test-3-probe.log`). The two assertions that would
catch the reported defect are the mechanism pair: a command dispatch reports `restored_by` and a journal
undo reports `mechanism: lmms::ProjectJournal`; and the state pair, because a re-dispatched `clip.trim`
under the global snap takes `wanted()`/`trimHeadToFrame` and leaves a non-zero `srcin` and `lead` and a
different start tick. Neither happened. The probe was reverted afterwards (its file change is gone;
`git status --porcelain` is empty), so the report can be re-run by re-applying the block above.

## Commands run, with exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p11-23.r1/logs`.

| # | command | EXIT |
|---|---|---|
| 1 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` (probe added) | 0 |
| 2 | `cd build/tests && ctest -R ArrangingCatchUpTest --output-on-failure > .../test-1-probe.log 2>&1; echo EXIT=$?` | 8 (2 environment failures, see below; the probe itself PASSed) |
| 3 | `./ArrangingCatchUpTest aTickTrimUndoesItsOwnEdgesWhileTheGlobalSnapIsOn > .../test-2-probe-only.log 2>&1; echo EXIT=$?` | 0 |
| 4 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-2.log 2>&1; echo EXIT=$?` (probe sharpened with the mechanism pair) | 0 |
| 5 | `./ArrangingCatchUpTest aTickTrimUndoesItsOwnEdgesWhileTheGlobalSnapIsOn > .../test-3-probe.log 2>&1; echo EXIT=$?` | 0 |
| 6 | `git checkout -- tests/src/core/ArrangingCatchUpTest.cpp` then `git status --porcelain` | 0, no output |
| 7 | `cmake --build build --target ArrangingCatchUpTest -j4 > .../build-3-revert.log 2>&1; echo EXIT=$?` (pristine test file) | 0 |
| 8 | `cd build/tests && ctest -R ArrangingCatchUpTest --output-on-failure > .../test-4-family-baseline.log 2>&1; echo EXIT=$?` | 8 - the same two environment failures as run 2, so they are not caused by the probe |
| 9 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` (before the report existed, 0 changed files) | 0 (`RESULT: PASS`, 8 PASS rows) |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-2.log 2>&1; echo EXIT=$?` (final tree: this report is the only changed file) | 0 (`RESULT: PASS`, 8 PASS rows, `complexity`/`file-length` = "no new item in your files") |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p11-23 > .../submit-1.log 2>&1; echo EXIT=$?` | 0 (`RESULT: PASS - submit`; the only entries are the five ASK items answered in this section) |

Run 8's failures, identical with and without the probe, are the box, not the code:
`newDocumentsCarryTheirTypesTemplate` cannot write `~/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt`
(no writable cache directory), and `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` cannot load
`tripleoscillator` ("Plugin not found"), plus the file's pre-existing `QSKIP` in
`copyDevicesNamesExactlyOneSource`. Totals: run 2 `12 passed, 2 failed, 1 skipped`; run 8
`11 passed, 2 failed, 1 skipped` - the extra pass in run 2 is the probe. No test, gate or ratchet is
weakened here: no test file is changed.

Step 4b (revert the product change, prove RED, reapply, prove GREEN) has nothing to revert: this closure
changes no product file, and the probe is not offered as a regression test for a fix. The `git diff` since
the base is empty apart from this report.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** There is
  no product change: the finding is false. The evidence is the probe against the unmodified product code
  (run 5, EXIT=0) plus the code references above.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it
  uses).** The probe sets the mode through `arrangement.modes` and reads a `QTemporaryDir` tone fixture; the
  only inputs are the injected tick values (37, 51) and the injected `zero_crossing:false`. No sleeps, no
  timers, no threads.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** Nothing is changed. The siblings were checked anyway: the frame path
  (`src/core/ControlCommandsClipFrames.cpp:157-163`) records `control.undo` with no `applies`; `clip.move`
  (`src/core/ControlCommandsClip.cpp:229-231`) and `clip.slip` (`src/core/ControlCommandsClipTrim.cpp:264-274`)
  record descriptive inverses with no `applies`; `applies: command` exists only in the browser, crash-control
  and livecode families.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added
  does not hit other callers that legitimately exceed it.** No product file, no data, no schema and no gate is
  touched; `git status --porcelain` is empty and gates run 9 is `RESULT: PASS`.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that
  shows it.** `src/core/ControlEditSupport.cpp:519-531` (no `applies` is recorded) and
  `src/core/ControlCommandsControl.cpp:387-388` (only `applies: command` dispatches) are the proof that undo
  cannot re-run `clip.trim`; `src/core/ControlCommandsClipTrim.cpp:208` is the checkpoint undo actually
  unwinds.

## Other findings

- `ArrangingCatchUpTest` is not green on this box for environment reasons unrelated to this finding:
  the cache directory is not writable (`newDocumentsCarryTheirTypesTemplate`) and the built-in
  `tripleoscillator` plugin is not found by this binary. The file also carries a pre-existing `QSKIP` in
  `copyDevicesNamesExactlyOneSource`. Left alone: fixing either is outside this cluster.
- `src/core/ControlCommandsClipTrim.cpp:216-220` records inverse args a client could re-issue by hand. With
  `applies` absent they are descriptive and undo does not use them, so this is not a defect; if the family
  ever moves to `applies: command`, `zero_crossing:false` would then matter. Not changed here, because that
  would be a change to behaviour outside the reported bug.
