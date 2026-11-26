FIXED

# Cluster new-p14-421: a restore that fails no longer loses the previous output

Verdict: **FIXED**. The reported branch was real: after a failed install the code put the preserved
previous output back with `QFile::rename()` and ignored whether that worked, then cleared
`backupPath` and `replacedPrevious` anyway. The same shape sat in the sibling rollback. Both now go
through one `restorePreviousOutput()` that clears that state only when the file is really back, and
`rollbackPreparedOutput()` reports the outcome and stays retryable.

## The code, before and after

Before this commit, `src/core/BounceInPlace.cpp` (`79a9600e17^`, base `3436a808b`) had:

- `:441-448` - the install failure branch:

  ```cpp
  if (!QFile::rename(prepared->stagedPath, prepared->outputPath))
  {
      if (prepared->replacedPrevious) { QFile::rename(prepared->backupPath, prepared->outputPath); }
      prepared->replacedPrevious = false;
      prepared->backupPath.clear();
      *error = QStringLiteral("could not install the completed render");
      return false;
  }
  ```

  The restore's return value is discarded, and the two fields that name the preserved file are
  cleared unconditionally. When the rename fails the previous take is left under
  `<out>.backup.<uuid>` and the only record of that name is gone.

- `:462-470` - `rollbackPreparedOutput()`, the sibling that undoes an install, with the identical
  shape: `if (prepared->replacedPrevious) { QFile::rename(...); }` then
  `backupPath.clear(); replacedPrevious = false; installed = false;`, returning `void`.

After (`5afcd9bce9`):

- `src/core/BounceInPlace.cpp:183-203` - one helper, `restorePreviousOutput()`: it returns true when
  there is nothing to restore, clears `replacedPrevious`/`backupPath` only when the rename
  succeeded, and on failure leaves both intact and writes `the previous output is still at '<path>'`
  into the caller's error string.
- `src/core/BounceInPlace.cpp:463-470` - the install branch calls it and appends its message, so a
  failed restore is reported as
  `could not install the completed render; the previous output is still at '<path>'`. With a
  successful restore the message is unchanged (`:465`), which the second new test pins.
- `src/core/BounceInPlace.cpp:484-493` - `rollbackPreparedOutput()` calls the same helper, returns
  false on a failed restore, and keeps `installed` set so the same call can be made again once the
  destination takes the file. On success it behaves exactly as before.
- `include/BounceInPlace.h:159-163` - the declaration: `static bool rollbackPreparedOutput(PreparedRender* prepared, QString* error = nullptr)`.
  The default argument keeps both existing call sites source-identical.

`commitPreparedOutput()` (`:475-482`) and `discardPreparedRender()` (`:495-501`) are untouched: a
commit still drops the backup, and a discard still removes the scratch tree and the staged file but
never `backupPath`, so the retained name survives the failure path.

## Callers and siblings checked

- `src/core/BatchFreeze.cpp:102` - `rollbackPreparedOutput(&target.prepared)` (`rollbackOutputs`);
  `:110` - `installPreparedOutput(&target.prepared, error)`. The install error is what the job
  reports, and it now names the preserved file. The job keeps `target.prepared`, so the retained
  `backupPath`/`replacedPrevious` stay reachable.
- `src/core/RenderQueueBounce.cpp:96` - `rollbackPreparedOutput(prepared)` (`rollbackBounceEdit`);
  `:258` - `installPreparedOutput(prepared, error)` before `applyBounceModel`, whose failure path is
  `:266`. `job.bounce` keeps the value object.
- `src/core/MixerBusFreeze.cpp:335` - `installPreparedOutput(&prepared, &error)`, then commit and
  discard at `:337-338`.
- `src/core/BounceInPlace.cpp:512` - `installPreparedOutput(&prepared, &error)` inside
  `renderTracks`, then commit and discard.
