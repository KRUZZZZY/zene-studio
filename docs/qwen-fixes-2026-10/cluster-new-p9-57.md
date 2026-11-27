FIXED

# cluster new-p9-57: relink undo silently discards file-write failures

new-p9-57: FIXED

## Decision: REAL

- `src/core/ControlCommandsProjectArchive.cpp:305-317` (before the fix): `recordProjectFileWrite`, the
  recorded step of `project.relink`, ran `controlWriteFileBytes(path, previous|written, true, &ignored)` in
  both its undo and its redo closure, and threw away the `bool` result and the error.
- Journal actions are `void` (`include/ControlReversibility.h:478`, `ProjectJournal::undo()`
  `src/core/ProjectJournal.cpp:158-169`). So the only way a failed action reaches the caller is the
  existing side channel `control::recordActionRestoreFailure()` (`include/ControlReversibility.h:534`).
  `control.undo` reads it at `src/core/ControlCommandsControl.cpp:349,357` and `control.redo` at
  `src/core/ControlCommandsControl.cpp:571,580`, and both turn it into a typed `Refused` failure: "cannot
  undo ...: the recorded action was NOT restored - <reason>".
- Relink never called that channel. A restore write that failed (path unwritable, path replaced by a
  directory) was therefore answered with `undone: true`. The RED run below shows this.

## Fix

`src/core/ControlCommandsProjectArchive.cpp`: a new helper, `writeRelinkStep(path, bytes, isUndo)`, which
both closures now call. It writes the bytes and, when `controlWriteFileBytes` fails, calls
`recordActionRestoreFailure("the project file <path> was NOT restored|re-relinked - <write error>")`. This
is the same shape as the sibling `writeStep` in `src/core/ControlCommandsBrowserCollections.cpp:110-116`.

- **Scope:** only the failure path changes. A successful undo or redo behaves exactly as before. No new
  control command. No audio-thread code: journal actions run on the control/GUI thread.
- **Still one undo step:** the journal step is popped as it was before. That matches every other
  `recordActionRestoreFailure` caller, and the existing contract in
  `src/core/ControlCommandsControl.cpp:317-323`.
- **Complexity:** the new helper has CCN 2.

## Regression test

`tests/src/core/ControlProjectArchiveTest.cpp`:
- `relinkUndoReportsAFailedRestoreWrite`: relink, then replace the project file with a directory, so
  QSaveFile cannot open it. This is deterministic and does not depend on permissions or root. Then
  `control.undo` must answer `ok=false` with "NOT restored".
- `relinkRedoReportsAFailedReapplyWrite`: relink, a successful undo (bytes compared), the same directory
  swap, then `control.redo` must answer `ok=false` with "NOT restored".

Test matrix:
- **Normal path:** the existing `relinkRepointsTheReferenceAndUndoRestoresTheFile` still passes.
- **Failure:** undo write failure and redo write failure (the new cases).
- **Exhaustion/reconfiguration:** not applicable. The step is a single file write with no bound or
  configuration of its own.
- **Audio thread:** not touched.
- **Platform:** only the existing `QSaveFile` and `QString` API is used. Nothing Qt-6-only.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p9-57.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ControlProjectArchiveTest -j4 > $L/red-build-1.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R ControlProjectArchiveTest --output-on-failure > $L/red-test-1.log 2>&1` | 8 |
| GREEN build | `cmake --build build --target zene ControlProjectArchiveTest -j4 > $L/green-build-1.log 2>&1` | 0 |
| GREEN test | `ctest -R ControlProjectArchiveTest --output-on-failure > $L/green-test-1.log 2>&1` | 0 |
| 4b revert | `git diff -- src/core/ControlCommandsProjectArchive.cpp > $L/fix.patch && git apply -R $L/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene ControlProjectArchiveTest -j4 > $L/revert-build-1.log 2>&1` | 0 |
| 4b test (no fix) | `ctest -R ControlProjectArchiveTest --output-on-failure > $L/revert-test-1.log 2>&1` | 8 |
| 4b re-apply | `git apply $L/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene ControlProjectArchiveTest -j4 > $L/reapply-build-1.log 2>&1` | 0 |
| 4b test (fix) | `ctest -R ControlProjectArchiveTest --output-on-failure > $L/reapply-test-1.log 2>&1` | 0 |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gates-1.log 2>&1` | 0 |

`$L` is the log folder above.

revert-test-1.log (without the fix):
```
FAIL!  : ControlProjectArchiveTest::relinkUndoReportsAFailedRestoreWrite() '!answeredOk' returned FALSE. (an undo whose restore write failed must not answer success)
FAIL!  : ControlProjectArchiveTest::relinkRedoReportsAFailedReapplyWrite() '!answeredOk' returned FALSE. (a redo whose re-apply write failed must not answer success)
Totals: 23 passed, 2 failed, 0 skipped, 0 blacklisted, 1957ms
```

green-test-1.log and reapply-test-1.log (with the fix): `100% tests passed out of 1`.

gates-1.log: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
no-tautology, doc-figures, complexity ("no new item in your files") and file-length ("no new item in your
files") all PASS. `RESULT: PASS`.

## Registration

`src/core/ControlCommandsProjectArchive.cpp` is a fork file, already listed at `tests/fork-sources.txt:1863`.
The test file already exists and is registered (`tests/CMakeLists.txt:296`). No new files were added, and
the fork-sources gate passes.

## Other findings (not fixed here)

The same discarded-write pattern exists in sibling commands outside this cluster's command:
- `src/core/ControlCommandsChain.cpp:131,136`: the chain-preset save undo and redo ignore
  `controlWriteFileBytes`.
- `src/core/ControlCommandsPluginPreset.cpp:372`: the plugin-preset structural undo step ignores
  `controlWriteFileBytes`.

Both should get the same `recordActionRestoreFailure` treatment, each with its own regression test.

Delegation: Sonnet wrote the two regression cases and ran the RED build and test. Haiku ran the GREEN build
and test and the step-4b revert/re-apply sequence. I did the diagnosis, the fix (about 10 lines in one
file), the review of both diffs and logs, the gates, the report and the commit. DeepSeek was not needed.

## Self-check
