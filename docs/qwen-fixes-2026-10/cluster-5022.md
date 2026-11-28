FIXED

# Cluster 5022 - a failed stem export left a mixed set of files

## Verdict: REAL
`stem.job_result` (`writeResult`, src/core/ControlStemSupport.cpp) replaced `drums/bass/other/vocals.wav` one by one. `stemWriteWavFile`
(src/core/ControlStemWav.cpp:74) is atomic per file (QSaveFile) but nothing made the four atomic together, so a failure on stem 3 or 4 left
new early files beside old late ones. Round 1 fixed that with staging + publish, but used fixed names (`<stem>.wav.staging`, `.previous`),
removed any existing `.previous` and overwrote any `.staging`, and its roll-back could delete an untouched original when a backup rename failed.

## Round 2 fix (src/core/ControlStemWav.cpp, `stemWriteStemSet` and the helpers above it)
- Staging names and backup names come from `freeSibling()`: `<stem>.wav.staging` / `.previous`, then `-1`, `-2`... the first name that does not exist
  (a symlink counts as existing). `QFile::rename` never overwrites. So every file the export creates or removes is one it created itself;
  a user's file or directory with a look-alike name is never overwritten, removed or mistaken for a backup. The old unconditional `QFile::remove(.previous)` is gone.
- Each `Part` records what was really done (`staged`, `backedUp`, `published`). Roll-back removes a final file only if this export published it, and restores
  a backup only if this export made it (and only when the final name is free). A failed backup rename therefore cannot delete an untouched original.
  If a restore rename itself fails, the error names the kept backup.
- Staged files are removed only if this export wrote them (`staged`). Backups are removed only after the whole set is published.
- Test seam `control::StemSetFileOps` / `stemSetFileOpsForTest()` (include/ControlStemSupport.h) lets a test fail the Nth rename or write; null = real operation.
  The control handlers run on one thread; the seam is test-only, unsynchronised. No audio-thread code, no control command added.
- Siblings: `stemWriteWavFile`'s other caller (src/gui/StemSplitController.cpp) writes one file and is unchanged.

## Tests (tests/src/core/ControlStemWavTest.cpp; no timing, no threads, no skips)
Fixture: an earlier generation of all four stems, plus the user's decoys `drums.wav.staging`, `other.wav.staging`, `vocals.wav.previous` (files) and
`drums.wav.previous/` (a directory with a file).
- `aFailedStagedWriteKeepsTheEarlierGenerationAndTheUsersFiles` - 3rd staged write fails (injected).
- `aFailedBackupRenameKeepsTheOriginalAndTheUsersFiles` - 5th rename (3rd stem's backup) fails.
- `aFailedPublishRenameRestoresTheEarlierGeneration` - 6th rename (3rd stem's publish) fails after its backup.
- `aSuccessfulWriteLeavesFilesNamedLikeItsTemporariesAlone` - success; decoys intact, no leftover temporaries.
- From round 1: `aStemSetWritesFourFilesAndNoStagingFile`, `aFailedFourthStemLeavesTheEarlierGenerationWhole`, `aMissingThirdStemLeavesTheEarlierGenerationWhole`.
Each failure test checks the four old files byte for byte, the decoys, and the exact directory listing.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5022.r2/logs)
Branch commits this round: seam-only commit (round-1 algorithm routed through the seam, behaviour unchanged), then the fix + tests.
- RED (round-1 algorithm + new tests): `cmake --build build --target ControlStemWavTest -j4` EXIT=0 (build-1-red.log); `cd build/tests && ctest -R ControlStemWav --output-on-failure` EXIT=8 (test-1-red.log): 4 slots fail (the three failure cases and the success case, which round 1 refused with "cannot replace" because of the `.previous` directory); 9 pass.
- GREEN: build `ControlStemWavTest ControlStemExportTest StemExportTest zene` EXIT=0 (build-2-green.log); `ctest -R "ControlStemWav|ControlStemExport|StemExportTest"` EXIT=0, 4/4 passed (test-2-green.log).
- 4b: `git diff HEAD~1 HEAD -- src/core/ControlStemWav.cpp > fix.patch && git apply -R fix.patch` EXIT=0; build EXIT=0 (build-3-4b-red.log); `ctest -R ControlStemWav` EXIT=8 (test-3-4b-red.log);
  `git apply fix.patch` EXIT=0; build EXIT=0 (build-4-4b-green.log); ctest EXIT=0 (test-4-4b-green.log).
- Gates: `feature_check.py <worktree>` EXIT=0, RESULT: PASS, all 8 rows PASS (gates.log).
- The original mixed-generation regressions (`aFailedFourthStem...`, `aMissingThirdStem...`) were red against the sequential writer in round 1 (exit 8, round-1 logs) and are unchanged and green now.

## Self-check
- Red/green: with the fix reverted `ctest -R ControlStemWav` EXIT=8 (test-3-4b-red.log); with it EXIT=0 (test-4-4b-green.log).
- Deterministic: failures are injected through `StemSetFileOps` by operation count, or by a directory/null stem; files live in a QTemporaryDir; no sleeps, timing or threads.
- Complete: only caller of the set write is `writeResult`; the other WAV writer caller writes a single file. Staging, backup and roll-back share the Part flags. Not covered: a failure of the roll-back's own restore rename (the message path naming the kept backup) and a symlink decoy.
- No collateral damage: no project or saved-data format involved; success output is the same four files; the export no longer touches files it did not create. Races: a third party creating a staging/backup name between the existence check and the write is not guarded (rename itself never overwrites); the export runs on the single control thread. TSan not run (does not run on this box).
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.

## Other findings
- ControlStemCommands is Skipped locally by its own pre-existing condition (not investigated).

Delegation: Haiku was not used: every step was a small, dependent edit/build/test I had to read myself. No DeepSeek calls this round.