- Nothing else reads `backupPath` or `replacedPrevious` (grep in the worktree: only
  `BounceInPlace.cpp` and the struct's declaration in `include/BounceInPlace.h:108,118`).
- Both `rollbackPreparedOutput` callers ignore the new bool deliberately: they are finishing an
  already-failed job, and the recovery handle is the retained state plus the install message. No
  caller needed a signature change because of the defaulted `error` argument.

## Regression tests

`tests/src/core/BounceInPlaceTest.cpp` (fork-NEW, so no ledger entry; already registered in
`tests/CMakeLists.txt:151`):

- `rollbackKeepsThePreviousOutputWhenItCannotBePutBack()` (`:245`) - the finding's case. It renders
  an install over an existing `previous output`, blocks the destination with a NON-EMPTY DIRECTORY
  (`rename(2)` refuses to replace a non-empty directory with a file on Linux, macOS and Windows), so
  the restore fails deterministically with no second process, no thread and no timing; then asserts
  the backup path and the replacement flag survived and that the preserved bytes are still at
  `backupPath`; unblocks the destination and calls the rollback again, which now puts the previous
  output back and clears the state. Without the fix the first assertion fails because the path was
  cleared (`15-ctest-red-final.log`: `'!prepared.backupPath.isEmpty()' returned FALSE`).
- `failedInstallPutsThePreviousOutputBack()` (`:214`) - the collateral guard for the install branch:
  a missing staged file makes the install rename fail, the restore works, and the test pins the
  unchanged error text, the restored bytes, the cleared state and the absence of a leftover
  `install.wav.backup.*`. This one passes before and after the fix by design.

### Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | install over an existing output succeeds, commit drops the backup | `successfulBounceReplacesAnExistingDestination` (existing) |
| failure | install rename fails, restore succeeds | `failedInstallPutsThePreviousOutputBack` (new) |
| failure | restore fails | `rollbackKeepsThePreviousOutputWhenItCannotBePutBack` (new) |
| exhaustion | none: the install path has no pool, quota or capacity to exhaust; one file per bounce | n/a |
| reconfiguration | none: no setting, device or rate is read by install/rollback/commit | n/a |
| audio thread | install/rollback/commit are UI- or worker-thread file operations; the change adds one `QFile::rename` decision and one `QString` on those threads and touches no code that runs per period (`processNextBuffer`, play handles, mixer channels unchanged) | `git diff` above; rt-safety scope files untouched |
| platforms | `QFile::rename` from a missing source and onto an existing non-empty directory fails on Linux, macOS and Windows; the tests use no POSIX-only call and no `QSKIP` | both new tests |

### Why the install branch's failed-restore is not driven from a test

On POSIX the first rename (destination to backup) and the third (backup to destination) need exactly
the same permissions on the same directory, and the middle rename's failure leaves the target name
free, so no in-process filesystem state can make the third fail while the first succeeded. Reaching
it needs another process to take the destination between the two renames, which cannot be done
deterministically without sleeps or a fault-injection seam in product code; a seam is the larger
change and was not added. The failure logic the branch executes is the shared
`restorePreviousOutput()` (`:189`), which the rollback test above drives directly, and the branch's
own success behaviour is pinned by `failedInstallPutsThePreviousOutputBack`.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-421.r1/logs`.

| # | Command | Exit |
|---|---|---|
| 1 | `cmake --build build --target BounceInPlaceTest -j4` (new test, no fix) | 0 |
| 2 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (RED, before any fix) | 8 |
| 3 | `cmake --build build --target zene BounceInPlaceTest -j4` (first fix) | 0 |
| 4 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (GREEN) | 0 |
| 5 | `git diff -- include/BounceInPlace.h src/core/BounceInPlace.cpp > logs/fix.patch` | 0 |
| 6 | `git apply -R logs/fix.patch` | 0 |
| 7 | `cmake --build build --target zene BounceInPlaceTest -j4` | 0 |
| 8 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (must fail) | 8 |
| 9 | `git apply logs/fix.patch` | 0 |
| 10 | `cmake --build build --target zene BounceInPlaceTest -j4` (re-applied) | 0 |
| 11 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (must pass) | 0 |
| 12 | `python3 .../feature_check.py <worktree>` (first run) | 1 |
| 13 | `bash tests/file-length-gate.sh --check` after compacting the helper (`20-file-length-check.log`) | 0 |
| 14 | `cmake --build build --target zene BounceInPlaceTest -j4` (compacted helper) | 0 |
| 15 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (compacted) | 0 |

Steps 5-11 were then repeated against the FINAL product code (the compaction changed the helper's
placement and message), with the patch regenerated from the pre-fix base `3436a808b`:

| # | Command | Exit | Log |
|---|---|---|---|
| 16 | `git diff 3436a808b -- include/BounceInPlace.h src/core/BounceInPlace.cpp > logs/fix.patch` | 0 | (`fix.patch`, 85 lines) |
| 17 | `git apply -R logs/fix.patch` | 0 | - |
| 18 | `cmake --build build --target zene BounceInPlaceTest -j4` | 0 | `14-build-red-final.log` |
| 19 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (must fail) | 8 | `15-ctest-red-final.log` |
| 20 | `git apply logs/fix.patch` | 0 | - |
| 21 | `cmake --build build --target zene BounceInPlaceTest -j4` | 0 | `16-build-green-final.log` |
| 22 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (must pass) | 0 | `17-ctest-green-final.log` |

Log 19 shows the failure the test exists for:

```
FAIL!  : BounceInPlaceTest::rollbackKeepsThePreviousOutputWhenItCannotBePutBack()
         '!prepared.backupPath.isEmpty()' returned FALSE. (the rollback forgot where the previous output went)
The following tests FAILED:
       36 - BounceInPlaceTest (Failed)
EXIT=8
```

The `ctest -R` family (`18-ctest-family-final.log`, EXIT=0, 10/10 passed): `BounceInPlaceTest`,
`ControlBounceSupportTest`, `ControlBounceRenderTest`, `ControlRenderJobTest`, `BatchFreezeTest`,
`RenderTaskLifecycleTest`, `RenderSourceGuardTest`, `FreezeRegionRepairTest`, `MixerBusFreezeTest`,
`RenderJobQueueTest`.

Gates, `19-feature-check-final.log` (`EXIT=0`):

```
feature-check kads-new-p14-421 (base 3436a808b, 4 changed files; logs in .../build/feature-check)
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
EXIT=0
```

The first gate run (`11-feature-check.log`, EXIT=1) failed one row:

```
  FAIL  file-length    NEW: new file over 500 lines: src/core/BounceInPlace.cpp (503)
```

The two product files are inherited, so `tests/upstream-modifications.txt` got one entry each
(`include/BounceInPlace.h`, `src/core/BounceInPlace.cpp`, cluster new-p14-421, with the reason); that
is the `no-upstream-regression` PASS above.

## Re-verification at the branch head (second session)

The fix was re-checked end to end at `3e7d24ee20` with the same commands, so the tables above are
not taken on trust. `fix.patch` was regenerated from the fix's own base, because the product change
is committed and `git diff` is empty now:

| # | Command | Exit | Log |
|---|---|---|---|
| 23 | `git diff 79a9600e17^ HEAD -- include/BounceInPlace.h src/core/BounceInPlace.cpp > logs/fix.patch` (85 lines; `git apply -R --check` = 0) | 0 | `fix.patch` |
| 24 | `cmake --build build --target zene BounceInPlaceTest -j4` (branch head, nothing reverted) | 0 | `01-build-green.log` |
| 25 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (GREEN at head) | 0 | `02-ctest-green.log` |
| 26 | `git apply -R logs/fix.patch` (product change removed) | 0 | `03-revert.log` |
| 27 | `cmake --build build --target zene BounceInPlaceTest -j4` | 0 | `04-build-red.log` |
| 28 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (RED, must fail) | 8 | `05-ctest-red.log` |
| 29 | `git apply logs/fix.patch` (product change restored) | 0 | `06-reapply.log` |
| 30 | `cmake --build build --target zene BounceInPlaceTest -j4` | 0 | `07-build-regreen.log` |
| 31 | `ctest -R '^BounceInPlaceTest$' --output-on-failure` (GREEN again) | 0 | `08-ctest-regreen.log` |
| 32 | `ctest -R 'Bounce' --output-on-failure` (family) | 0 | `14-ctest-bounce-family.log` |
| 33 | `python3 .../feature_check.py <worktree>` | 0 | `10-feature-check.log` |

Step 28's failure is the assertion the test exists for:

```
FAIL!  : BounceInPlaceTest::rollbackKeepsThePreviousOutputWhenItCannotBePutBack() '!prepared.backupPath.isEmpty()' returned FALSE. (the rollback forgot where the previous output went)
   Loc: [../../tests/src/core/BounceInPlaceTest.cpp(267)]
The following tests FAILED:
         36 - BounceInPlaceTest (Failed)
```

After step 29 `git status --porcelain` printed nothing, so the re-applied patch restored the product
files byte for byte. Step 32 ran `BounceInPlaceTest`, `ControlBounceSupportTest` and
`ControlBounceRenderTest`: `100% tests passed out of 3`.

A wider `ctest -R 'Bounce|Freeze'` (`09-ctest-family.log`, EXIT=8) reported two failures that belong
to this build tree, not to the branch:

- `MixerBusFreezeMenuTest` - `Not Run`: `build/tests/MixerBusFreezeMenuTest` does not exist in this
  tree (`ls` says `No such file or directory`), so ctest cannot run it.
- `ControlFreezeCommandsTranscript` - `Failed`: it stops before any bounce command with
  `no audible instrument in this build: the audibility checks cannot run`, and its own transcript
  shows why: `plugin.list {kind: instrument, loadable_only: true}` answered
  `{"count":0,"devices":[]}`, while the unfiltered list holds only the 10 LADSPA example effects.
  Run by hand the same script returns `EXIT=77` (`12-transcript-884-direct.log`), its own skip code
  for a fixture it cannot build. Nothing in that run reaches `bounce.*` or `freeze.*`, and the
  fixture loads no file this cluster changed, so the cause is the instrument plugins missing from
  this lane's build tree; `LMMS_PLUGIN_DIR` may not be set to work around it.

The pre-submit check's own first run (`00-submit-check.log`, EXIT=1) had one FAIL: `working tree
clean - ?? Testing/`, a stray `Testing/` left by an earlier ctest run started from the worktree root.
It was deleted (`rm -rf Testing`), not committed, and the second run is recorded at the end.

## Self-check

Answers to the pre-submit check's questions, in its order:

1. **The regression test fails with the product change reverted and passes with it.** Reverted
   (`git apply -R logs/fix.patch`, rebuilt, `15-ctest-red-final.log`): `EXIT=8`, with
   `FAIL! : BounceInPlaceTest::rollbackKeepsThePreviousOutputWhenItCannotBePutBack()
   '!prepared.backupPath.isEmpty()' returned FALSE.` Restored (`git apply logs/fix.patch`, rebuilt,
   `17-ctest-green-final.log`): `EXIT=0`, 13 passed. The earlier cycle against the pre-compaction
   fix shows the same pair (`2-ctest-bounceinplacetest-red.log` EXIT=8, `4-ctest-...-green.log`
   EXIT=0). The verdict REAL is the pre-fix code itself: `79a9600e17^:src/core/BounceInPlace.cpp`
   `:441-448` and `:462-470`, quoted above. The pair was reproduced once more at the branch head in
   the second session (`05-ctest-red.log` EXIT=8 with the same `Loc: [...BounceInPlaceTest.cpp(267)]`,
   `08-ctest-regreen.log` EXIT=0), see "Re-verification at the branch head".
2. **The test is deterministic.** It uses no wall-clock timing, no sleep, no thread and no random
   value. The restore failure is produced by the filesystem alone: a non-empty directory is placed
   at the destination, and `rename(2)` refuses to replace a non-empty directory with a file on
   Linux, macOS and Windows, so `QFile::rename(backupPath, outputPath)` fails on the first try and
   succeeds once the directory is removed (`QDir::removeRecursively`) for the retry leg. The
   install-side test forces its failure the same way, with a staged path that was never written. No
   test seam or injected clock was needed, and none was added to product code.
3. **The fix is at the cause and complete; every caller and sibling checked.** Both places that
   restored a preserved output (the failed install at `:463-470` and the rollback at `:484-493`)
   now call the single `restorePreviousOutput()` (`:189-203`); neither clears `backupPath`/
   `replacedPrevious` on failure any more. The callers (`BatchFreeze.cpp:102,110`,
   `RenderQueueBounce.cpp:96,258`, `MixerBusFreeze.cpp:335`, `BounceInPlace.cpp:512`) compile
   unchanged, keep the value object that holds the retained state, and pass the install's error on
   to their caller. `commitPreparedOutput` and `discardPreparedRender` are unchanged, so the
   retained backup is not deleted by a later commit or discard on any of those paths. The sibling
   `ClipConsolidate::installWav` (`src/core/ClipConsolidate.cpp:105-129`) was checked and has the
   same shape; it is a different function and command, so it is reported under Other findings
   instead of being changed here.
4. **No collateral damage.** With a successful restore the message is exactly
   `could not install the completed render`, the state is cleared and the return values are what
   they were (`failedInstallPutsThePreviousOutputBack`, which passes with and without the fix); a
   rollback that restores successfully behaves as before. Nothing in the save format, the project
   file, the schemas or the command table changed, so old projects load exactly as before. No limit
   or check was added: `rollbackPreparedOutput` keeps its `!installed` no-op guard, and its new
   return value is `true` in every case that used to be a silent success, so no caller that
   legitimately succeeds can see a failure.
5. **Verdict evidence (REAL, not ALREADY-FIXED/FALSE-POSITIVE).** The reported behaviour was still
   in the code at the base commit: the restore's result is discarded and the two fields are cleared
   unconditionally at `79a9600e17^:src/core/BounceInPlace.cpp:441-448`, with the same shape in the
   rollback at `:462-470`. `git log -S'QFile::rename(prepared->backupPath' --oneline -- src/core/BounceInPlace.cpp`
   (`21-history.log`, EXIT=0) lists exactly two commits: `f6498a18f3` (cluster 917, which introduced
   the backup/restore) and `79a9600e17` (this job's fix) - there was no earlier repair of the ignored
   result, which is why the verdict is REAL and not ALREADY-FIXED.

Also:

- **Realtime / undo / commands.** Nothing new runs per period; the change is file I/O on the
  caller's thread inside functions that already renamed files, and no code matching the realtime
  paths (`processNextBuffer`, play handles, mixer channels) was touched. No control command was
  added or altered, so the ControlCommandsSnapshot canary is untouched. No undo step is created,
  merged or reordered: the rollback is the same undo path as before, called from the same place.
- **Retry semantics.** A failed rollback deliberately leaves `installed` set (documented at
  `include/BounceInPlace.h:159-163`) so the identical call can be repeated; the second leg of the new
  test does exactly that.
- **Unverified.** TSan does not run on this box, so the concurrency argument is by design only: the
  new code touches no shared state - one caller-owned `PreparedRender` and two file names - so there
  is no new cross-thread access. The install branch's failed-restore combination is not exercised by
  a test (see "Why the install branch's failed-restore is not driven from a test"); the shared
  helper it calls is covered through the rollback path.

## Other findings

- `src/core/ClipConsolidate.cpp:105-129` (`installWav`), the same staged-install shape used by clip
  consolidation, has this class of defect too: `if (!backup.isEmpty()) { QFile::rename(backup, path); }`
  at `:122` ignores the restore's result, and the backup name is a local that goes out of scope, so a
  failed restore leaves the previous clip file under `<path>.backup.<uuid>` with nothing naming it.
  Out of scope for this cluster (different file, different command, needs its own test and ledger
  entry) and deliberately not changed here.
- `commitPreparedOutput` (`src/core/BounceInPlace.cpp:475-482`) ignores a failed `QFile::remove` of
  the backup. That only leaves a stray backup file behind after a successful commit - no data is
  lost and no path is forgotten - so it is not part of this finding.
