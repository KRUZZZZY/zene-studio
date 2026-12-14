FIXED

# Cluster new-p18-3-port: revision restore reported I/O failures as "not found"

Port of the new-p18-3 fix (commit `9142a985d1` in the local object store, not
an ancestor of this branch) onto this branch. The product change is the same
split that commit made; the test file here additionally gains one
replacement-seam I/O case. Verified independently below (RED/GREEN/4b run
this session, not inherited from that commit).

## Verdict basis (REAL)

- Before the fix, the `project.restore_revision` handler returned
  `ControlErrorKind::NotFound` for *every* failure of
  `control::restoreProjectRevision()` (former `ControlCommandsProjectFiles.cpp:367-370`).
- That core call (`src/core/ProjectRevisions.cpp:412`) fails, with the
  revision present, for: an over-cap source/stage
  (`stageRestoreTarget`, `:223`), a zero-byte source/stage (`:181-183`,
  `:238-242`), a failed staging copy (`:186-189`), a refused rotation -
  over-cap live file, failed shift/keep copy, stale-cleanup failure
  (`:449-460`, via `rotateProjectRevision` `:323`), and a failed replace
  over the live file (`:463-466`). All of those were wire-reported as
  `not_found` (`ControlErrorKind::NotFound` = 1, `include/ControlRegistry.h:52-64`).
- The sibling `revisions.restore` already splits the same outcomes:
  unreadable/missing id -> `NotFound`, failed restore -> `Refused`
  (`src/core/ControlCommandsRevisions.cpp:594-607`), and its empty-revision
  case is asserted `Refused` in `RevisionTimelineTestParts2.h:89`. So the
  intended contract is: missing revision = NotFound, existing revision
  that could not be installed = Refused.

## Fix (at the cause, smallest)

- `src/core/ControlCommandsProjectFiles.cpp:318-321`: new
  `restoreFailureKind(bool revisionExisted)` - `Refused` if the revision
  slot existed, else `NotFound`. Message text unchanged, no signature
  change to `restoreProjectRevision`, no new command, schema untouched.
- `:372`: `revisionExisted` is read *before* the restore, because the
  restore's rotation shifts the slots, so a post-failure existence check
  could name a slot the rotation created.
- `:379`: the handler now fails with `restoreFailureKind(revisionExisted)`.

Callers/siblings checked (every caller of `restoreProjectRevision`):

- `ControlCommandsRevisions.cpp:196,231` (undo/redo halves): report through
  `recordActionRestoreFailure` with the reason string, never `NotFound`.
- `ControlRestoreSteps.cpp:97,121` (this handler's recorded undo/redo):
  same channel, no `NotFound` mapping.
- `RevisionTimeline.cpp:455` (`restoreTimelineRevision` for rotation ids):
  its caller `revisions.restore` maps apply failures to `Refused`
  (`ControlCommandsRevisions.cpp:603-607`) - already consistent.
- A missing slot with a pending `.restore` stage still classifies
  `NotFound`, matching the core, which returns "no revision" before it
  ever looks at a stage (`ProjectRevisions.cpp:423-428`); when the slot
  exists (the retry case) any failure is `Refused`.

No collateral damage: saved projects and `.revN` files are untouched
(file names/contents unchanged); an at-cap revision still restores
(existing `aRevisionExactlyAtTheCapStillRestores` passes, see family run);
a genuinely absent revision still returns `NotFound` (guard test below and
`RevisionTimelineTest::aFailedRestoreRecordsNoUndoStep` at
`RevisionTimelineTestParts2.h:169`). Nothing on the audio thread changed
(control handler only); undo recording is unchanged (step recorded only
after a successful restore, `:382`); no control command added
(`ControlCommandsSnapshot` passed).

## Regression tests

Added to `tests/src/core/ProjectRestoreMissingTargetTest.cpp` (existing
file, already registered; no new files, no skips, no timing/sleeps -
real files in a `QTemporaryDir`, the replacement failure uses the
existing `setRevisionReplacementFailureForTest` seam):

- `restoreOfAnAbsentRevisionIsNotFound` (`:371`) - guard: passes before
  and after.
- `restoreRefusedByTheRotationIsRefusedNotNotFound` (`:387`) - revision
  exists, live file is `MaxRevisionBytes + 1` (sparse via `QFile::resize`),
  rotation refused -> `Refused`, live size unchanged.
- `restoreOfAnEmptyRevisionIsRefusedNotNotFound` (`:408`) - zero-byte
  revision -> `Refused`, live bytes unchanged.
- `restoreWithFailingReplacementIsRefusedNotNotFound` (`:424`) - the
  replacement seam makes the install's rename step fail (I/O failure)
  -> `Refused`, live bytes unchanged. The seam is cleared immediately
  after the invoke, before any assertion.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p18-3-port.r2/logs)

All build/test commands unpiped, exit codes echoed by the shell itself.

