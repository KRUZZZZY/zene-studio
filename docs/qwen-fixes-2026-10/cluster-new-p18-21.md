FIXED

# cluster new-p18-21 — recovery deleted unrecognised `.new` sidecars

## What the defect was, at the lane base and at this branch's tip

Lane base `2a7fd9f9`, branch tip before this commit `8e48d6bd35`. `DataFile::recoverPendingWrite()`
looked for `fileName + ".new"` (`src/core/DataFile.cpp:462` at `8e48d6bd35`) and removed it when
`isCompleteDocument()` said "not complete" and the reason was neither `oversized` nor `unreadable`:

```
src/core/DataFile.cpp:534 (at 8e48d6bd35):  else if( QFile::remove( pending ) )
```

Nothing checked that this program wrote the file. The three contents below all reach that branch because
each one fails `isCompleteDocument()` with an empty reason, so the branch deletes them:

- an empty `song.mmp.new` — `bytes.isEmpty()` returns false with no reason set (`DataFile.cpp:393-396`);
- `'<3 lyrics for the bridge'` — starts with `<`, does not parse, so it is refused as truncated plain XML
  (`DataFile.cpp:427-430`) with no reason set;
- a malformed `PK\x03\x04` header — `isContainer()` is true, `readDocumentContainer()` refuses the
  malformed content and reports it as *not unreadable* (`DataFile.cpp:409-419`), so the reason stays empty.

A complete foreign project at `song.mmp.new` was worse: it was **adopted** over the project.

## The fix

1. One program-owned naming seam: `DataFile::pendingWritePath(fileName)` returns
   `fileName + ".zene-new"` — declaration `include/DataFile.h:202`, definition
   `src/core/DataFile.cpp:149`.
2. `writeFile()` stages there instead of `fullName + ".new"`: `src/core/DataFile.cpp:1004`.
3. `recoverPendingWrite()` acts only on that name (`src/core/DataFile.cpp:495`): a complete staged save
   is adopted, an oversized or unreadable one is kept, a truncated one is discarded. A `<file>.new` is
   never adopted and never deleted — it is reported with both names so the user can recover it by hand
   (`src/core/DataFile.cpp:487-494`).
4. The sibling that reserves the save's temp name follows the same seam: the project hand off holds
   `DataFile::pendingWritePath(file)` (`src/core/ControlCommandsHandoff.cpp:137`), and keeps holding the
   bare `<copy>.new` so a pre-existing refusal does not change.
5. `docs/KNOWN-LIMITATIONS.md:2493-2516` (ARCH-4 S5) now states the owned name, the foreign-`.new` rule
   and that recovering a foreign sidecar is a manual rename.

## The five deletion assertions replaced by preservation proofs

Each was renamed after what it now proves. The proof is byte-identical survival of the sidecar, unchanged
bytes of the canonical project, and a report that names both files — not merely `QFile::exists`.

| was (deletion) | originating commit / cluster | now proves |
| --- | --- | --- |
| `truncatedNewFileIsDiscardedWithReport` | `099b0b5c5d`, SPEC-ARCH-4 1.8 (no cluster id) | `aTruncatedForeignNewFileIsPreservedNotDeleted` |
| `unrelatedXmlNewFileIsNotAdopted` | `ad4a3d96d8`, cluster 5058 (`docs/bunny-fixes-2026-10-05/docmodel/batch-07.md:9`) | `anUnrelatedXmlNewFileIsPreservedNotDeleted` |
| `newFileWithContentNestedUnderAnotherElementIsNotAdopted` | `60d490bd54`, cluster new-p10-90 | `aMisnestedNewFileIsPreservedNotDeleted` |
| `newFileWithNestedContentBeforeDirectContentIsNotAdopted` | `6ecbd291ff`, cluster new-p10-90 | `aNestedBeforeDirectNewFileIsPreservedNotDeleted` |
| `deeplyNestedNewFileIsRefusedBeforeParsing` | `6cf671ac73`, cluster 2229 (`batch-07.md:30`) | `aDeeplyNestedNewFileIsNeverParsedAndPreserved` |
| `truncatedContainerNewFileIsDiscardedWithReport` (container control) | `de9ee899fc` / `ff8df3eda4`, cluster new-p11-72 | `aTruncatedContainerNewFileIsPreservedNotDeleted` |

The discard proof moved onto the owned name: new `truncatedOwnedTempIsDiscardedWithReport`
(`tests/src/core/DataFileSaveIntegrityTestParts2.h:583`) and the torn container in
`ProjectContainerSaveTest::anInterruptedV2SaveIsRecoveredLikeALegacyOne`.

New regression tests:

- `foreignSidecarContentsArePreserved` (`…Parts2.h:502`), data rows `empty`, `prose`,
  `malformed-container` — the three contents that reached `QFile::remove`;
- `aForeignFileThatLooksLikeAProjectIsStillNotAdopted` (`…Parts2.h:543`) — complete, recognised, newer
  than the project at `song.mmp.new`; the canonical bytes and the sidecar bytes are both unchanged.

Existing preservation tests were kept and moved onto the owned name so they still prove the owned path:
oversized (`newFileDeclaringAnEnormousSizeIsRefusedBeforeDecompressing`), unreadable
(`unreadableNewFileIsPreservedNotDeleted`), unnamed (`unnamedDataFileLeavesTheWorkingDirectoryTempAlone`),
older-project and other-type refusals, backup-refusal, and the adoption tests.

**Round 2 (QA review).** These four inherited tests now prove only the foreign path, so coverage of the
validation itself is retained at the owned path by `invalidOwnedDocumentsAreDiscarded` (four data rows) and
`truncatedOwnedContainerIsDiscardedWithReport` — see the round-2 section below.

## Commands and exit codes (copied from the logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p18-21.r1/logs`)

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target DataFileSaveIntegrityTest -j4` | 0 | `build-1-red.log` |
| 2 | `cd build/tests && ctest -R '^DataFileSaveIntegrityTest$' --output-on-failure` (new tests, product unfixed) | 8 | `test-1-red.log` |
| 3 | `git diff -- src/core/DataFile.cpp include/DataFile.h src/core/ControlCommandsHandoff.cpp > …/fix.patch` | 0 | — |
| 4 | `git apply -R …/fix.patch` | 0 | — |
| 5 | `cmake --build build --target DataFileSaveIntegrityTest DataFileContainerRecoveryTest ProjectContainerSaveTest ControlSuccessPathsTest -j4` (product reverted) | 0 | `build-5-red-proof.log` |
| 6 | `cd build/tests && ctest -R '^(DataFileSaveIntegrityTest\|DataFileContainerRecoveryTest\|ProjectContainerSaveTest\|ControlSuccessPathsTest)$' --output-on-failure` | 8 | `test-5-red-proof.log` |
| 7 | `git apply …/fix.patch` | 0 | — |
| 8 | `cmake --build build --target zene DataFileSaveIntegrityTest DataFileContainerRecoveryTest ProjectContainerSaveTest ControlSuccessPathsTest LibraryProjectsTest -j4` | 0 | `build-6-green.log` |
| 9 | `cd build/tests && ctest -R '^(DataFileSaveIntegrityTest\|DataFileContainerRecoveryTest\|ProjectContainerSaveTest\|LibraryProjectsTest)$' --output-on-failure` | 0 | `test-6-green.log` |
| 10 | `cd build/tests && ctest -R '^ControlSuccessPathsTest$' --output-on-failure` | 8 | `test-6-csc.log` |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| 12 | `cmake --build build --target DataFileFormatTest ProjectContainerTest ProjectContainerEntriesTest ProjectRecoveryTest -j4` | 0 | `build-7-related.log` |
| 13 | `cd build/tests && ctest -R '^(DataFileFormatTest\|ProjectContainerTest\|ProjectContainerEntriesTest\|ProjectRecoveryTest)$' --output-on-failure` | 0 | `test-8-related.log` |

`test-1-red.log` shows the regression failing on the unfixed product exactly where it must:

```
FAIL!  : DataFileSaveIntegrityTest::foreignSidecarContentsArePreserved(empty) 'QFile::exists( foreign )' returned FALSE. (recovery deleted a sidecar this program's saves never wrote)
FAIL!  : DataFileSaveIntegrityTest::foreignSidecarContentsArePreserved(prose) 'QFile::exists( foreign )' returned FALSE. (…)
FAIL!  : DataFileSaveIntegrityTest::foreignSidecarContentsArePreserved(malformed-container) 'QFile::exists( foreign )' returned FALSE. (…)
FAIL!  : DataFileSaveIntegrityTest::aForeignFileThatLooksLikeAProjectIsStillNotAdopted 'QFile::exists( foreign )' returned FALSE. (recovery adopted and consumed a sidecar this program did not write)
FAIL!  : DataFileSaveIntegrityTest::truncatedOwnedTempIsDiscardedWithReport 'report.contains( QStringLiteral( "Discarded incomplete" ) )' returned FALSE. (discard printed no report line; captured: [])
Totals: 27 passed, 5 failed, 0 skipped
```

`test-6-green.log`: `100% tests passed, 0 tests failed out of 4` (DataFileSaveIntegrityTest,
DataFileContainerRecoveryTest, ProjectContainerSaveTest, LibraryProjectsTest).
`gates-1.log`: all 8 gates PASS, `RESULT: PASS`, EXIT 0.

## Round 2 — the QA note: staged-save validation coverage restored

The reviewer's blocker was a weakened check: after the redirect, `anUnrelatedXmlNewFileIsPreservedNotDeleted`,
`aMisnestedNewFileIsPreservedNotDeleted`, `aNestedBeforeDirectNewFileIsPreservedNotDeleted` and
`aDeeplyNestedNewFileIsNeverParsedAndPreserved` no longer exercised `isCompleteDocument()`'s validation
(recognised root and type, direct-child content element, XML depth), because recovery no longer parses a
foreign `.new`.

The QA follow-up commit on this branch, `5ebbfa49fa` ("qa-fix(new-p18-21): retain staged recovery validation
coverage"), restores it at the program-owned path and leaves the four foreign-sidecar tests in place:

- `DataFileSaveIntegrityTest::invalidOwnedDocumentsAreDiscarded` — data rows `unrelated`, `misnested`,
  `nested-before-direct`, `too-deep`; each document is written to `song.mmp.zene-new`, and recovery must
  print `Discarded incomplete`, remove the staged file, keep the project's probe and keep the canonical
  bytes identical. If `isCompleteDocument()` ever accepted one of them, the staged file would be renamed
  over the project and both the probe and the byte comparison would fail.
- `DataFileContainerRecoveryTest::truncatedOwnedContainerIsDiscardedWithReport` — the container variant:
  a torn v2 container at `song.mmp.zene-new` is discarded with the report and the canonical file stands.

Round-2 red/green. The product change is committed as `38c299fb47`, so the reverted state is produced from
the committed diff (base `8e48d6bd35` to the fix commit) rather than from a working-tree diff:

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 14 | `git diff 8e48d6bd35 38c299fb47 -- src/core/DataFile.cpp include/DataFile.h src/core/ControlCommandsHandoff.cpp > …/new-p18-21.r2/logs/fix.patch` | 0 | — |
| 15 | `git apply -R …/new-p18-21.r2/logs/fix.patch` | 0 | — |
| 16 | `cmake --build build --target DataFileSaveIntegrityTest DataFileContainerRecoveryTest -j4` | 0 | `build-2-red-proof.log` |
| 17 | `cd build/tests && ctest -R '^(DataFileSaveIntegrityTest\|DataFileContainerRecoveryTest)$' --output-on-failure` | 8 | `test-2-red-proof.log` |
| 18 | `git apply …/new-p18-21.r2/logs/fix.patch` | 0 | — |
| 19 | `cmake --build build --target zene DataFileSaveIntegrityTest DataFileContainerRecoveryTest -j4` | 0 | `build-3-green.log` |
| 20 | `cd build/tests && ctest -R '^(DataFileSaveIntegrityTest\|DataFileContainerRecoveryTest)$' --output-on-failure` | 0 | `test-3-green.log` |
| 21 | `HOME=<logs>/home ctest -R '^ControlSuccessPathsTest$' --output-on-failure` (from `build/tests`) | 0 | `test-4-csc-isolated-home.log` |
| 22 | `python3 …/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |

`test-2-red-proof.log` fails exactly where it must: `invalidOwnedDocumentsAreDiscarded(unrelated)`,
`(misnested)`, `(nested-before-direct)` and `(too-deep)` all fail on
`report.contains("Discarded incomplete")` (`…Parts1.h(480)`), and
`truncatedOwnedContainerIsDiscardedWithReport` fails at `DataFileContainerRecoveryTest.cpp(264)` with the
same missing report line; the two targets report `10 passed, 26 failed` and `2 passed, 6 failed`. With the
product change restored: `100% tests passed, 0 tests failed out of 2` (`test-3-green.log`).

The reviewer's observation about the home directory is confirmed here rather than taken on trust:
`ControlSuccessPathsTest` exits 8 under the read-only home and **0** with `HOME` pointed at a fresh
writable directory (`test-4-csc-isolated-home.log`), so its three failures were environment setup, not
this change. The untracked `Testing/` directory the reviewer saw is also gone at this HEAD:
`git status --short` prints nothing and `ls -d Testing` reports `No such file or directory` (this session).

## Self-check

**The regression test FAILS with the product change reverted and PASSES with it (exit codes).**
Rows 4-6 above: reverse-applied product patch, rebuilt, `ctest` EXIT=8 with the new tests among the
failures (`test-5-red-proof.log`); re-applied, rebuilt, `ctest` EXIT=0 (`test-6-green.log`). The very
first red run (rows 1-2) shows the same five assertions failing against the untouched product, which is
the defect itself: all three sidecar contents were deleted, the complete foreign project was adopted, and
the owned name was ignored.

**The test is deterministic.** No sleep, no wall clock, no race: each case runs in its own `QTemporaryDir`,
the project is written by `DataFile::writeFile` on the test thread, the resolution order in the
older/newer cases comes from `setModifiedTime()` (injected epoch seconds, `…Parts2.h:285`), and every
sidecar is a fixed byte array. Recovery runs synchronously inside the `DataFile` constructor on the same
thread, so there is nothing to synchronise.

**The fix is at the cause and complete.** The deleted branch was "recovery owns every `.new`": the fix
gives the staged save a program-owned identity instead. Checked callers and siblings:

- `recoverPendingWrite` has one caller (the `DataFile` file constructor, `DataFile.cpp:655`);
- `writeFile` is the only producer of a staged save (plain, `.mmpz` v2 container and bundle saves all go
  through the same `fullNameTemp`), and every one of them now stages at `pendingWritePath`;
- the sibling consumer of the staged name is the project hand off's `takenFile()`
  (`ControlCommandsHandoff.cpp:129-141`): it now reserves `pendingWritePath(file)` as well as the bare
  `<copy>.new`, and `LibraryProjectsTest::aHandOffNeverReplacesTheSaveTemporary` drives both names (file
  and dangling link) and passes;
- `<name>.bak.new` is a different name (the backup copy's own staging name) and is deliberately unchanged;
  the `*.bak.new` tests still pass;
- no other code in `src/` or `include/` names a `.new` staged save (the remaining mentions are the
  historical upstream dance in comments and the new foreign report).

**No collateral damage.** The load path is unchanged: same parser, same section skipping, same upgrade
machinery; only the temp's name and the foreign-sidecar rule changed. Old projects on disk load as before
(`DataFileFormatTest`, `ProjectContainerTest`, `ProjectContainerEntriesTest`, `ProjectRecoveryTest` all
pass, row 13; `ProjectContainerSaveTest` round-trips a v2 container through save and recovery, row 9).
The existing adoption/preservation tests still pass after being moved onto the owned name, which is
what proves the owned path still adopts, keeps and discards. No limit or check was added, so no caller can
be newly rejected; the recovery size limits are untouched. The one pre-existing `QSKIP` in
`unreadableNewFileIsPreservedNotDeleted` (root can read the file) did not trigger in this run
(`0 skipped` in `test-6-green.log`).

**The weakened check is repaired (round 2).** The four foreign-sidecar tests keep proving the foreign
name never gets adopted or deleted, and the validation they no longer reach is exercised again at the owned
name by `invalidOwnedDocumentsAreDiscarded` (unrelated / misnested / nested-before-direct / too-deep) and
`truncatedOwnedContainerIsDiscardedWithReport`. Those rows fail with the product change reverted
(`test-2-red-proof.log`: all four rows plus the container row) and pass with it restored
(`test-3-green.log`), so the coverage is real, not a rename.

**Not a claim-only closure.** The verdict is FIXED and the product change is in this commit, so the
ALREADY-FIXED / FALSE-POSITIVE evidence item does not apply; the code citations above are the evidence
for the fix itself.

**The verdict is FIXED, not a claim.** The code above is the fix and the red/green pair is its proof; no
"already fixed" claim is made.

## Other findings (not fixed here)

- `ControlSuccessPathsTest` has three failures in this environment, identical with and without the product
  change: `controllerFeedbackTakeoverAndTemplates` (`…Test.cpp:239`, cannot write under
  `/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/`), and `failedBuiltInDocumentKeepsCurrentSession`
  (`:514`, `QDir().mkpath(cacheLocation)` false) and `failedBuiltInDocumentSaveKeepsCurrentSession`
  (`:551`, `QDir().mkpath(templateDir)` false). The two `mkpath` failures occur at lines *before* the only
  line this change touches in that file (`:553`, the staged name), and all three fail in the
  product-reverted run as well (`test-5-red-proof.log`), so they are environment setup (the app's data
  directories do not exist in this HOME), not this fix. Round 2 reproduces this directly: the same target
  exits 0 with `HOME` set to a fresh writable directory (`test-4-csc-isolated-home.log`).
- `ProjectContainerSaveAsGuiTest`, `RecordingRecoveryMenuTest` and `AudioAlsaResumeRecoveryTest` were not
  built for the wider `ctest -R` sweep, so they show as "Not Run" in `test-7-family.log`; the four related
  suites that matter for this change were built and run separately (row 13).
