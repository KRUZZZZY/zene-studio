FIXED

# Cluster new-p17-36 - saving an untitled project over its subproject wrote a self-link

## Verdict evidence (REAL)

The bug is in the save, not in `project.subproject_add`:

- `src/core/ControlCommandsSubprojects.cpp:205-210` (unchanged): `containsThisProject` returns `false` at
  `if (current.isEmpty() || ...)` when the session has no file name. An untitled session can therefore take any
  file as a subproject, including the file it is later saved to - there is nothing to compare the link against
  yet, so the add-time check is not the place to fix it.
- `src/core/ControlCommandsSubprojects.cpp:132-139`: `SubprojectSection::save` writes each link's `path`
  verbatim, so a save whose target is one of those paths writes a document that names its own file.
- `src/core/ControlCommandsProjectFiles.cpp:289,297`: `project.save` writes the target and then calls
  `Song::noteProjectSaved(target)`, which makes the session's file name the target - the exact state the finding
  describes. `Song::guiSaveProjectAs` (src/core/Song.cpp:2746) goes through the same writer.
- Reproduced this session: the RED run below (`test-10-revert-final.log`, EXIT=8) shows the save being ACCEPTED
  where the test expects a refusal - `Actual (saved.errorKind): 0`, `Expected (ControlErrorKind::Refused): 5` at
  `tests/src/core/ControlSubprojectSaveTest.h` slot `savingAnUnsavedSessionOverItsSubprojectIsRefused`, and the
  same for the named-session sibling. With the pre-fix build nothing refuses the write, so the subproject's file
  is replaced by a project that links to itself; `project.subproject_refresh` then refuses that link
  (`containsThisProject` compares link path to project file name), which is the stuck state in the finding.

## Fix (smallest change at the cause)

The save itself now asks every registered project section whether the file it is about to write is allowed, and
refuses before the document is built:

- `include/ProjectSection.h:61` - one new virtual with a safe default:
  `QString saveTargetRefusal(const QString& target) const { return QString(); }`. Every other registered section
  inherits the default (20 other registered sections, 21 registration calls in src/core), so nothing else can refuse a save.
- `src/core/ControlCommandsSubprojects.cpp:118-131` - `SubprojectSection::saveTargetRefusal` refuses a target
  that is one of its links; re-saving the session's OWN file is explicitly allowed, so a file an older build
  already wrote with a self-link stays saveable instead of becoming read-only. Helpers
  `fileIdentity` (:78) and `sameSaveTarget` (:91) compare canonically when a file exists and by canonical
  directory + name otherwise (a save target need not exist yet); an empty path never matches, so an untitled
  session never compares equal to a link.
- `src/core/Song.cpp:2567-2576` - `Song::saveProjectFile` loops over the sections BEFORE
  `buildProjectDocument()`, so a refused save writes nothing, and reports through the existing
  `m_saveRefusal`/`saveRefusal()` channel (the same one the partial-load refusal uses). It is here, not in one
  entry point, because the GUI's Save As, `project.save`, the collab/handoff writers and the render temporaries
  all come through this writer.
- `tests/upstream-modifications.txt` - registration entry for `src/core/Song.cpp`.

No new control command, no new undo step (`project.save`'s refusal returns before its transaction is built and
`settleProjectRevisionUndo` takes the revision rotation back), no audio-thread code: the check runs in the save
path only, which already allocates the DOM and the file.

## Regression test

`tests/src/core/ControlSubprojectSaveTest.h` (new, declared in `tests/src/core/ControlBounceRenderTest.cpp` and
included at its end; both registered in `tests/fork-sources.txt`, the header in `tests/all-sources.txt`). Split
out because four cases and their fixtures pushed `ControlBounceRenderTest.cpp` past the 500-line gate; the
assertions are the ones that file would hold. No skips, no sleeps, no wall-clock comparisons.

- `savingAnUnsavedSessionOverItsSubprojectIsRefused` - untitled session (`noteProjectSaved(QString())`), one
  link to `over-inner.mmp`; `project.save {path: over-inner.mmp}` must be `Refused` with "link to itself", the
  subproject's bytes must be identical, the session must still have no file name and still list one subproject.
