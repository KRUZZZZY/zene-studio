FIXED

# new-p15-165-port: Git history output has no memory bound

## Verdict: REAL (ported onto 050/m0-train-83)
Before the fix, `runGit()` in `src/core/RevisionTimelineGit.cpp:120-145` called
`waitForFinished()` and only afterwards `readAllStandardOutput()`, so the whole
child output was buffered without bound. `entries()` asked `git log` for `%s`
(`src/core/RevisionTimelineGit.cpp:259` before this change), a commit's whole
first line, which has no length limit. The handler runs on the UI thread.
Measured on the RED run: a commit with a 1 MiB subject was listed with
`note is 1048576 chars` (`test-1-red.log`, failing assertion at
`tests/src/core/RevisionTimelineTestParts3.h:212`).

## Fix (`src/core/RevisionTimelineGit.cpp`)
- `collectOutput()` (`src/core/RevisionTimelineGit.cpp:124-153`) reads stdout
  while the child runs (`waitForReadyRead`) and kills it once more than
  `maxBytes` arrive or the shared deadline passes. The buffer is bounded while
  reading, not only after `waitForFinished()`. The existing single-deadline
  seam from cluster 5291 is preserved: the modeled finish wait is witnessed once
  with the remaining budget, so `RevisionTimelineGitTimeoutTest` still passes.
- `DefaultMaxOutputBytes` = 1 MiB (`src/core/RevisionTimelineGit.cpp:57-61`).
- `git log` format uses `%<(200,trunc)%s` (`src/core/RevisionTimelineGit.cpp:299-300`),
  so a subject is at most 200 columns; `parseGitLog` strips the padding spaces
  git adds (`src/core/RevisionTimelineGit.cpp:217-218`). Both bounds apply.
- `bytesOfCommit` passes `Bounds::MaxRevisionBytes + 1` for the `cat-file blob`
  child (`src/core/RevisionTimelineGit.cpp:350`), so a legitimate revision up to
  the existing 8 MiB cap still reads as before; `cat-file -s` and
  `--batch-check` use the default 1 MiB bound.
- No header or command change, no audio-thread code. `RevisionTimelineGit.cpp`
  is already registered in `tests/fork-sources.txt`.

## Test (`tests/src/core/RevisionTimelineTestParts3.h:190-214`)
`RevisionTimelineTest::anOversizedCommitSubjectIsListedWithABoundedNote`
(declared at `tests/src/core/RevisionTimelineTest.cpp:398-401`): a real repo,
1 MiB subject via `commit -F`, asserts one entry is listed, `in_repository` is
true, the note starts with the subject and is <= 512 chars. Deterministic: no
sleeps or wall-clock timing. The existing `Q_OS_UNIX` symlink slot
(`tests/src/core/RevisionTimelineTest.cpp:390-396`) and its test
(`tests/src/core/RevisionTimelineTestParts3.h:151-189`) from 050/m0-train-78
are retained unchanged alongside the new slot (union resolution).

## Test matrix
- Normal path: oversized subject listed with bounded note (new test); normal git
  history listing and restore (`RevisionTimelineTest::gitHistoryIsListedAndRestorable`).
- Failure path: silent non-zero child still bounded and reports no history
  (`RevisionTimelineGitTimeoutTest::aFailingChildIsBoundedTheSameWay`).
- Exhaustion path: startup spending the whole bound leaves 0 for the finish wait
  (`RevisionTimelineGitTimeoutTest::aChildThatSpentTheWholeBoundIsNotGivenASecondOne`);
  output over the byte cap kills the child (code path; not separately injected,
  same deterministic bound as the deadline seam).
- Reconfiguration path: seam cleared uses the machine's git
  (`RevisionTimelineGitTimeoutTest::withoutTheSeamTheMachineGitIsUsed`).
- Audio-thread constraints: none added; only the control/UI git helper changed.
- Supported-platform build: `QProcess::waitForReadyRead` is cross-platform;
  `%<(N,trunc)` needs git >= 1.8.3; Q_OS_UNIX symlink test retained.
- Not verified: Windows/macOS runtime behavior (Unix path was run); local TSan
  does not run on this box. Race reasoning: `collectOutput` is single-threaded
  on the caller's thread, no shared state added.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-165-port.r3/logs)
