FIXED

# Cluster new-p14-421: a rollback that fails keeps the previous output and says where it is

Verdict: **FIXED**. The report was real - after a failed install or a rollback the code put the
preserved previous output back with `QFile::rename()` and ignored whether that worked, then cleared
`backupPath` and `replacedPrevious` anyway, so the old take stayed under `<out>.backup.<uuid>` with
nobody naming it. Round 2 fixed the shared helper. Round 3, this round, fixes what the review found
on top of it: the two production callers still dropped the failure, the retry could delete a file
that appeared at the destination, and the file was at the 500-line ratchet with no headroom.

## What the round-2 review sent back, and what this round does about it

1. **"Batch freeze and queued bounce ignore rollback failure and its recovery path. In queued bounce
   the prepared value is local to completion, so its retained backup path is lost when completion
   returns."** At the round-2 head (`76952c37d7`) the two callers were
   `76952c37d7:src/core/BatchFreeze.cpp:100-103` (`void rollbackOutputs`, result discarded) and
   `76952c37d7:src/core/RenderQueueBounce.cpp:93-97` (result discarded, and `prepared` was a copy
   made in `beginBounceFinalization`). Now:
   - `BatchFreeze::rollbackOutputs` (`src/core/BatchFreeze.cpp:159-170`) returns one
     `trk-<id>: <reason>` line per target whose previous output could not be put back, joined with
     `; `, and `applyAll` appends it on BOTH failure paths: the install failure
     (`src/core/BatchFreeze.cpp:107`) and the freeze failure (`:400`), through
     `BounceInPlace::appendReason`. `job.error` - and therefore `BatchFreezeJob::toJson()` - carries
     every preserved path.
   - The queued bounce installs, applies and rolls back on the job's own value
     (`src/core/RenderQueueBounce.cpp:262`, `:271` call it with `&job.bounce`), so `backupPath`
     outlives `finishBounce`. The failure is appended by
     `RenderQueue::rollbackBouncedEdit` (`:246-253`), which returns the reason rather than dropping it.
2. **"After a failed rollback, `installed` remains true. A retry unconditionally removes `outputPath`
   again, so a regular file created there since the first failure is deleted before restoring the
   backup."** At `76952c37d7:src/core/BounceInPlace.cpp:484-492` the removal result was ignored and
   `installed` was cleared only after a successful restore. Now
   `BounceInPlace::rollbackPreparedOutput` (`src/core/BounceOutputs.cpp:120-136`) removes the render
   first, refuses (and keeps `installed`) when the path still exists after a failed removal, and
   clears the flag the moment the render is gone - so a retry can never delete a file that appeared
   afterwards. `restorePreviousOutput` (`:47-66`) refuses to rename onto an occupied destination
   (`QFile::rename` would replace it) and keeps `backupPath`/`replacedPrevious` until a rename really
   succeeds, naming both paths in the error.
3. **"The submitted regression ... does not exercise production failure reporting."** Two new tests
   drive the callers' own entry points: `BounceOutputsTest::batchRollbackFailuresNameEveryPreservedTake`
   and `BounceOutputsTest::queuedBounceRollbackReportsThePreservedOutput`.
4. **Diagnostic checkpoint 1 (file length).** `installPreparedOutput`, `commitPreparedOutput`,
   `rollbackPreparedOutput`, `discardPreparedRender`, the `restorePreviousOutput` helper and
   `namesOpenProject` moved out of `src/core/BounceInPlace.cpp` (499 of 500 permitted code lines) into
   the new fork-NEW `src/core/BounceOutputs.cpp` (148 lines), registered in
   `src/core/CMakeLists.txt:210`, `tests/fork-sources.txt` and `tests/all-sources.txt`.
   `namesOpenProject` became a public static (`include/BounceInPlace.h:169`) because `validateRequest`
   in `BounceInPlace.cpp` uses it too.
5. **Diagnostic checkpoint 3 (no silent drop).** The defaulted `error` argument is gone:
   `include/BounceInPlace.h:165` is `static bool rollbackPreparedOutput(PreparedRender*, QString*)`.
   Both callers now pass a sink, so the compiler blocks a silent drop; the only two production call
   sites are the ones changed here.
