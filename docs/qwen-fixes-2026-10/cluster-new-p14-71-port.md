FIXED

Cluster new-p14-71-port: "Port: Building an empty transplant plan still records an undo step".

## Verdict and evidence

REAL, in `transplant::buildAsOneStep` itself. Pre-fix, `src/core/ControlProjectTransplantChannels.cpp:300-310` called `addUndoStep(undo, redo)` unconditionally BEFORE `build(plan, made.get())`. For an empty `TrackPlan` the build loop runs zero times and makes no track and no channel, yet the step was still pushed: `addUndoStep` (`src/core/ControlReversibility.cpp:147-152`) calls `ProjectJournal::addJournalAction`, which clears the redo stack and pushes the step (`src/core/ProjectJournal.cpp:314-329`). Undoing it removes nothing; it only sits between the user and the edit below it.

Callers checked (all three production paths already refuse an empty plan before reaching the function, which is why the defect shows at the function/test-seam level rather than through a command):

- `pasteTracks` returns a failure when `plan.documents.isEmpty()` (`src/core/ControlCommandsImportTracks.cpp:278`) before calling `buildAsOneStep` at `:279`.
- `importTrackElements` goes through `chosen()`, which fails when the chosen index list is empty (`src/core/ControlCommandsImportTracks.cpp:157-161`) before building at `:292`.
- `reference.copy_tracks` reaches the same `importTrackElements` (`src/core/ControlCommandsReference.cpp:121-122`).

`buildAsOneStep` is public API (`include/ControlProjectTransplant.h:117`) and is called directly by tests, so its own contract — one step for the tracks/channels it made — is the place to fix: an empty plan made none, so it records none.

## Fix

- `src/core/ControlProjectTransplantChannels.cpp:304`: `if (plan.documents.isEmpty()) { return {}; }` before any step is recorded. The non-empty path is byte-for-byte the previous behaviour (same step recorded before the build, same undo/redo lambdas).
- `include/ControlProjectTransplant.h:115-117`: the contract comment now states that an empty plan records no step.
- No new/changed command, no audio-thread code, no journal API change. The build path is UI/control-thread only, as before.

Sibling deliberately left unchanged: a NON-empty plan that builds nothing (every document unbuildable, or every copied track of a type this build cannot create) still records its step, exactly as before. The command callers back their `__transaction` claim on that step (`src/core/ControlCommandsImportTracks.cpp:193-194`, `src/core/ControlCommandsReference.cpp:124-126`) and report the skipped count, so narrowing those cases safely needs caller transaction handling beyond this finding. See "Other findings".

## Regression test

`tests/src/core/UndoBoundsTest.cpp:739-747`, `UndoBoundsTest::anEmptyTransplantPlanIsNotAnUndoStep`: restores the shipped undo caps first (a lowered cap could mask a push by evicting), turns journalling on, captures `depth()`, builds an empty `TrackPlan{}` through the public `transplant::buildAsOneStep`, and asserts no tracks/channels were made and the journal depth is unchanged. No sleeps, timers or threads.

Why it lives in `UndoBoundsTest.cpp` and not `ImportTrackIoTest.cpp`: the test was first written in `ImportTrackIoTest.cpp`, where it correctly went RED (depth 1 vs 0, log `test-1-red.log` EXIT=8), but that file sits at 498 code lines at HEAD and the test pushed it to 517, failing the file-length gate as a new item (`feature-check-1.log` EXIT=1). `UndoBoundsTest.cpp` (451 code lines at HEAD, 461 with this test) already hosts the sibling "…IsNotAnUndoStep" cases and has the journal helpers. `ImportTrackIoTest.cpp` is restored unchanged (498 code lines). Re-anchoring the gate was not an option.

## Commands and EXIT codes