| step | command | EXIT |
|---|---|---|
| RED build (no fix, test present) | `cmake --build build --target RevisionTimelineTest -j4` > build-1-red.log | 0 |
| RED run | `ctest -R '^RevisionTimelineTest$' --output-on-failure` > test-1-red.log | 8 (new test FAILED; note 1048576 chars) |
| GREEN build | `cmake --build build --target zene RevisionTimelineTest RevisionTimelineGitTimeoutTest -j4` > build-2-green.log | 0 |
| GREEN run | `ctest -R '^RevisionTimeline' --output-on-failure` > test-2-green.log | 0 (2/2) |
| 4b reverse | `git diff -- src/core/RevisionTimelineGit.cpp > .../fix.patch && git apply -R .../fix.patch` | 0 |
| 4b build | `cmake --build build --target RevisionTimelineTest -j4` > build-3-revert.log | 0 |
| 4b run (fix reversed) | `ctest -R '^RevisionTimelineTest$' --output-on-failure` > test-4-revert-red.log | 8 (1 failed) |
| 4b reapply | `git apply .../fix.patch` | 0 |
| rebuild | `cmake --build build --target zene RevisionTimelineTest RevisionTimelineGitTimeoutTest -j4` > build-4-green2.log | 0 |
| GREEN run again | `ctest -R '^RevisionTimeline' --output-on-failure` > test-5-green2.log | 0 (2/2) |
| family build | `cmake --build build --target RevisionRestoreCreatedFileUndoTest RevisionsWorkflowTest -j4` > build-5-family.log | 0 |
| family run | `ctest -R '^(RevisionTimelineTest\|RevisionTimelineGitTimeoutTest\|RevisionRestoreCreatedFileUndoTest\|RevisionsWorkflowTest)$' --output-on-failure` > test-6-family.log | 0 (4/4) |
| gates | `python3 .../feature_check.py <worktree>` > gates-1.log | 0, RESULT: PASS |

## Other findings
- Pre-existing (unchanged here): if `cat-file -s` fails, `bytesOfCommit` treats
  the size as 0; an over-cap blob then fails with the generic "could not read"
  message rather than the cap message.

## Self-check
- ASK "regression test FAILS with product change reverted and PASSES with it":
  RED without fix `test-1-red.log` EXIT=8 (new test failed, `note is 1048576
  chars`); step-4b reversed patch `test-4-revert-red.log` EXIT=8; with fix
  re-applied `test-5-green2.log` EXIT=0 (2/2 tests passed).
- ASK "deterministic: no wall-clock timing, sleeps or races": the new test uses
  only a temporary git repository with a fixed 1 MiB message written to a file
  and asserts listing size/note bounds; no timers, sleeps or wall-clock
  assertions. The timeout sibling tests use the injected `RunHooks` seam
  (`RevisionTimelineGit.h:63-77`): modeled monotonic clock, stand-in git program
  and wait-budget witness, not real waits.
- ASK "fix at cause and complete; callers/siblings checked": `runGit()` now
  reads incrementally and passes `maxBytes` to `collectOutput`
  (`RevisionTimelineGit.cpp:126-183`); `entries()` uses the truncating format
  (`:299-300`); `bytesOfCommit` passes `MaxRevisionBytes + 1` so legitimate
  revisions up to the cap still read (`:350`); `cat-file -s` and batch-check use
  the default bound. Only these callers exist in the file; no header or command
  changed. `RevisionTimelineGitTimeoutTest` still passes (4/4 family run,
  `test-6-family.log` EXIT=0).
- ASK "no collateral damage; limits do not hit legitimate callers": existing
  project/revision data paths are untouched; `entries()` still lists up to
  `MaxGitEntries` commits and `bytesOfCommit` allows incumbent blobs up to
  `Bounds::MaxRevisionBytes`; existing `RevisionTimelineTest` cases all pass in
  `test-5-green2.log` and `test-6-family.log`. The 1 MiB output cap is well above
  the bounded ten-commit log and batch-check answers.
- ASK "ALREADY-FIXED/FALSE-POSITIVE evidence": not applicable; verdict is REAL
  and FIXED. Old `RevisionTimelineGit.cpp` lines 120-145 buffered full child
  output and old line 259 requested `%s` with no subject bound; RED log shows the
  unbounded 1048576-char note.
- Union resolution (round-2 checkpoint): symlink slot at
  `RevisionTimelineTest.cpp:390-396` and its test at
  `RevisionTimelineTestParts3.h:151-189` remain; oversized subject slot at
  `RevisionTimelineTest.cpp:398-401` and test at
  `RevisionTimelineTestParts3.h:190-214` added alongside.
- Gates PASS (gates-1.log EXIT=0); no registration files needed changing.
- `submit_check.py` exited 0 with RESULT: PASS (submit-1.log).
