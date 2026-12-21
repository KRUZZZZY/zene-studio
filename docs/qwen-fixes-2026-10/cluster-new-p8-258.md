FIXED

Cluster new-p8-258: failed embedded-media extraction omitted from the read loss count.

## Verdict and evidence

REAL, fixed. The reader already computed the right per-media verdict and then threw it away when counting clips:

- `src/core/AafImportRead.cpp:126-150` (`resolveEssence`): embedded essence with extraction requested sets
  `entry->missing = entry->path.isEmpty()` (:135), so a failed extraction is `missing=true` with an empty
  path; embedded essence on a dry run returns early with `missing=false` (:138, "it would be extracted, so
  it is not missing"); external essence sets `missing = path.isEmpty()` (:149), including the
  undecodable-format case where the path is cleared first (:140-148).
- `include/AafImport.h:177-179` defines `AafMedia::missing` exactly that way, and `:228` defines
  `AafLossReport::missingMediaClips` as "clips whose source file is missing (not built)".
- Old `readSource` (`src/core/AafImportRead.cpp`, pre-fix :209) counted a clip only when
  `sourcePath.isEmpty() && !essenceFile->is_embedded`, so every failed embedded extraction was excluded
  while `model.missingMedia()` (`src/core/AafImportModel.cpp:51-60`, which reads `entry.missing`) listed it.
  The two halves of the same `interchange.aaf_read`/`aaf_import` reply (`src/core/ControlCommandsAafImport.cpp:174`
  `missing_media` list vs `loss.missing_media_clips` via `AafImportModel.cpp:93`) disagreed.

Fix (only `src/core/AafImportRead.cpp`): carry the flag beside the path map. `Walk` gains
`essenceMissing` (`:114`, essence pointer -> bool), `readMedia` inserts `entry.missing` next to
`entry.path` (:164-165), and `readSource` counts by that flag (:216-218) instead of by embeddedness,
with the old `!is_embedded` rule kept only as the fallback for an essence `readMedia` never listed
(none in a composed read: `readComposition` calls `readMedia` before the tracks).

Siblings checked and left consistent, unchanged:

- `src/core/AafImportModel.cpp:56` `missingMedia()` already keyed on `entry.missing` - now the loss
  count agrees with it instead of contradicting it.
- `src/core/AafImportBuild.cpp:120-123` (builder) counts `clip.sourcePath.isEmpty()`; on the import
  path extraction is always requested (`ControlCommandsAafImport.cpp:196`), so failed embedded media
  was already counted there as `skipped_missing_media` - the read loss report now matches it.
- Dry-run semantics preserved: embedded essence with no extraction requested has `missing=false`, so
  `interchange.aaf_read` still reports 0 for it (covered by the dry-run block of the regression test).

## Regression test

`tests/src/core/AafImportOverflowTest.cpp:139` `failedEmbeddedExtractionCountsAsMissingMediaClips`
(the test was first placed in `AafImportTest.cpp`; `feature_check` file-length flagged that file at
535 code lines against the 500 ratchet - `gates-1.log` EXIT=1 - so it moved to `AafImportOverflowTest.cpp`,
whose header (`:7-9`) exists for exactly this spill-over reason: "Kept apart from AafImportTest so that
file stays inside the new-file cap". `AafImportTest.cpp` is byte-identical to base again.)

It reads the LibAAF fixture `tests/data/aaf/PR_WAV_Internal.aaf` (1 embedded essence, 1 clip) three ways
through the public `readAaf()` API:

1. Failure: `extract=true` with `extractDir` under an existing regular file
   (`m_dir/extract-blocker/media`), so `QDir::mkpath` fails deterministically and nothing is extracted.
   Asserts the precondition itself (`media.embedded`, `media.missing`, empty path, empty clip
   `sourcePath`), then `missingMediaClips == 1`, its JSON `missing_media_clips == 1`, and
   `missingMedia().size() == 1`.
2. Dry run (`extract=false`): embedded media not missing, empty `sourcePath`, count 0.
3. Success (`extract=true`, real directory): not missing, non-empty `sourcePath`, count 0.

## Commands and exit codes

Log folder `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-258.r1/logs`. All commands unpiped;
`EXIT=` is the command's own exit code printed by the shell.

First placement (superseded by the move above, same assertions):

- `cmake --build build --target AafImportTest -j4 > .../logs/build-1.log 2>&1` -> EXIT=0
- `ctest -R AafImportTest --output-on-failure > .../logs/test-1.log 2>&1` (from `build/tests`) -> EXIT=8
  (`Actual (failedLoss.missingMediaClips): 0, Expected (1)` - bug reproduced)
- `python3 .../feature_check.py <worktree> > .../logs/gates-1.log 2>&1` -> EXIT=1
  (`FAIL file-length NEW: new file over 500 lines: tests/src/core/AafImportTest.cpp (535)`)

Final placement (procedure 4b, product change in `.../logs/fix.patch`):

- `cmake --build build --target AafImportTest AafImportOverflowTest -j4 > .../logs/build-6.log 2>&1` -> EXIT=0
- `ctest -R AafImportOverflowTest --output-on-failure > .../logs/test-6.log 2>&1` (from `build/tests`) -> EXIT=0
- `git diff -- src/core/AafImportRead.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` -> EXIT=0
- `cmake --build build --target AafImportOverflowTest -j4 > .../logs/build-7.log 2>&1` -> EXIT=0
- `ctest -R AafImportOverflowTest --output-on-failure > .../logs/test-7.log 2>&1` -> EXIT=8
  (`FAIL! failedEmbeddedExtractionCountsAsMissingMediaClips() Actual 0 Expected 1 Loc: AafImportOverflowTest.cpp:162`,
  Totals: 5 passed, 1 failed)
- `git apply .../logs/fix.patch` -> EXIT=0
- `cmake --build build --target AafImportTest AafImportOverflowTest AafImportMenuTest zene -j4 > .../logs/build-8.log 2>&1` -> EXIT=0
- `ctest -R AafImport --output-on-failure > .../logs/test-8.log 2>&1` -> EXIT=0 (3/3 passed:
  AafImportTest, AafImportOverflowTest, AafImportMenuTest)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-258 > .../logs/gates-2.log 2>&1` -> EXIT=0
  (all 8 rows PASS, including complexity and file-length "no new item in your files")

## Self-check

- "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."
  Reverted (`git apply -R fix.patch`, rebuild EXIT=0): `ctest -R AafImportOverflowTest` EXIT=8,
  `Actual (failedLoss.missingMediaClips): 0, Expected (1)` at `AafImportOverflowTest.cpp:162`
  (`test-7.log`). Restored (`git apply fix.patch`, rebuild EXIT=0): same command EXIT=0 (`test-6.log`),
  and the full family `ctest -R AafImport` EXIT=0, 3/3 (`test-8.log`).
- "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."
  No sleeps, clocks or threads. The seam is the filesystem: `extractDir` set under an existing regular
  file inside the test's `QTemporaryDir`, so `resolveEssence`'s `QDir().mkpath` fails the same way on
  every run; the test asserts that precondition (`media.missing == true`, empty path) before asserting
  the count, so a setup that stopped failing extraction would fail loudly instead of passing vacuously.
  Input is the fixed binary fixture `PR_WAV_Internal.aaf`. LibAAF is present in this build
  (`LIBAAF_FOUND=1` in `build/CMakeCache.txt`); on a build without LibAAF headers the test body is
  compiled out by the same `#if __has_include(<libaaf.h>)` guard the sibling fixture tests use, and no
  QSKIP token was added.
- "The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays consistent."
  Cause: `readSource` re-derived missingness from `is_embedded` instead of the `AafMedia::missing`
  flag `resolveEssence` had already computed. The fix makes the flag the single source of truth via an
  essence-pointer map populated in `readMedia` (the only producer) and consumed in `readSource` (the
  only counting site for the read loss report - confirmed by searching `missingMediaClips` tree-wide:
  declaration `include/AafImport.h:228`, JSON `src/core/AafImportModel.cpp:93`, builder report
  `src/core/AafImportBuild.cpp:122`/`include/AafImport.h:265` are separate counters). Siblings verified:
  `AafModel::missingMedia()` (`AafImportModel.cpp:56`) already used the flag and now agrees with the
  count; the builder (`AafImportBuild.cpp:120`) already counted empty `sourcePath` on the always-extract
  import path and is unchanged; the three pre-existing `Walk{...}` aggregate constructions (product
  `readAaf`, tests) compile unchanged because the new field is last with a default-constructed hash.
  All four essence cases behave per the header contract: external missing/undecodable counts (unchanged),
  external found does not (unchanged), embedded extraction failed now counts (the fix), embedded dry run
  still does not (guarded by the test's dry-run block), embedded extraction succeeded does not (guarded
  by the test's success block).
- "No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit other callers that legitimately exceed it."
  No saved-data format, model field, command, or wire shape changed - only an internal walk map and one
  counting condition in the AAF reader, so previously saved projects and previously readable AAFs read
  identically except that `loss.missing_media_clips` now also counts failed embedded extractions (the
  reported bug). No limit or check was added. `zene` rebuilt clean (build-8 EXIT=0) and the whole AAF
  test family passes (test-8 EXIT=0, 3/3), including the dry-run fixture test that asserts embedded
  media is not missing on a dry run. Nothing added runs on the audio thread (import/read path only, no
  allocation/lock/signal changes in render code) and no control command was added, so the
  ControlCommandsSnapshot canary is untouched (diff is 2 files: `src/core/AafImportRead.cpp`,
  `tests/src/core/AafImportOverflowTest.cpp`; both already registered in `tests/fork-sources.txt`).
- "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."
  Not applicable - verdict is FIXED (bug REAL). It was reproduced before the fix: with extraction forced
  to fail, `media.missing` was true and the clip's `sourcePath` empty, yet `missingMediaClips` stayed 0
  (`test-1.log` EXIT=8 and `test-7.log` EXIT=8).