Log folder: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-71-port.r2/logs/`. Builds run from the worktree; ctest from `build/tests`. Commands are shown abridged; full output is in the named logs.

| # | Command | Log | EXIT | Result |
| --- | --- | --- | --- | --- |
| 1 | `cmake --build build --target ImportTrackIoTest -j4` (test first version, unfixed product) | `build-1-red.log` | 0 | Builds |
| 2 | `ctest -R '^ImportTrackIoTest$' --output-on-failure` (unfixed) | `test-1-red.log` | 8 | `anEmptyTransplantPlanRecordsNoUndoStep` FAIL: `undoDepth()` actual 1, expected 0. Test then moved to UndoBoundsTest (see above) |
| 3 | `cmake --build build --target zene UndoBoundsTest ImportTrackIoTest -j4` with fix reverted (4b) | `build-10-reverted.log` | 0 | Builds |
| 4 | `ctest -R '^UndoBoundsTest$' --output-on-failure` with fix reverted (4b) | `test-12-reverted.log` | 8 | `anEmptyTransplantPlanIsNotAnUndoStep` FAIL: `depth()` actual 2, expected 1 (`UndoBoundsTest.cpp:746`); other 18 cases pass |
| 5 | `cmake --build build --target zene UndoBoundsTest ImportTrackIoTest -j4` with fix | `build-11-reapplied.log` | 0 | Builds (header change: every includer rebuilt) |
| 6 | `ctest -R '^UndoBoundsTest$' --output-on-failure` with fix | `test-13-reapplied-undobounds.log` | 0 | Pass |
| 7 | `ctest -R '^ImportTrackIoTest$' --output-on-failure` with fix | `test-14-reapplied-importtrack.log` | 0 | Pass (command import/paste undo+redo, twins, unparsable-document cases unchanged) |
| 8 | `git diff -- src/core/ControlProjectTransplantChannels.cpp include/ControlProjectTransplant.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | `fix.patch` (2028→regenerated for final 3-line product diff) | 0 | Revert for row 3–4 |
| 9 | `git apply .../logs/fix.patch` | — | 0 | Re-apply for rows 5–7 |
| 10 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `feature-check-3.log` | 0 | All PASS, `RESULT: PASS` |

Earlier intermediate runs (`build-2`…`build-9`, `test-2`…`test-11`, `feature-check-1/2.log`) probed a broader build-first variant and the first test location; they are superseded by rows 3–10 above for the final fix and were not used as evidence for it.

## Self-check

- **Decision with evidence:** REAL. Pre-fix code at `ControlProjectTransplantChannels.cpp:300-310` (unconditional `addUndoStep` before `build`); caller guards cited above show no command path fixes it at the function level.
- **Regression fails without fix, passes with it:** rows 3–4 (EXIT=8, depth 2 vs 1) and rows 5–6 (EXIT=0), by `git apply -R` / `git apply` of `fix.patch` (rows 8–9). Deterministic: no timing, sleeps or races; the seam is the public `TrackPlan`/`buildAsOneStep` API with journalling (`journal()->setJournalling(true)`) and the undo caps (`shipCaps()`) set explicitly in the test, and the journal depth read back directly.
- **Fix at the cause, siblings checked:** the guard is inside `buildAsOneStep`, the one function that records the step. All three callers inspected (above); non-empty plans keep the identical step/undo/redo behaviour, verified by row 7 (import keeps channels/hardware, paste, redo, same-named channels). The builds-nothing non-empty sibling is deliberately unchanged and documented under Other findings.
- **No collateral damage:** the only new branch runs when `plan.documents.isEmpty()`, which no production caller passes (they refuse earlier with typed errors). Saved projects, the wire result (`madeResult`), `setModified()` and transaction payloads are untouched. No limit added.
- **Realtime/undo/commands:** nothing on the audio thread (transplant build runs on the control/UI thread as before; `applyDescription`'s engine change lock is untouched); undo remains one step for a real build and zero steps for an empty plan; no control command added.
- **Registration and gates:** no new files. Changed files were already registered (`ControlProjectTransplantChannels.cpp`, `ControlProjectTransplant.h`, `UndoBoundsTest.cpp` in the fork lists); gate row 10 (`fork-sources` PASS, complexity and file-length "no new item in your files") is the evidence.
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable — the verdict is FIXED, so no such evidence is required; the pre-fix code cited under "Verdict and evidence" is the defect.
- **TODO-from-check items:** none known at writing time; `submit_check.py` output is addressed by any amendments recorded here before commit.

## Other findings

- A non-empty transplant plan that builds nothing still records an undo step (unparsable-only documents, or an all-skipped import of a newer track type). Its command callers claim that step in their `__transaction` payloads (`ControlCommandsImportTracks.cpp:193-194`, `ControlCommandsReference.cpp:124-126`) and `setModified()` runs regardless, so removing the step for those cases needs those callers changed together. Not fixed here.
- The AAF sibling `buildAsOneStep` (`src/core/ControlCommandsAafImport.cpp:231-249`) also records its step unconditionally (after a journalling-off build); its caller refuses an empty model earlier (`:272-276`). Same pattern, different function; not touched by this cluster.
- TSan was not run (does not run on this box per the brief). The change adds one emptiness check on the control thread and removes one journal push for empty plans; no new shared state, so no new race surface was identified by inspection.