- `savingANamedSessionOverItsSubprojectIsRefused` - the sibling path: a session that already has a file, saved
  as over its subproject, refused the same way, while its own file still saves.
- `aSubprojectLinkedSessionStillSavesUnderAnotherName` - the same session saves under another name, the saved
  document carries `<subprojects>`, and after `project.open` the link still refreshes.
- `aProjectAnOlderBuildSavedWithASelfLinkIsStillSaveable` - a file an older build wrote with a self-link loads
  and re-saves.

## Commands and exit codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p17-36.r1/logs/)

- RED (test only, product unchanged): `cmake --build build --target ControlBounceRenderTest -j4 > build-6-red-testonly.log 2>&1` EXIT=0; from `build/tests`:
  `ctest -R ControlBounceRenderTest --output-on-failure > test-4-red.log 2>&1` EXIT=8 - `saved.errorKind` 0 vs 5.
- GREEN: `cmake --build build --target zene ControlBounceRenderTest ProjectSectionTest SessionSubSceneTest -j4 > build-7-green.log 2>&1` EXIT=0 (418 TUs rebuilt: the header is included across `lmmsobjs`); `ctest -R ControlBounceRenderTest --output-on-failure > test-5-green.log 2>&1` EXIT=0; `./ControlBounceRenderTest savingAnUnsavedSessionOverItsSubprojectIsRefused savingANamedSessionOverItsSubprojectIsRefused aSubprojectLinkedSessionStillSavesUnderAnotherName aProjectAnOlderBuildSavedWithASelfLinkIsStillSaveable > test-5b-green-slots.log 2>&1` EXIT=0 (6 passed, 0 failed).
- 4b, on the final (split) test files: `git diff -- include/ProjectSection.h src/core/ControlCommandsSubprojects.cpp src/core/Song.cpp > .../logs/fix.patch` EXIT=0; `git apply -R .../logs/fix.patch` EXIT=0; `cmake --build build --target zene ControlBounceRenderTest -j4 > build-12-revert-final.log 2>&1` EXIT=0; `ctest -R ControlBounceRenderTest --output-on-failure > test-10-revert-final.log 2>&1` EXIT=8 (the two refusal slots fail, 17 passed / 2 failed); `git apply .../logs/fix.patch` EXIT=0; `cmake --build build --target zene ControlBounceRenderTest -j4 > build-13-reapply-final.log 2>&1` EXIT=0; `ctest -R ControlBounceRenderTest --output-on-failure > test-11-reapply-final.log 2>&1` EXIT=0 (Passed).
  (The same cycle was run once before the split: build-8-revert/test-7-revert EXIT=8, build-9-reapply/test-8-reapply EXIT=0.)
- Family / collateral: `ctest -R 'ProjectSectionTest|SessionSubSceneTest' --output-on-failure > test-6-family.log 2>&1` EXIT=0 (2/2);
  `cmake --build build --target ProjectContainerSaveTest PartialLoadTest LibraryProjectsTest -j4 > build-10-save-tests.log 2>&1` EXIT=0; `ctest -R 'ProjectContainerSaveTest|PartialLoadTest|LibraryProjectsTest' --output-on-failure > test-6b-save-family.log 2>&1` EXIT=0 (3/3).
