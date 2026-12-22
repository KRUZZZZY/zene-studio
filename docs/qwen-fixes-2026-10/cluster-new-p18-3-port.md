FIXED

# Cluster new-p18-3-port: revision restore reported I/O failures as "not found"

Port of the new-p18-3 fix (commit `9142a985d1` in the local object store, not
an ancestor of this branch) onto this branch. The product change is the same
split that commit made; the test file here additionally gains one
replacement-seam I/O case. Verified independently below (RED/GREEN/4b run
this session, not inherited from that commit).

Round 2 (reviewer send-back): the `revisions.restore` pre-read that round 1
left in "Other findings" - it mapped every `readRevisionBytes` failure to
`NotFound`, including a present-but-over-cap or unreadable artefact - is now
fixed the same way, by threading an artefact-present classification out of
`readRevisionBytes`. The round-1 `project.restore_revision` fix is kept
unchanged. Details under "Round 2" below; the "Other findings" entry that
called this out as untouched is superseded there.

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

### Round 2: the sibling `revisions.restore` (and `revisions.compare`) pre-read

- `include/RevisionTimeline.h:149-156`: `readRevisionBytes` gains an optional
  trailing `bool* artefactPresent = nullptr` out-param; existing callers
  (e.g. `readRestorableBytes`, the direct test call) compile unchanged.
- `src/core/RevisionTimeline.cpp:423-451`: `readRevisionBytes` clears it on
  entry, leaves it false when `resolveSlot` fails (`:434-438`) or when git
  bytes cannot be read (`:442`), sets it true on a successful git read
  (`:443`), and otherwise forwards it to `readFileBytes` (`:451`).
- `src/core/RevisionTimeline.cpp:161-200` (`readFileBytes`): false only when
  `QFileInfo::exists()` is false (`:164-170`); true from the moment the path
  exists (`:173`), so present-but-not-regular (`:174-179`), over-cap
  (`:180-186`), open failure (`:188-192`) and read failure (`:193-198`, now
  checked via `file.error()`) all report present. A zero-byte regular file
  still reads successfully (present, empty), so the existing empty-revision
  refusal in `readRestorableBytes` is unchanged.
- `src/core/ControlCommandsRevisions.cpp:310-318`: new
  `revisionReadFailureKind(bool)` - `Refused` if present, else `NotFound`.
- `:610-615` (`revisions.restore`): the pre-read passes `&artefactPresent` and
  fails with `revisionReadFailureKind(artefactPresent)` instead of the former
  unconditional `NotFound` (former `:594-598`).
- `:367-380` (`revisions.compare`, the sibling reusing the same helper): both
  sides pass their own present flag and fail with the same kind; a missing id
  still resolves/absents to `NotFound`, an over-cap or directory artefact is
  now `Refused` there too, consistently.
- `readRestorableBytes` (the apply-stage read inside
  `restoreTimelineRevision`) deliberately keeps the defaulted out-param: its
  only caller chain already types apply failures as `Refused`
  (`ControlCommandsRevisions.cpp` apply stage), and the restore handler's
  pre-read above is what types the absent case `NotFound` before any write.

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