| Step | Command | EXIT |
|---|---|---|
| RED build (tests only) | `cmake --build build --target ProjectRestoreMissingTargetTest -j4 > $L/build-1.log 2>&1` | 0 |
| RED run | `ctest -R '^ProjectRestoreMissingTargetTest$' --output-on-failure > $L/test-1.log 2>&1` (from `build/tests`) | 8 (3 FAIL: rotation-refused, empty (`Actual 1, Expected 5`), failing-replacement; guard passed; Totals 14 passed, 3 failed) |
| GREEN build | `cmake --build build --target zene ProjectRestoreMissingTargetTest -j4 > $L/build-2.log 2>&1` | 0 |
| GREEN run | `ctest -R '^ProjectRestoreMissingTargetTest$' --output-on-failure > $L/test-2.log 2>&1` | 0 |
| Family build (first try, wrong snapshot target name) | `cmake --build build --target RevisionTimelineTest ProjectRevisionRestoreStagingTest ReversibilityUndoTest ControlCommandsSnapshotTest -j4 > $L/build-3.log 2>&1` | 2 (`No rule to make target 'ControlCommandsSnapshotTest'` only; the three real targets built) |
| Family build | `cmake --build build --target zene RevisionTimelineTest ProjectRevisionRestoreStagingTest ReversibilityUndoTest RevisionRestoreCreatedFileUndoTest ProjectRestoreMissingTargetTest -j4 > $L/build-4.log 2>&1` | 0 |
| Family run | `ctest -R '^(RevisionTimelineTest\|ProjectRevisionRestoreStagingTest\|ReversibilityUndoTest\|RevisionRestoreCreatedFileUndoTest\|ProjectRestoreMissingTargetTest\|ControlCommandsSnapshot)$' --output-on-failure > $L/test-3.log 2>&1` | 0 (6/6 passed, incl. ControlCommandsSnapshot) |
| 4b save+revert fix | `git diff -- src/core/ControlCommandsProjectFiles.cpp > $L/fix.patch`; `git apply -R $L/fix.patch` | 0; 0 |
| 4b rebuild unfixed | `cmake --build build --target ProjectRestoreMissingTargetTest -j4 > $L/build-5-revert.log 2>&1` | 0 |
| 4b RED run | `ctest -R '^ProjectRestoreMissingTargetTest$' --output-on-failure > $L/test-4b-red.log 2>&1` | 8 (same 3 FAILs; Totals 14 passed, 3 failed) |
| 4b re-apply fix | `git apply $L/fix.patch` | 0 |
| 4b rebuild fixed | `cmake --build build --target zene ProjectRestoreMissingTargetTest -j4 > $L/build-6-fix.log 2>&1` | 0 |
| 4b GREEN run | `ctest -R '^ProjectRestoreMissingTargetTest$' --output-on-failure > $L/test-4b-green.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-1.log 2>&1` | 0 (all 8 rows PASS, RESULT: PASS) |

## Self-check

- **Test fails without the fix, passes with it.** RED `test-1.log`
  EXIT=8 and 4b-red `test-4b-red.log` EXIT=8 (3 FAILs, errorKind 1 vs
  expected `Refused` 5); GREEN `test-2.log` / `test-4b-green.log` EXIT=0.
  The 4b revert/re-apply used `fix.patch` saved from the product diff
  only (`src/core/ControlCommandsProjectFiles.cpp`), so the test alone
  does not carry the fix.
- **Deterministic.** No wall-clock, sleep or thread: fixed documents
  (`documentWith(n)`), a sparse resize to `MaxRevisionBytes + 1`, a
  zero-byte file, and the existing replacement-failure seam. No
  permission-based failure (which root would defeat) is used.
- **Fix at the cause; callers and siblings checked.** The classification
  lives in the one handler that mapped every failure to `NotFound`;
  all other `restoreProjectRevision` callers listed above already
  report refusals, and `revisions.restore` already splits
  NotFound/Refused the same way. No other caller changed behaviour.
- **No collateral damage.** Only the error *kind* of a failed
  `project.restore_revision` changed; the message text, the files on
  disk (live file, revision set, pending stage on failure), the
  undo/redo steps and the success result are byte-for-byte as before.
  Missing-revision behaviour is preserved by the guard test.
- **Realtime/undo/commands.** No audio-thread code touched; no new
  command (snapshot canary passes in the family run); undo still one
  step recorded only on success. Local TSan does not run on this box;
  no new threading or shared state was introduced (one `bool` read on
  the control thread), so there is no new race to reason about.
- **Verdict basis.** The verdict is FIXED (REAL), not ALREADY-FIXED or
  FALSE-POSITIVE, so no already-fixed citation is owed; the REAL basis is
  the former unconditional `NotFound` mapping versus the existing-revision
  failure paths cited under "Verdict basis" above.
- **Registration/gates.** No new product or test file; both changed
  files were already registered (`fork-sources` PASS in `gate-1.log`),
  no `tests/fork-sources.txt` / `upstream-modifications.txt` change
  needed. Complexity/file-length: no new items in changed files.

## Other findings

- `revisions.restore`'s read stage (`ControlCommandsRevisions.cpp:594-598`)
  still maps every `readRevisionBytes` failure to `NotFound`, including
  an over-cap or unreadable artefact. That is the pre-read its handler
  structure is built on (unknown/gone ids must be `NotFound`, and
  existing tests assert that), and it is outside this port's finding;
  noted here, not changed.
