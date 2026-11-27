FIXED

# Cluster 4805 - `note.across` could leave a partially applied batch

## Verdict and evidence
REAL. `across()` (`src/core/ControlCommandsNoteAcross.cpp`) validated schemas and clip ids in `prepare()`, then ran the
handler once per clip and ignored every handler failure: a failing clip became an `ok:false` row and the batch still
returned success when at least one earlier clip had been edited. `note.scale` refuses a clip whose notes would end past
`MaxSongLength` (`src/core/ControlCommandsNoteShape.cpp:125-129`, kind InvalidArgs), a condition `prepare()` cannot see.
Measured: the new test failed before the fix with `'!done.ok' returned FALSE. (a refused clip still let the batch succeed)`.

## Fix (src/core/ControlCommandsNoteAcross.cpp)
Rollback, not preflight (eleven handlers each own their refusal rules; a preflight copy of each would drift).
- `BatchBackup` saves each clip's state (`saveState` into a `DataFile`, the form the undo journal uses) and holds a copy of the
  journal's undo/redo stacks (`detachHistory` + `reattachHistory`, implicitly shared, so cheap) before the first handler runs.
- `runCalls()` runs the handlers. A failure that is not a "nothing to do" answer calls `BatchBackup::restore()`
  (journalling off, `restoreState` per clip, `AutomationClip::resolveAllIDs()` when a state carried automation, then the held
  history back) and returns that failure with the clip named, kind preserved. The registry then finds no step pushed, so it
  records no transaction and the undo/redo stacks are exactly as before.
- "Nothing to do" is unchanged: NotFound and Refused (`note.transpose` on an empty clip answers Refused "has no notes",
  `note.scale` on an empty scope NotFound) stay reported rows, not fatal. Any other kind (InvalidArgs, Busy) fails the batch.
  Checked against the handlers' failure kinds (Haiku read of the eleven handlers, kinds confirmed by me in
  `ControlCommandsNoteShape.cpp:116-129`).
- `across()` kept complexity 10 by moving the loop into `runCalls()`.
- No new command, nothing on the audio thread (UI-thread control code). The first-clip-fails case and the refused-clip-later case
  both return the refusal (previously a single hard failure turned into "changed none of the clips").

## Test (tests/src/core/NoteCurvesAcrossTest.cpp)
- `aRefusedClipRollsTheWholeBatchBack`: two clips, `note.scale` x2; one fits, one would end past `MaxSongLength`. In both orders:
  batch not ok, InvalidArgs, both clips' note positions/lengths unchanged, `undoDepth`, `redoDepth` (a redo step is staged
  first) and the control transaction count unchanged. Then the fitting clip alone still scales and is one undo step.
- `anEmptyClipIsStillSkippedNotFatal`: guard for the collateral case (empty clip -> Refused stays skipped).
- Deterministic: no timing, no sleeps.

## Commands (copied from the logs in /home/kruzzzzy/.config/kads/zene/state/runs/4805.r1/logs)
| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene NoteCurvesAcrossTest -j4 > logs/build-red.log 2>&1` | 0 |
| RED test | `(cd build/tests && ctest -R NoteCurvesAcross --output-on-failure > logs/test-red.log 2>&1)` | 8 (aRefusedClipRollsTheWholeBatchBack FAIL) |
| GREEN build (final code) | `cmake --build build --target zene NoteCurvesAcrossTest -j4 > logs/build-final-green.log 2>&1` | 0 |
| GREEN test | `(cd build/tests && ctest -R NoteCurvesAcross --output-on-failure > logs/test-final-green.log 2>&1)` | 0 |
| family | `(cd build/tests && ctest -R "Note\|Across\|Groove\|ScaleSnap" --output-on-failure > logs/test-final-family.log 2>&1)` | 8: 35 of 36 pass; only `NoteCanvasComplexityGate` fails ("lizard is not installed", environment) |
| 4b revert | `git diff -- src/core/ControlCommandsNoteAcross.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b red build | `cmake --build build --target zene NoteCurvesAcrossTest -j4 > logs/build-final-red.log 2>&1` | 0 |
| 4b red test | `ctest -R NoteCurvesAcross --output-on-failure > logs/test-final-red.log 2>&1` | 8 (the new slot FAILS; 14 others pass) |
| 4b re-apply | `git apply logs/fix.patch` | 0 |
| 4b green build | `cmake --build build --target zene NoteCurvesAcrossTest -j4 > logs/build-final-green2.log 2>&1` | 0 |
| 4b green test | `ctest -R NoteCurvesAcross --output-on-failure > logs/test-final-green2.log 2>&1` | 0 |

## Gates (step 5): not run to completion - BLOCKED by the harness
`python3 .../feature_check.py <worktree> > logs/gates.log 2>&1` exited 1 before printing a table: the script runs
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9...` and the session's bunny-guard refused it
("not allowed in a Bunny lane"). I did not work around it. So complexity / file-length / registration were checked by hand only:
the file is already in `tests/fork-sources.txt` (line 1821), the changed file is ~250 lines, `across()` CCN stays 10, new
`BatchBackup::restore` is ~8, `runCalls` ~7. Unverified by the gate itself.

## Self-check
See the completion-check output; items answered below as they came up.

## Other findings (not fixed here)
- `groove.quantize` always takes a checkpoint even when no note moves (`ControlCommandsGrooveEdit.cpp:355`), unlike its siblings.
- `note.ratchet` "no note long enough" is typed NotFound though its description says Refused.
- The edit lock check (`EditLocks::refuses`) runs in the registry, and `note.across` calls the handlers directly, so a locked clip among `clips` is checked only as far as the registry's `note.across` argument handling goes (not verified).
- `NoteCanvasComplexityGate` needs `pip install lizard` on this box.

Delegation: Haiku read the eleven handlers' failure kinds, and ran every build, the RED/GREEN/family ctest runs and the 4b revert/re-apply cycle (reports checked against the logs and `git status`); I wrote the test, the fix, and this report.
