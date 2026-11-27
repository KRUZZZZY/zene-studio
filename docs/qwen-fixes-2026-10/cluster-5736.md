FIXED

# Cluster 5736: a refused save can rotate and discard revision history

5736: FIXED

## Verdict and evidence

The finding has two halves. Only the first half was fixed on this branch before this session.

1. **Refusal the engine knows in advance (partial load): already fixed.** Commit 26e80cf8c7
   added the gate at `src/core/ControlCommandsProjectFiles.cpp:257` (`if (song->isPartialLoad())`).
   It runs before the rotation at `:278`, and `PartialLoadTest::aRefusedProjectSaveDoesNotRotateTheRevisionSet`
   covers it. That test still passes (logs 04, 07).
2. **"Roll back rotation if the write fails": REAL, fixed here.** `project.save` rotates the
   revision set (`rotateProjectRevision`, `ControlCommandsProjectFiles.cpp:278`) and only then
   calls `Song::saveProjectFile()` (`:289`). The write can still fail after the rotation:
   `DataFile::writeFile` returns false when the backup copy fails (`src/core/DataFile.cpp:1044-1058`)
   or when the atomic rename fails (`:1070-1078`). In both cases the canonical file is untouched.
   The rotation (`src/core/ProjectRevisions.cpp:323-372`, keep-3 per `include/ProjectRevisions.h:56`)
   has already copied rev1→rev2 and rev0→rev1, which drops the oldest revision, and has copied the
   live file into rev0. A save that never happened therefore cost one retained revision.
   I reproduced this with the existing test fault seam `ZENE_TEST_SAVE_FAULT=after-write`
   (`DataFile.cpp:1027-1030`: ".new complete, canonical untouched"). RED log 02 shows, for the
   full set, `rev0` reading `live` where `r0` was expected.

## Fix

- New unit `include/ProjectRevisionUndo.h` and `src/core/ProjectRevisionUndo.cpp` (a new file,
  because `ProjectRevisions.cpp` is at 490 lines):
  - `prepareProjectRevisionUndo()` (`ProjectRevisionUndo.cpp:97`) runs just before the rotation.
    It records which slots exist and copies the oldest slot aside. It makes that copy only when
    the rotation will replace that slot (a live file exists, and both rev1 and rev2 exist).
    Every other slot the rotation changes keeps its old bytes one slot up.
  - `settleProjectRevisionUndo()` (`:119`) runs once the write has answered. It takes the rotation
    back only if three things hold: the rotation copied the live file into rev0
    (`revisionKept`), the write failed, and the live file still has exactly rev0's bytes.
    A write that replaced the file and then failed (`after-rename`) keeps the rotation, because
    rev0 is then the only copy of the replaced file. Slots are restored lowest first
    (`restoreSlot`, `:53`), so the slot above each one still holds what the rotation copied up.
    A slot that did not exist before is removed again. The aside copy is removed, except when
    putting the set back failed part-way. In that case the refusal message names what was left
    where.
- `include/ProjectRevisions.h:75` / `src/core/ProjectRevisions.cpp:374`: `copyProjectRevisionFile()`
  exposes the existing staged, never-truncating `copyRevision` so the undo copies the same way
  the rotation does.
- `src/core/ControlCommandsProjectFiles.cpp:277, 288-291`: `project.save` prepares the undo before
  rotating and settles it after `saveProjectFile()`. On failure it adds the note, if any, to the
  same Refused reply. The success path and its reply are unchanged.
- Registration: `src/core/CMakeLists.txt` (with a reason in `tests/upstream-modifications.txt`),
  `tests/fork-sources.txt`, `tests/all-sources.txt`.

No audio-thread code is involved: `project.save` is a control-command handler on the main thread.
No control command was added, and ControlCommandsSnapshot passes (log 07). Undo history is
unchanged: the failure path still returns before `noteProjectSaved`.

## Regression tests (tests/src/core/PartialLoadTest.cpp)

- `aFailedProjectSaveWriteLeavesTheRevisionSetAsItWas` (`:234`, data rows `full set`, `gap at 0`,
  `one revision`). Under `after-write`, `project.save` fails, and the live file and every slot hold
  their earlier bytes. No extra `existing.mmp.rev*` file (aside copy) is left behind.