- Split re-check: `build-11-split-green.log` EXIT=0, `ctest -R ControlBounceRenderTest --output-on-failure > test-9-split-green.log` EXIT=0, `-functions` listing and a direct run of the four slots `test-9b-split-slots.log` EXIT=0.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > gates-1.log 2>&1` EXIT=1
before the test split: `FAIL file-length NEW: new file over 500 lines: tests/src/core/ControlBounceRenderTest.cpp (585)`.

After the split (same command, `gates-2.log`) EXIT=0:

```
feature-check kads-new-p17-36 (base 8e48d6bd3, 9 changed files; logs in /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-36/build/feature-check)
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

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted: `build-12-revert-final.log` EXIT=0, `test-10-revert-final.log` EXIT=8 (`savingAnUnsavedSessionOverItsSubprojectIsRefused` and `savingANamedSessionOverItsSubprojectIsRefused`: `saved.errorKind` 0 vs `ControlErrorKind::Refused` 5). Restored: `build-13-reapply-final.log` EXIT=0, `test-11-reapply-final.log` EXIT=0. The patch used is `logs/fix.patch` (the three product files only).
- **The test is deterministic.** No sleeps, no polling, no wall-clock arithmetic. It drives fixed paths inside the test's `QTemporaryDir`, uses the existing `render` argv seam (the test binary stands in for the CLI render child, `ZENE_FAKE_RENDER_FAIL` untouched here), and models the untitled session with the product call `song->noteProjectSaved(QString())` instead of waiting for anything. The only file comparison is byte equality with the copy read before the save. Nothing compares `rendered_ms`.
- **The fix is at the cause and complete; every caller and sibling checked.**
  - Add-time sibling: `containsThisProject` (src/core/ControlCommandsSubprojects.cpp:205-210) and its other caller `refreshSubproject` are unchanged and still refuse a self-link where they can see one - the save hook is the only place that can see an untitled session's future path.
  - Both save paths reach the new check: `project.save` (src/core/ControlCommandsProjectFiles.cpp:289) and `Song::guiSaveProjectAs` (src/core/Song.cpp:2746-2775) call `Song::saveProjectFile`, as do `BounceInPlace.cpp:202`, `CollabSessionSync.cpp:174`, `ControlCommandsAlternatives.cpp:154`, `ControlCommandsDocuments.cpp:255`, `ControlCommandsHandoff.cpp:219`, `ControlCommandsMasteringRun.cpp:215`, `ControlCommandsProject.cpp:460` - each writes a temporary or an explicit target, and each now either succeeds as before or surfaces `saveRefusal()` (CollabSessionSync:176, Handoff:221 already do; project.save's `refusalOf` does).
  - Every `ProjectSection` subclass: all the other registered sections inherit the default `QString()`, so they cannot refuse a save; only the subprojects section names files.
  - GUI path: `MainWindow::guiSaveProjectAs` (src/gui/MainWindow.cpp:2170) already reports a false return as "Project NOT saved." via `handleSaveResult`, the same treatment the existing partial-load refusal gets. No src/gui file changed, so no GUI harness/screenshot is part of this fix; the reason itself is in `Song::saveRefusal()` and in `project.save`'s error message.
- **No collateral damage.** The loop is skipped for every project without links (default empty answer) and the check is exact-match only, so no other caller is limited: a linked session still saves under any other name (`aSubprojectLinkedSessionStillSavesUnderAnotherName`), and a file an older build wrote with a self-link still loads and re-saves (`aProjectAnOlderBuildSavedWithASelfLinkIsStillSaveable`). Rebuilt and green: `ProjectSectionTest`, `SessionSubSceneTest` (2/2, `test-6-family.log` EXIT=0), `ProjectContainerSaveTest`, `PartialLoadTest`, `LibraryProjectsTest` (3/3, `test-6b-save-family.log` EXIT=0) - the same binaries' assertions are untouched. Not verified here: a Windows/macOS build (`fileIdentity` uses `QFileInfo`/`QDir` only; the comparison is exact, so a differently-cased spelling of the same file on a case-insensitive filesystem is not caught - the same property the pre-existing `samePath` cycle check has).
- **Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE**, so that item does not apply.
- **Sibling commands in the changed command file** (`project.subproject_add`, `project.subprojects`, `project.subproject_refresh`): none of them changes. `subproject_add` keeps its add-time refusal and gains nothing; `subproject_refresh` still re-asks `containsThisProject` and refuses a link that would now contain the session; `subprojects` is read-only. The refusal is added to `project.save`, whose schema, result and transaction are untouched on the success path.
- **Undo/realtime.** Nothing added to the audio path or to any realtime scope; no control command added; `project.save`'s refusal creates no transaction and no undo step, and the pre-write revision rotation is taken back by the existing `settleProjectRevisionUndo(..., written=false)`.

Unverified in this session: the GUI dialog text itself (read in `MainWindow::handleSaveResult`, not driven); Windows/macOS compilation.

## Other findings

- `tests/fork-sources.txt` is not globally sorted while `tests/all-sources.txt` is; the split companion was inserted next to its sibling in both.
