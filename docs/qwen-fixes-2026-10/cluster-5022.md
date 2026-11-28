FIXED

# Cluster 5022 - a failed stem export left a mixed set of files

## Verdict: REAL
`stem.job_result` (`writeResult`, src/core/ControlStemSupport.cpp, the loop that called `stemWriteWavFile` per stem) replaced
`drums.wav`, `bass.wav`, `other.wav`, `vocals.wav` one at a time. `stemWriteWavFile` (src/core/ControlStemWav.cpp) is atomic
per file (QSaveFile) but nothing made the four atomic together, so a failure on stem 3 or 4 left new files 1-2 next to old files 3-4.
Seen in this session: before the fix, both new failure tests found the old `drums.wav` overwritten (test-red.log, exit 8).

## Fix
- Commit 1 (behaviour-preserving): `writeResult` calls a new `stemWriteStemSet` (include/ControlStemSupport.h, src/core/ControlStemWav.cpp); it still wrote sequentially.
- Commit 2 (the fix, src/core/ControlStemWav.cpp): `stemWriteStemSet` first checks the whole set (no null stem, no directory in the way), stages all four as
  `<stem>.wav.staging`, and only when all four are complete publishes them by rename, keeping the old file as `<stem>.wav.previous` and restoring
  every earlier file if a rename fails. Staging/backup files are removed on every path.
- Siblings: `stemWriteWavFile` has one other caller (src/gui/StemSplitController.cpp, a single file, already atomic) - unchanged. The
  returned JSON (`bytes`, `sha256`) is still computed from the published files. No command added; no audio-thread code touched.
- Not covered by a test: the rollback branch after a failed rename (needs a rename failure that cannot be induced deterministically); only the pre-publish refusal and staging paths are exercised. Say so honestly.

## Tests (tests/src/core/ControlStemWavTest.cpp)
`aStemSetWritesFourFilesAndNoStagingFile`, `aFailedFourthStemLeavesTheEarlierGenerationWhole` (directory occupies `vocals.wav`),
`aMissingThirdStemLeavesTheEarlierGenerationWhole` (null third stem). No timing, no skips.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5022.r1/logs)
- RED (refactor commit, test present): `cmake --build build --target ControlStemWavTest -j4` EXIT=0 (build-red.log); `cd build/tests && ctest -R ControlStemWav --output-on-failure` EXIT=8 (test-red.log; 2 of 9 slots fail)
- GREEN: build `ControlStemWavTest zene` EXIT=0 (build-green.log); `ctest -R "ControlStemWav|ControlStemExport|StemExportTest|ControlStemCommands"` EXIT=0, 4 passed, ControlStemCommands skipped by its own pre-existing condition (test-green2.log)
- 4b: `git diff -- src/core/ControlStemWav.cpp > fix.patch && git apply -R fix.patch` EXIT=0; rebuild EXIT=0; ctest -R ControlStemWav EXIT=8 (test-4b-red.log); `git apply fix.patch` EXIT=0; rebuild EXIT=0; ctest EXIT=0 (test-4b-green.log)
- Gates: `python3 .../feature_check.py <worktree>` EXIT=0, RESULT: PASS, all 8 rows PASS (gates.log)

## Self-check
- Red/green: with src/core/ControlStemWav.cpp's fix reverted, `ctest -R ControlStemWav` EXIT=8 (test-4b-red.log); with it, EXIT=0 (test-4b-green.log).
- Deterministic: no timing or threads; the failures are induced by a directory occupying `vocals.wav` and by a null third stem; the files are in a QTemporaryDir.
- Complete: the only caller of the per-file loop (`writeResult`) now goes through `stemWriteStemSet`; the other `stemWriteWavFile` caller (src/gui/StemSplitController.cpp) writes one file and is unchanged. The result JSON still reads the published files.
- No collateral damage: no saved data or project format involved; success output is the same four files (aStemSetWritesFourFilesAndNoStagingFile; ControlStemExportVerb and ControlStemExportTest pass). New refusal (a directory named like a stem) previously failed too, only later.
- Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE.

## Other findings
- ControlStemCommands is Skipped locally (pre-existing; not investigated).

Delegation: Haiku was unavailable. DeepSeek ran the first RED build+test (confirmed failing slots; its logs landed in a sandbox-only path, so I reran RED myself to produce the logs). I wrote and ran everything else.