Round 2, in `tests/src/core/RevisionTimelineTestParts2.h` (declarations in
`RevisionTimelineTest.cpp:295-298`; no new files, no skips, real files in the
fixture's `QTemporaryDir`, sparse over-cap artefacts via `QFile::resize`):

- `anOverCapBackupRestoreIsRefusedNotNotFound` (`Parts2.h:105`) - own
  project, `.bak` sparse at `RevisionTimelineBounds::MaxRevisionBytes + 1`
  -> `Refused`, live bytes unchanged.
- `anOverCapRev0RestoreIsRefusedNotNotFound` (`Parts2.h:124`) - own
  project, `.rev0` sparse at `MaxRevisionBytes + 1`
  -> `Refused`, live bytes unchanged.
- `aBackupThatIsADirectoryRestoreIsRefusedNotNotFound` (`Parts2.h:142`) -
  a directory at the `.bak` path (exists, not regular)
  -> `Refused`, live bytes unchanged, directory still there.
- `aMissingRevisionRestoreIsStillNotFound` (`Parts2.h:158`) - guard: own
  project, `rev9` (unresolvable) and `autosave_prev` (gone; the fixture's
  recovery `.bak` is asserted absent) -> both `NotFound`, live unchanged.
  The pre-existing `refusalsAreTypedAndWriteNothing` slot asserts the same
  pair on the shared fixture (`Parts2.h:48-58`) and still passes.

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
| Round 2 RED build (tests only) | `cmake --build build --target RevisionTimelineTest -j4 > $L/build-7.log 2>&1` | 0 |
| Round 2 RED run | `ctest -R '^RevisionTimelineTest$' --output-on-failure > $L/test-4.log 2>&1` (from `build/tests`) | 8 (3 FAIL: over-cap backup, over-cap rev0, directory backup, each `Actual 1, Expected 5`; guard `aMissingRevisionRestoreIsStillNotFound` passed; Totals 37 passed, 3 failed) |
| Round 2 GREEN build | `cmake --build build --target zene RevisionTimelineTest -j4 > $L/build-8.log 2>&1` | 0 |
| Round 2 GREEN run | `ctest -R '^RevisionTimelineTest$' --output-on-failure > $L/test-5.log 2>&1` | 0 |
| Round 2 family build | `cmake --build build --target zene RevisionTimelineTest ProjectRestoreMissingTargetTest ProjectRevisionRestoreStagingTest ReversibilityUndoTest RevisionRestoreCreatedFileUndoTest -j4 > $L/build-9.log 2>&1` | 0 |
| Round 2 family run | `ctest -R '^(RevisionTimelineTest\|ProjectRestoreMissingTargetTest\|ProjectRevisionRestoreStagingTest\|ReversibilityUndoTest\|RevisionRestoreCreatedFileUndoTest\|ControlCommandsSnapshot)$' --output-on-failure > $L/test-6.log 2>&1` | 0 (6/6 passed, incl. ControlCommandsSnapshot) |
| Round 2 4b save+revert fix | `git diff -- include/RevisionTimeline.h src/core/RevisionTimeline.cpp src/core/ControlCommandsRevisions.cpp > $L/fix-round2.patch`; `git apply -R $L/fix-round2.patch` | 0; 0 (`DIFF_EXIT=0`, `APPLY_R_EXIT=0`) |
| Round 2 4b rebuild unfixed | `cmake --build build --target RevisionTimelineTest -j4 > $L/build-10-4b-revert.log 2>&1` | 0 |
| Round 2 4b RED run | `ctest -R '^RevisionTimelineTest$' --output-on-failure > $L/test-7-4b-red.log 2>&1` | 8 (same 3 FAILs; Totals 37 passed, 3 failed) |
| Round 2 4b re-apply fix | `git apply $L/fix-round2.patch` | 0 |
| Round 2 4b rebuild fixed | `cmake --build build --target zene RevisionTimelineTest -j4 > $L/build-11-4b-fix.log 2>&1` | 0 |
| Round 2 4b GREEN run | `ctest -R '^RevisionTimelineTest$' --output-on-failure > $L/test-8-4b-green.log 2>&1` | 0 |
| Round 2 Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-2.log 2>&1` | 0 (all 8 rows PASS, RESULT: PASS) |
| Round 2 Gates (after doc update) | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > $L/gate-3.log 2>&1` | 0 (all 8 rows PASS, RESULT: PASS) |

## Self-check

- **Test fails without the fix, passes with it.** Round 1: RED `test-1.log`
  EXIT=8 and 4b-red `test-4b-red.log` EXIT=8 (3 FAILs, errorKind 1 vs
  expected `Refused` 5); GREEN `test-2.log` / `test-4b-green.log` EXIT=0.
  The 4b revert/re-apply used `fix.patch` saved from the product diff
  only (`src/core/ControlCommandsProjectFiles.cpp`), so the test alone
  does not carry the fix. Round 2: RED `test-4.log` EXIT=8 (3 FAILs,
  `Actual 1, Expected 5`, Totals 37 passed / 3 failed; the new guard slot
  passed) and 4b-red `test-7-4b-red.log` EXIT=8 (same 3 FAILs, Totals
  37/3); GREEN `test-5.log` / `test-8-4b-green.log` EXIT=0. The round-2
  4b revert/re-apply used `fix-round2.patch` saved from the product diff
  only (`include/RevisionTimeline.h`, `src/core/RevisionTimeline.cpp`,
  `src/core/ControlCommandsRevisions.cpp`), tests untouched.
- **Deterministic.** No wall-clock, sleep or thread: fixed documents
  (`documentWith(n)`), a sparse resize to `MaxRevisionBytes + 1`, a
  zero-byte file, and the existing replacement-failure seam. No
  permission-based failure (which root would defeat) is used. Round 2
  adds a sparse over-cap `.bak`/`.rev0` and a directory at the `.bak`
  path - real artefacts named by the same paths the product uses.
- **Fix at the cause; callers and siblings checked.** Round 1: the
  classification lives in the one handler that mapped every failure to
  `NotFound`; all other `restoreProjectRevision` callers listed above
  already report refusals. Round 2: the classification is threaded out
  of `readRevisionBytes` itself (`RevisionTimeline.h:149-156`,
  `RevisionTimeline.cpp:161-200,423-451`), so every caller gets the same
  absent-vs-present split rather than re-deriving it from the path:
  `revisions.restore` (`ControlCommandsRevisions.cpp:610-615`, the
  send-back site) and its sibling `revisions.compare` (`:367-380`) use
  it via `revisionReadFailureKind` (`:310-318`); `readRestorableBytes`
  keeps the defaulted parameter and its existing `Refused` apply-stage
  typing. Every caller of `readRevisionBytes` was checked: compare,
  restore, `readRestorableBytes`, and the direct test call - no other
  caller changed behaviour for a missing id, which stays `NotFound`.
- **No collateral damage.** Only the error *kind* of a failed
  `project.restore_revision` changed; the message text, the files on
  disk (live file, revision set, pending stage on failure), the
  undo/redo steps and the success result are byte-for-byte as before.
  Missing-revision behaviour is preserved by the guard test. Round 2
  likewise changes only the error *kind* of a failed pre-read in
  `revisions.restore`/`revisions.compare` (plus the not-a-regular-file
  message, which no test asserted), nothing on disk, no undo step; a
  genuinely absent revision (`rev9`, gone `autosave_prev`) stays
  `NotFound` (`aMissingRevisionRestoreIsStillNotFound`), and an empty
  revision stays on its existing `Refused` path.
- **Realtime/undo/commands.** No audio-thread code touched; no new
  command (snapshot canary passes in the family run); undo still one
  step recorded only on success. Local TSan does not run on this box;
  no new threading or shared state was introduced (one `bool` read on
  the control thread), so there is no new race to reason about.
- **Sibling commands in the changed command file.** `revisions.restore`
  is the send-back site and is fixed (`ControlCommandsRevisions.cpp:610-615`:
  present-but-unreadable `Refused`, absent `NotFound`).
  `revisions.compare`, the other `readRevisionBytes` caller in the same
  file, uses the same helper on both sides (`:367-380`), so its typing
  stays consistent with restore; existing compare tests pass in the
  family run (`test-6.log`). `revisions.list` is not affected: it never
  calls `readRevisionBytes` (it calls `revisionTimelineState` /
  `listProjectRevisions` / `findRevision`), so the new defaulted
  out-param cannot change it; it still lists artefacts - over-cap ones
  without a hash, as before - and its tests pass unchanged.
- **Verdict basis.** The verdict is FIXED (REAL), not ALREADY-FIXED or
  FALSE-POSITIVE, so no already-fixed citation is owed; the REAL basis is
  the former unconditional `NotFound` mapping versus the existing-revision
  failure paths cited under "Verdict basis" above.
- **Registration/gates.** No new product or test file; every changed
  file was already registered (`fork-sources` PASS in `gate-1.log`
  round 1 and `gate-2.log` round 2, which also lists
  `include/RevisionTimeline.h`, `src/core/RevisionTimeline.cpp` and
  `src/core/ControlCommandsRevisions.cpp` in `tests/fork-sources.txt`),
  no `tests/fork-sources.txt` / `upstream-modifications.txt` change
  needed. Complexity/file-length: no new items in changed files
  (`gate-2.log`).

## Other findings

- Round 1 noted, here, that `revisions.restore`'s read stage (former
  `ControlCommandsRevisions.cpp:594-598`) still mapped every
  `readRevisionBytes` failure to `NotFound`, including an over-cap or
  unreadable artefact, and left it unchanged as outside the port's
  finding. **That entry is now resolved, not open:** round 2 threads the
  artefact-present classification out of `readRevisionBytes`
  (`RevisionTimeline.cpp:161-200,423-451`) and types that pre-read with
  it (`ControlCommandsRevisions.cpp:610-615`), with the sibling
  `revisions.compare` using the same helper (`:367-380`). Unknown/gone
  ids still assert `NotFound` in the existing and new guard slots.
  No other unrelated problem was noticed in this round.
