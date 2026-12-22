FIXED

## Finding
`train: test ControllerSurfaceTest fails on the train branch` (cluster `testfix-ControllerSurfaceTest`).

## Verdict and evidence: real test defect, fixed in the test
The test executable failed on the train branch at `TemplatesSaveListReadAndApply`:

- Before the fix, `tests/src/core/ControllerSurfaceTest.cpp:593` (now line 604) asserted
  `QVERIFY(surface.saveTemplate(kTemplate))` and the run failed with:
  `FAIL! : ControllerSurfaceTest::TemplatesSaveListReadAndApply() 'surface.saveTemplate(kTemplate)' returned FALSE.` (`logs/test-1.log`, exit 8).
- `ControllerSurface::saveTemplate()` writes under `ControllerSurface::templateDirectory()` (`src/core/ControllerSurface.cpp:99-136`), which is
  `ConfigManager::inst()->userPresetsDir() + "controller-templates/"` (`src/core/ControllerSurface.cpp:106`).
  `userPresetsDir()` is `workingDir() + "presets/"` (`include/ConfigManager.h:121-124`), and on an installed/development run the default
  working directory is `Documents/Zene Studio/` (`src/core/ConfigManager.cpp:758-766`).
- The test did not redirect the stores, unlike the sibling template tests in the same file
  (`ApplyingATemplateMarksTheProjectModified` at `tests/src/core/ControllerSurfaceTest.cpp:678-695`,
  `ATemplateThatBindsNothingLeavesTheProjectClean` at `:719-736`,
  `DeletingATemplateThatDoesNotExistRecordsNoUndoStep` at `:773-790`), so it wrote to the real user working tree.
  On this machine that path is not writable: `/home/kruzzzzy/Documents` reported `Read-only file system` when touched,
  and a temporary diagnostic in the test printed
  `workingDir "/home/kruzzzzy/Documents/Zene Studio/" templateDir "/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates/" exists false`
  before `saveTemplate()` returned false. The product code correctly returns false when it cannot create/open the store.
- The fix is test-only: `TemplatesSaveListReadAndApply` now creates a `QTemporaryDir`, points
  `ConfigManager::inst()->setWorkingDir(store.path())` at it for the test, and restores the previous working directory with
  `qScopeGuard` on every return path (`tests/src/core/ControllerSurfaceTest.cpp:580-592`). No product code changed.

## Test matrix
- Normal path: `TemplatesSaveListReadAndApply` save/list/load/apply round-trip with an isolated `QTemporaryDir` store.
- Failure path: `TemplatesReportWhatTheyCannotResolve` for a missing template and unresolvable target.
- Reconfiguration/flags: `ApplyingATemplateMarksTheProjectModified`, `ATemplateThatBindsNothingLeavesTheProjectClean`,
  `SurfaceFlagsSurviveTheProjectRoundTrip`, and `TemplatesSaveListReadAndApply` flags.
- Exhaustion/ambiguity/undo: `DuplicateControlNamesAreRefusedNotResolvedToTheFirstBinding`,
  `DeletingATemplateThatDoesNotExistRecordsNoUndoStep`, `SoftTakeoverChangesAreUndoneByControlUndo`.
- Audio-thread constraints: none touched (test-only change, no render/realtime code).
- Supported platforms: only Qt core APIs (`QTemporaryDir`, `qScopeGuard`, `ConfigManager::setWorkingDir`) already used by sibling tests; no POSIX absolute-path assumptions added.

## Commands and EXIT codes (all seen this session)
- Initial build: `cmake --build build --target ControllerSurfaceTest -j4 > logs/build-1.log 2>&1` — EXIT=0.
- RED before fix: `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > logs/test-1.log 2>&1` — EXIT=8
  (21 passed, 1 failed: `TemplatesSaveListReadAndApply` line 593, `saveTemplate` returned FALSE).
- After test fix build: `cmake --build build --target ControllerSurfaceTest -j4 > logs/build-2.log 2>&1` — EXIT=0.
- GREEN after fix: `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > logs/test-2.log 2>&1` — EXIT=0.
- Step 4b adaptation (test-only change, so the only changed file is the test): saved `git diff -- tests/src/core/ControllerSurfaceTest.cpp > logs/testfix.patch`;
  `git apply -R logs/testfix.patch` — EXIT=0; `cmake --build build --target ControllerSurfaceTest -j4 > logs/build-3.log 2>&1` — EXIT=0;
  `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > logs/test-3.log 2>&1` — EXIT=8
  (21 passed, 1 failed); `git apply logs/testfix.patch` — EXIT=0;
  `cmake --build build --target ControllerSurfaceTest -j4 > logs/build-4.log 2>&1` — EXIT=0;
  `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > logs/test-4.log 2>&1` — EXIT=0.
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-testfix-ControllerSurfaceTest > logs/gates-1.log 2>&1` — EXIT=0; log table shows PASS on fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length, RESULT: PASS.

## Self-check
- **Regression test fails without the fix and passes with it:** The regression is the repaired test case
  `ControllerSurfaceTest::TemplatesSaveListReadAndApply`. Pre-fix run `logs/test-1.log` exited 8 with
  `saveTemplate(kTemplate)` returning false; the reversed-test-patch run `logs/test-3.log` exited 8 with the same failure;
  restored run `logs/test-4.log` exited 0 (all 22 cases passed). This is a test-only fix: no product file was changed, so
  `git diff -- <product files>` is empty; the equivalent reversal of the changed test is recorded above.
- **Deterministic:** The test uses `QTemporaryDir` plus `ConfigManager::setWorkingDir` and a `qScopeGuard` restore. There is no
  wall-clock timing, sleep, or race injection; the template name is the fixed `kTemplate` constant. The test is the same
  save/list/load/apply flow that previously failed consistently (exit 8 in test-1 and test-3).
- **Cause and completeness:** The cause was the test's reliance on the process-wide working directory for its template store;
  the product store path (`src/core/ControllerSurface.cpp:106` -> `include/ConfigManager.h:121-124`) is intentionally based on
  `userPresetsDir()`. I checked every other template path in `ControllerSurfaceTest.cpp`: all remaining store-writing tests
  already isolate `workingDir` with `QTemporaryDir` and restore it; `TemplatesReportWhatTheyCannotResolve` only reads/removes
  nonexistent names, and `cleanupTestCase` only removes the test names, so no sibling needed changing.
- **No collateral damage:** Product source is untouched; old projects and saved templates load exactly as before. Only the
  test's own temporary store location changed, and the previous `workingDir` is restored even on failure via `qScopeGuard`.
- **Verdict evidence:** Verdict is FIXED, not ALREADY-FIXED/FALSE-POSITIVE; the product behavior is correct and the test was
  repaired as shown by `tests/src/core/ControllerSurfaceTest.cpp:580-592` and `logs/test-1.log` vs `logs/test-2.log`.

## Other findings
None.
