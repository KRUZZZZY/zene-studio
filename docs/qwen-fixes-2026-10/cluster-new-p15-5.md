FIXED

# cluster new-p15-5 — `project.collect_media` created directories outside the project

Finding: "Both paths call `mkpath` before checking that the resolved folder is inside the
project. The exported helper also accepts `..` paths." (where: `src/core/ControlCommandsCollectMedia.cpp:170`
and `:213`, historical lines).

## Verdict: REAL

On the branch base (`34b5e30a24`) the command created the media folder and only then asked
whether it was inside the project:

- `src/core/ControlCommandsCollectMedia.cpp:324` `projectDir.mkpath(folderName)` ran **before**
  `:329` `mediaFolderIsContained(folder.absolutePath(), projectDir, &escaped)`.
- The exported helper did the same: `:363` `mkpath` before `:368` `mediaFolderIsContained`
  (this is the `:170`/`:213` of the finding, after earlier refactors moved it down), and it
  applied no name check at all, so `../escaped` reached `mkpath` too.

Two things made the late check ineffective as a guard:

1. `resolvedPath()` (`:74-81` pre-fix) resolved a path only when it already existed
   (`QFileInfo::canonicalFilePath()` is empty for a path that is not there), so `alias/new`
   was compared as the spelled-out `/proj/alias/new` — lexically inside — and `mkpath` then
   followed the `alias` link out of the project and made `new` there.
2. The refusal came afterwards, so the call reported "outside the project" with the folder
   already created on the far side.

Reproduced this session, with the fix reverted (`logs/test-3-reverted.log`):

```
FAIL!  : ...::collectMediaRefusesADirectoryUnderALinkedFolderWithoutCreatingIt()
         '!QFileInfo::exists(outside + QStringLiteral("/new"))' returned FALSE.
         (the refused call created 'new' outside the project)
FAIL!  : ...::collectProjectMediaIntoRefusesAFolderThatLeavesTheProjectWithoutCreatingIt()
         '!QFileInfo::exists(outside + QStringLiteral("/new"))' returned FALSE.
         (the refused helper call created 'new' outside the project)
```

## The fix (src/core/ControlCommandsCollectMedia.cpp)

- `resolvedPath()` (`:95-105`) now cleans the path (`QDir::cleanPath`), returns the canonical
  path when the file is there, and otherwise the canonical path of the deepest existing
  ancestor (`deepestExistingPath`, `:78-88`) with the missing tail appended. A link in a
  component the caller only names — `alias` in `alias/new` — is therefore resolved.
- `mediaFolderFor()` (`:130-152`) is the one place a collection makes its folder: it proves
  containment on the resolved target **before** `mkpath` and **again** after (a link swapped in
  between, and the folder just made). Both entry points call it:
  `collectMedia()` `:373-374`, `collectProjectMediaInto()` `:404-405`. The exported helper is
  now held to the same rule, so `..` and absolute names that leave the project are refused
  before anything is created.
- The refusal message names the resolved place (`:119-121`) instead of the empty canonical
  path a not-yet-existing folder used to report.

No new command, no schema/description change, no undo change (`recordCollectionStep()` is
untouched and a refused collection still records nothing), no audio-thread code.

## Regression tests (tests/src/core/ControlProjectArchiveTest.cpp)

- `collectMediaRefusesADirectoryUnderALinkedFolderWithoutCreatingIt` — the finding's exact
  scenario: `alias` is a link out of the project, `dir: "alias/new"`, the call is refused with
  `ControlErrorKind::Refused`, `new` (and media in it) does not exist on the far side, and the
  project file is byte-identical afterwards.
- `collectProjectMediaIntoRefusesAFolderThatLeavesTheProjectWithoutCreatingIt` — the exported
  helper (the `project.handoff` path) is refused for `alias/new` **and** `../escaped`, copies
  nothing, creates nothing.
- `collectMediaStillMakesANewNestedFolderInsideTheProject` — the negative control for the fix:
  `assets/media`, new and inside, is still made and still receives the 4 copies, so the check
  did not turn into a blanket refusal of new folders.

## Commands and EXIT codes (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p15-5.r1/logs)

| # | command | EXIT | evidence |
|---|---------|------|----------|
| 1 | `cmake --build build --target ControlProjectArchiveTest -j4 > logs/build-2-red.log 2>&1` | 0 | tests built, product unfixed |
| 2 | `ctest -R ControlProjectArchiveTest --output-on-failure > logs/test-1-red.log 2>&1` (from `build/tests`) | 8 | RED: both new tests fail, "created 'new' outside the project" |
| 3 | `cmake --build build --target zene ControlProjectArchiveTest -j4 > logs/build-3-green.log 2>&1` | 0 | `Built target zene`, `Built target ControlProjectArchiveTest`, 0 errors |
| 4 | `ctest -R ControlProjectArchiveTest --output-on-failure > logs/test-2-green.log 2>&1` | 0 | GREEN: 1/1 passed |
| 5 | `git diff -- src/core/ControlCommandsCollectMedia.cpp > logs/fix.patch` | 0 | `DIFF_EXIT=0`, 126 lines |
| 6 | `git apply -R logs/fix.patch` | 0 | `REVERT_EXIT=0` |
| 7 | `cmake --build build --target ControlProjectArchiveTest -j4 > logs/build-4-reverted.log 2>&1` | 0 | reverted product, tests still built |
| 8 | `ctest -R ControlProjectArchiveTest --output-on-failure > logs/test-3-reverted.log 2>&1` | 8 | both new tests FAIL (step 4b, red) |
| 9 | `git apply logs/fix.patch` | 0 | `APPLY_EXIT=0` |
| 10 | `cmake --build build --target zene ControlProjectArchiveTest -j4 > logs/build-5-restored.log 2>&1` | 0 | fix restored |
| 11 | `ctest -R ControlProjectArchiveTest --output-on-failure > logs/test-4-restored.log 2>&1` | 0 | both new tests PASS (step 4b, green) |
| 12 | `cmake --build build --target ControlProjectTemplateTest ControlProjectMediaTest LibraryProjectsTest -j4 > logs/build-6-family.log 2>&1` | 0 | the rest of the family's binaries |
| 13 | `ctest -R 'ControlProject\|LibraryProjects' --output-on-failure > logs/test-6-family.log 2>&1` | 0 | 5/5: ControlProjectArchiveTest, ControlProjectTemplateTest, ControlProjectMediaTest, LibraryProjectsTest (the `project.handoff` caller), ControlProjectEvents |
| 14 | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 | all eight rows PASS (logs/gates-1.log) |