- `aFailedSaveThatReplacedTheFileKeepsTheRotation` (`:255`) guards the safety condition. Under
  `after-rename` (the file was replaced), the rotation stays: rev0 is the old live file, then
  r0 and r1. This test passes with and without the fix, by design.
- Shared helper `saveOverRevisionSet` (`:139`).

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/5736.r1/logs)

| step | command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target zene PartialLoadTest -j4 > logs/01-build-red.log 2>&1` | 0 |
| RED test | `cd build/tests && ctest -R '^PartialLoadTest$' --output-on-failure > logs/02-test-red.log 2>&1` | 8 (`Totals: 10 passed, 3 failed`: the three `aFailedProjectSaveWrite…` rows) |
| GREEN build | `cmake --build build --target zene PartialLoadTest ProjectRevisionRestoreStagingTest RevisionTimelineTest -j4 > logs/03-build-green.log 2>&1` | 0 |
| GREEN test | `cd build/tests && ctest -R '^PartialLoadTest$' --output-on-failure > logs/04-test-green.log 2>&1` | 0 |
| family | `ctest -R 'PartialLoad\|ProjectRevision\|RevisionTimeline\|ControlSaveState\|DataFileSaveIntegrity\|ControlCommandsSnapshot' --output-on-failure > logs/05-test-family.log` | 8: DataFileSaveIntegrityTest was not built ("Not Run") |
| build missing | `cmake --build build --target DataFileSaveIntegrityTest -j4 > logs/06-build-family.log 2>&1` | 0 |
| family rerun | same ctest `> logs/07-test-family.log` | 0 (`100% tests passed out of 6`) |
| 4b revert | `git diff -- <product files> > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build | `cmake --build build --target zene PartialLoadTest -j4 > logs/08-build-revert.log 2>&1` | 0 |
| 4b test (no fix) | `ctest -R '^PartialLoadTest$' --output-on-failure > logs/09-test-revert.log 2>&1` | 8 (same 3 FAIL rows, `Totals: 10 passed, 3 failed`) |
| 4b reapply | `git apply logs/fix.patch` | 0 (tree diff then `cmp`-identical to fix.patch) |
| 4b build | `cmake --build build --target zene PartialLoadTest -j4 > logs/10-build-reapply.log 2>&1` | 0 |
| 4b test (fix) | `ctest -R '^PartialLoadTest$' --output-on-failure > logs/11-test-reapply.log 2>&1` | 0 |
| gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/12-feature-check.log 2>&1` | 0 (all 8 rows PASS, `RESULT: PASS`) |

The product files in fix.patch are `src/core/ControlCommandsProjectFiles.cpp`, `src/core/ProjectRevisions.cpp`,
`include/ProjectRevisions.h`, `src/core/CMakeLists.txt`, `include/ProjectRevisionUndo.h` and
`src/core/ProjectRevisionUndo.cpp`. The new files were marked with `git add -N` so that the patch carries them.

Delegation: Haiku ran every build and ctest run (RED, GREEN with the test family, the 4b revert and
reapply runs) and reported exit codes and FAIL lines. I checked the log tails and the patch identity
myself. Sonnet was unavailable this session. I wrote the test and the fix myself because each was
smaller than a full request would have been. DeepSeek was not used.

## Other findings (not changed here)

- The two restore paths have the same rotate-then-write shape. They are `restoreProjectRevision`
  (`src/core/ProjectRevisions.cpp:443-461`) and the timeline restore
  (`src/core/RevisionTimeline.cpp:460-477`). Both rotate the live file in and then
  `replaceProjectWithStaged()`. If that replace fails, the set stays rotated and the oldest revision
  is dropped. They are left as they are because their documented contract
  (`include/ProjectRevisions.h`, restoreProjectRevision: "the rotation may already have replaced the
  revision that was asked for… a failed restore keeps its stage") is built around the rotated state
  after a failure. Whether a restore should also take its rotation back is a design decision for
  that contract. `settleProjectRevisionUndo` could serve it.
- `shiftRevisionsUp` (`src/core/ProjectRevisions.cpp:275-298`) can fail part-way. If rev1→rev2
  succeeds and rev0→rev1 fails, the oldest revision is already gone. The rotation then returns 0, so
  nothing is undone, and this loss happens even when the save itself succeeds. It is a rotation
  failure, not a refused save, so it is outside this cluster.