6. **Diagnostic checkpoint 6 (red proof before the commit).** The red run below was taken with the
   product change reverted in the worktree and restored before any commit; `git status` shows the fix,
   not the revert.

## The code, before and after (this round)

- `src/core/BounceOutputs.cpp:47-66` - `restorePreviousOutput`: returns true when nothing is
  preserved; refuses an occupied destination with `'<out>' is occupied; the previous output is still
  at '<backup>'`; on a failed rename leaves both fields and says `the previous output is still at
  '<backup>'`; clears them only on success.
- `src/core/BounceOutputs.cpp:120-136` - `rollbackPreparedOutput`: while `installed`, removes the
  render (`could not remove the installed render at '<out>'` and keeps the flag when it cannot);
  clears the flag once it is gone; then restores.
- `src/core/BounceOutputs.cpp:80-109` - `installPreparedOutput`: unchanged contract, now appends the
  restore reason through `appendReason` instead of `+=`.
- `src/core/BatchFreeze.cpp:159-170` - `rollbackOutputs`, declared in `include/BatchFreeze.h:108-113`.
- `src/core/BatchFreeze.cpp:107` and `:400` - both failure paths append the collected lines.
- `src/core/RenderQueueBounce.cpp:246-253` - `rollbackBouncedEdit`, declared in
  `include/RenderQueue.h:132-138`; `:262` install and `:271` rollback both use `job.bounce`;
  `applyFinishedBounce` no longer takes a prepared pointer (`include/RenderQueue.h:155-156`).

## Callers and siblings checked

- `src/core/BatchFreeze.cpp:107,400` - the only `rollbackOutputs` call sites; both append.
- `src/core/RenderQueueBounce.cpp:262,271` - install and rollback of the same `job.bounce`; on success
  `commitPreparedOutput(&job.bounce)` (`:275`) still drops the backup.
- `src/core/BounceInPlace.cpp:445,450` - `renderTracks` still installs, commits and discards; no
  rollback there, unchanged.
- `src/core/MixerBusFreeze.cpp:335` - installs and commits, never rolls back: unaffected by the
  signature change.
- `tests/architecture`-style greps: `rollbackPreparedOutput` has exactly two production callers, both
  changed; `installPreparedOutput` has four (BatchFreeze, MixerBusFreeze, RenderQueueBounce,
  renderTracks), all passing a sink, none relying on a defaulted argument.
- The sibling `ClipConsolidate::installWav` has the same shape but is a different command; it is listed
  under Other findings and deliberately not changed here.

## Tests and why they are deterministic

`tests/src/core/BounceInPlaceTest.cpp` (existing file):

- `retryAfterAFailedRestoreKeepsAFileCreatedSince` (`:292`) - the data-loss case. The preserved take
  is missing where the value object names it, so the restore cannot happen; the render is removed and
  `installed` must be cleared. A plain file is then written at the destination: the retry must keep it
  and report both paths. Without the fix the retry deleted that file (`!prepared.installed` returned
  FALSE and the file was gone).
- `rollbackKeepsThePreviousOutputWhenItCannotBePutBack` (`:245`) - the removal fails on a non-empty
  directory; the error names the destination, `installed` stays set, the backup survives, and after
  unblocking the retry restores it.

`tests/src/core/BounceOutputsTest.cpp` (new file, new test target):

- `batchRollbackFailuresNameEveryPreservedTake` (`:87`) - two failed targets produce
  `trk-3: ...` and `trk-7: ...` with their backup paths, a target with nothing preserved adds
  nothing, the message starts with the original install error, and the files that appeared at the
  blocked destinations are untouched.
- `queuedBounceRollbackReportsThePreservedOutput` (`:126`) - `RenderQueue::rollbackBouncedEdit` names
  the render it could not remove, then the backup it could not restore, clears `installed` when the
  render is gone, and restores once the take is back.

Determinism: no clock, sleep, thread or child process. The failure states are filesystem facts - a
non-empty directory at the destination (`QFile::remove` refuses it on Linux, macOS and Windows alike)
and a missing preserved take - so every run takes the same path. The tests that assemble a
`BatchFreezeJob` set its targets' `PreparedRender` fields by hand; no render is started.

### Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | install over an existing output, commit drops the backup | `successfulBounceReplacesAnExistingDestination` (existing) |
| failure | install rename fails, restore succeeds, message unchanged | `failedInstallPutsThePreviousOutputBack` (existing) |
| failure | rollback cannot remove the render | `rollbackKeepsThePreviousOutputWhenItCannotBePutBack` |
| failure | rollback removes the render, restore fails, retry must not delete a new file | `retryAfterAFailedRestoreKeepsAFileCreatedSince` |
| caller, batch | every failed target as `trk-<id>: <reason>` with its backup path | `batchRollbackFailuresNameEveryPreservedTake` |
| caller, queued bounce | rollback reason reaches the job error, backup named | `queuedBounceRollbackReportsThePreservedOutput` |
| exhaustion | none: one output file per bounce, no pool, quota or capacity on this path | n/a |
| reconfiguration | none: no setting, device or rate is read by install/commit/rollback/discard | n/a |
| audio thread | the lifecycle is file I/O on the UI thread (and the job's value object); no code that runs per period was touched - `processNextBuffer`, play handles and mixer channels are untouched | `git diff` scope |
| platforms | `QFile::remove` on a non-empty directory and `QFile::rename` from a missing source fail on Linux, macOS and Windows; the tests use no POSIX-only call and no `QSKIP` | both new test files |

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-421.r3/logs`.

Red / green proof of the product fix. `fix.patch` is the reverse of this round's product change
(fixed -> old semantics over `src/core/BounceOutputs.cpp`, `src/core/BatchFreeze.cpp`,
`src/core/RenderQueueBounce.cpp`, generated with `difflib.unified_diff` between the fixed files and
their reverted copies); applying it leaves a tree that still compiles, so the tests run rather than
failing to build. A literal `git diff -R` would also delete the new file and its API, and the tests
would not compile at all, which proves less.

| # | Command | Exit | Log |
|---|---|---|---|
| 1 | `git apply logs/fix.patch` (product change reverted) | 0 | `20-revert.log` |
| 2 | `cmake --build build --target zene BounceInPlaceTest BounceOutputsTest BatchFreezeTest ControlRenderJobTest -j4` | 0 | `21-build-red.log` |
| 3 | `ctest -R '^(BounceInPlaceTest\|BounceOutputsTest\|BatchFreezeTest\|ControlRenderJobTest)$' --output-on-failure` (RED) | 8 | `22-ctest-red.log` |
| 4 | `git apply -R logs/fix.patch` (fix back; `diff -q` against the saved copies, `SAME=0`) | 0 | `23-restore.log` |
| 5 | `cmake --build build --target zene BounceInPlaceTest BounceOutputsTest BatchFreezeTest ControlRenderJobTest -j4` | 0 | `24-build-green.log` |
| 6 | `ctest -R '^(BounceInPlaceTest\|BounceOutputsTest\|BatchFreezeTest\|ControlRenderJobTest)$' --output-on-failure` (GREEN) | 0 | `25-ctest-green.log` |
| 7 | `python3 .../feature_check.py <worktree>` | 0 | `26-feature-check.log` |

Step 3's output (2 of 4 failed; the two files that hold the new regressions):

```
1/4 Test #36: BounceInPlaceTest ................***Failed    0.78 sec
2/4 Test #37: BounceOutputsTest ................***Failed    0.04 sec
3/4 Test #42: ControlRenderJobTest .............   Passed    6.06 sec
4/4 Test #43: BatchFreezeTest ..................   Passed    4.53 sec
50% tests passed, 2 tests failed out of 4

FAIL!  : BounceInPlaceTest::retryAfterAFailedRestoreKeepsAFileCreatedSince() '!prepared.installed' returned FALSE. (the render was removed, so the rollback must not claim it is installed)
FAIL!  : BounceOutputsTest::batchRollbackFailuresNameEveryPreservedTake() 'error.contains(QStringLiteral("trk-3: "))' returned FALSE. (could not install the completed render)
FAIL!  : BounceOutputsTest::queuedBounceRollbackReportsThePreservedOutput() 'reason.contains(prepared.outputPath)' returned FALSE. ()
```

Step 6: `100% tests passed out of 4`, with `BounceInPlaceTest`, `BounceOutputsTest`, `BatchFreezeTest`
and `ControlRenderJobTest` all `Passed`.

Step 7's table:

```
feature-check kads-new-p14-421 (base 3436a808b, 15 changed files; logs in .../build/feature-check)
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

The first gate run of this round (`13-feature-check.log`, EXIT=1) failed three rows and is kept as
the record of why the layout changed: `all-sources-reproduce` and `fork-sources` because the new file
was still untracked when the recipe ran `git ls-files`, and `file-length`
(`tests/src/core/BatchFreezeTest.cpp (507); tests/src/core/ControlRenderJobTest.cpp (547)`), which is
what moved the two caller tests into `tests/src/core/BounceOutputsTest.cpp` and left those two files
as they were at the previous commit.

## Self-check

1. **The regression test fails with the product change reverted and passes with it.** Steps 1-6
   above: reverted, build 0 and `ctest` **8** with the three assertion failures quoted; restored,
   build 0 and `ctest` **0**, 4/4 passed. The reverted tree compiles because the patch reverts
   behaviour, not the moved file or the new API (see the note above the table).
2. **The test is deterministic.** No wall-clock timing, sleep, thread, child process or random value.
   The two failure states are made with the filesystem: a non-empty directory at the destination
   (`QFile::remove` refuses it, `QFile::rename` onto it fails, on Linux, macOS and Windows alike) and
   a preserved take that is not at the path the value object names. No seam was added to product
   code; the `BatchFreezeJob` is assembled in the test from the public struct.
3. **Cause and complete; every caller and sibling checked.** The lifecycle now owns its state
   (`src/core/BounceOutputs.cpp:120-136`) instead of leaving `installed` set after the render is gone,
   refuses to overwrite a destination that is not ours (`:47-66`), and both production callers pass a
   sink and append the reason (`src/core/BatchFreeze.cpp:107,400`,
   `src/core/RenderQueueBounce.cpp:246-253,271`). The queued bounce operates on `job.bounce`, so the
   retained path outlives the finalisation copy. `MixerBusFreeze` and `renderTracks` install and
   commit only, so the signature change does not reach them beyond passing their error sink.
4. **No collateral damage.** With a successful restore the messages are exactly what they were
   (`failedInstallPutsThePreviousOutputBack` pins `could not install the completed render`), commit
   and discard are unchanged, nothing about the save format, project files, schemas or the command
   table changed, and no limit or check was added that another caller could exceed. The new tests
   select no `SKIP` and touch no global state: the `BatchFreeze` job is a local value.
5. **Verdict evidence (REAL, not ALREADY-FIXED/FALSE-POSITIVE).** The round-2 head still had all three
   defects, quoted in the first section: `76952c37d7:src/core/BatchFreeze.cpp:100-103`,
   `76952c37d7:src/core/RenderQueueBounce.cpp:93-97` and
   `76952c37d7:src/core/BounceInPlace.cpp:484-492`; the original base had the same shape at
   `79a9600e17^:src/core/BounceInPlace.cpp:441-448` and `:462-470`.

Also:

- **Realtime / undo / commands.** Nothing new runs per period: the changed code is file I/O called
  from the UI thread (`BatchFreeze::applyAll`, `RenderQueue::applyFinishedBounce`) and from the
  synchronous `renderTracks`. No control command was added or altered, so the ControlCommandsSnapshot
  canary is untouched. The batch freeze still records ONE merged journal step; the rollback runs
  after the undo of that edit, exactly as before. The queued bounce still undoes its own edit before
  touching files.
- **Unverified.** TSan does not run on this box, so the concurrency argument is by design: the
  prepared value and the two file names are only touched on the UI thread; the worker thread only
  reads a copy to finish the render.

## Other findings

- `src/core/ClipConsolidate.cpp:105-129` (`installWav`) has the same class of defect: the restore at
  `:122` ignores its result and the backup name is a local that goes out of scope, so a failed restore
  leaves the previous clip file under `<path>.backup.<uuid>` with nothing naming it. Different file,
  different command; not changed here.
- `commitPreparedOutput` (`src/core/BounceOutputs.cpp:111-118`) ignores a failed `QFile::remove` of the
  backup. That only leaves a stray backup after a successful commit - no data is lost and no path is
  forgotten - so it is out of scope.
- `tests/src/core/BatchFreezeTest.cpp` and `tests/src/core/ControlRenderJobTest.cpp` are within ~50
  code lines of the 500-line ratchet, which is why this round's caller tests live in their own file.