`logs/test-5-family.log` (EXIT=8) was the first family run, before the three sibling test
binaries were built: three tests were **Not Run** ("Unable to find executable"), not failing.
Step 12 built them and step 13 is the run that counts.

## Self-check

**ASK: the regression test FAILS with the product change reverted and PASSES with it (exit
codes)?** Reverted: `logs/test-3-reverted.log` EXIT=8, both new tests FAIL at the
"created 'new' outside the project" assertions. Restored: `logs/test-4-restored.log` EXIT=0.
The patch was reverted and re-applied with `git apply -R` / `git apply`, both EXIT=0
(rows 6 and 9), and the product file was rebuilt each time (rows 7 and 10).

**ASK: the test is deterministic — no wall-clock timing, sleeps or races?** It drives
`ControlRegistry::invoke` through `revtest::run()` on `QTemporaryDir` fixtures and asserts on
files on disk; there is no timing, no sleep, no thread, and no wait of any kind. The fixture
uses the same real symlink (`QFile::link`) the existing
`collectMediaRefusesAMediaFolderThatSymlinksOutOfTheProject` test already uses in this file.

**ASK: the fix is at the cause and complete — every caller and sibling checked?** The cause
was the order (create, then check) plus a containment check that could not see a link in a
component that did not exist yet. Both entry points into the copy now use one helper:
`collectMedia()` (`project.collect_media`, `:373-374`) and `collectProjectMediaInto()`
(`project.handoff`, `:404-405`, the only caller is `src/core/ControlCommandsHandoff.cpp:227`,
which passes the fixed name `"media"` and was built and run in `LibraryProjectsTest`).
`mediaFolderName()` (`:176-191`) still validates the command's `dir` name (absolute inside the
project is accepted and made relative; `..` refused); `insideFolder()` is shared with the
"already beside the project" skip in `collectAll()` and now resolves not-yet-existing paths on
both sides, which is the corrected rule, not a second one. No header changed, so nothing else
was rebuilt for a declaration change.

**ASK: no collateral damage — old projects load as before, and no new limit rejects a
legitimate caller?** Nothing about the document or the saved data changed: the fix only
decides whether a folder may be made, and the undo step (`recordCollectionStep()`) and the
result payload are untouched. A new nested folder inside the project is still created and
filled — proved by `collectMediaStillMakesANewNestedFolderInsideTheProject` (green) — and a
project directory that is itself reached through a link still works because both sides of the
comparison are resolved. The 5/5 family run (row 13) includes `project.handoff`, whose bundle
folder is a legitimate caller.

**ASK: sibling commands in the command files you changed** — the only `project.*` sibling
touched is the shared helper used by `project.handoff` (`LibraryProjectsTest`, row 13, PASS);
no other command in `src/core/ControlCommandsCollectMedia.cpp` registers a second path into
the media copy. The other `project.*` commands (`project.relink`, `project.missing_assets`,
`project.hash_assets`, `project.media_usage`, ...) do not create the media folder and are
covered by `ControlProjectArchiveTest`, `ControlProjectMediaTest` and
`ControlProjectTemplateTest` (row 13).

**ASK: if the verdict is ALREADY-FIXED or FALSE-POSITIVE, the code or the intended contract
that shows it?** Not applicable: the verdict is FIXED. The defect reproduced on the branch
base and with the fix reverted (rows 2 and 8), and the two new tests are red without the
product change and green with it.

**ASK (realtime):** no render/process/play code was touched; the work is on the control
command path (file system work) and runs only when `project.collect_media` is invoked.

**Pre-submit check:** `python3 ~/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree>
new-p15-5 > logs/submit-1.log 2>&1` → `RESULT: PASS - submit`, EXIT=0 (logs/submit-1.log).

**Registration:** no product or test file was added; `src/core/ControlCommandsCollectMedia.cpp`
is already in `tests/fork-sources.txt:1781` and `tests/all-sources.txt:1710`. The gates
(fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity, file-length) all PASS (row 14).

## Other findings

- `src/core/ControlCommandsCollectMedia.cpp:119` reports the resolved path of a refused
  folder; for a folder that could not be resolved at all (a dangling link) the message still
  names the cleaned absolute path, which is the best available statement.
- `mediaFolderName()` refuses any `dir` containing `..` even where it would stay inside
  (`assets/../media`) — `:183`; that is pre-existing behaviour and was left alone.
- A dangling symlink in the `dir` path (`alias -> nowhere`, `alias/new`) is refused by
  `mkpath` ("cannot create") rather than by the containment check; it creates nothing either
  way, so it was left as it is.
