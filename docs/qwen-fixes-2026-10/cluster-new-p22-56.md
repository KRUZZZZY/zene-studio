FIXED

# cluster new-p22-56 — render temp project path can collide

## Verdict: REAL, fixed

Before the fix, `renderSession` in `src/core/ControlCommandsProject.cpp:457-459`
built its temp project path from the pid plus the millisecond timestamp only:

```cpp
const QString tempProject = QDir::tempPath() +
    QStringLiteral("/zene-render-%1-%2.mmp").arg(QCoreApplication::applicationPid())
        .arg(QDateTime::currentMSecsSinceEpoch());
```

Two `render.render` calls starting in the same millisecond in the same process
therefore serialised two different sessions to the same file: the second
`saveProjectFile` overwrites the first render's project while that render's
child may still be reading it, and each render then deletes the shared path.

The fix extracts the naming into `renderTempProjectPath(pid, msecSinceEpoch)`:

- declaration and contract: `include/ControlRenderStaging.h:57-68`
- implementation: `src/core/ControlRenderStaging.cpp:172-177` — the name keeps
  the pid and millisecond for debuggability and adds
  `QUuid::createUuid().toString(QUuid::WithoutBraces)`, the same uniqueness
  mechanism `stagedRenderPath` (`src/core/ControlRenderStaging.cpp:165-170`)
  and the render queue's staging (`src/core/RenderQueue.cpp:121-122`) already
  use.
- caller: `src/core/ControlCommandsProject.cpp:457-458` now passes the real
  pid and `QDateTime::currentMSecsSinceEpoch()` to the seam; everything else
  in `renderSession` (serialise, child render, `QFile::remove(tempProject)`)
  is unchanged.

Sibling check: a search for `currentMSecsSinceEpoch` / `applicationPid()` path
construction and for `zene-render-` names across `src/core` found no other
pid+millisecond temp filename. The other render temp/staging names
(`stagedRenderPath`, `RenderQueue`'s staged job file, the `.zene-backup-`
publish-aside in `publishStagedRender`) already carry a UUID. The loudness
sidecar and staged output names are derived from those staged paths, so they
inherit the uniqueness unchanged.

## Regression test

`tempProjectPathsDifferAtSamePidAndMillisecond` in
`tests/src/core/ControlRenderOutputPathTest.cpp:105` (existing registered test
file for this area; no new test target, no new product file, so no
registration-list change was needed — all four touched files were already in
`tests/fork-sources.txt` and `tests/all-sources.txt`).

The pid and millisecond are injected with identical fixed values (4242,
1700000000000), so the same-millisecond collision is reproduced
deterministically with no wall clock, sleep, timing loop or race. The slot
asserts: two successive paths differ, 100 successive paths at the same
injected pid/ms are all distinct, both names keep the
`zene-render-<pid>-<ms>-` prefix and `.mmp` suffix, and the directory is
`QDir::tempPath()`.

Test matrix:

| Path | Check |
|---|---|
| normal | distinct paths per call at the same pid/ms; pid/ms prefix and `.mmp` suffix preserved; temp directory preserved |
| exhaustion | 100 calls at identical pid/ms yield 100 distinct paths |
| failure / reconfiguration | n/a — no limit, refusal or configuration was added; a render that cannot serialise still fails at the unchanged `saveProjectFile` check (`ControlCommandsProject.cpp:459-463`) |
| audio thread | none touched: `renderTempProjectPath` runs only in the synchronous control handler, which already blocks on a child process; nothing was added to any per-period path. Local TSan does not run on this box; no new shared state exists (the function is pure apart from QUuid generation) |
| platforms | `QUuid::WithoutBraces` and `QDir::tempPath()` are Qt 5.15 / MSVC / macOS APIs already used in `ControlRenderStaging.cpp`; the path is built exactly as the original code built it, with one extra segment. Hosted Qt5/MSVC builds were not run here |

## Commands and EXIT codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-56.r1/logs/`.
ctest was run from `build/tests` in every case.

RED was taken in two steps. First the seam was extracted with the original
pid+ms formula unchanged (behaviour-preserving), the test was added, and the
test failed at runtime — the exact collision:

| Step | Command | EXIT | Result |
|---|---|---:|---|
| RED build (old formula behind the seam) | `cmake --build build --target zene ControlRenderOutputPathTest -j4 > .../logs/build-1.log 2>&1` | 0 | built |
| RED run | `ctest -R '^ControlRenderOutputPathTest$' --output-on-failure > .../logs/test-1.log 2>&1` | 8 | `FAIL! ... tempProjectPathsDifferAtSamePidAndMillisecond() 'first != second' returned FALSE. (same pid and millisecond gave one temp project path twice: .../zene-render-4242-1700000000000.mmp)`; Totals: 4 passed, 1 failed |
| GREEN build (UUID added) | `cmake --build build --target zene ControlRenderOutputPathTest -j4 > .../logs/build-2.log 2>&1` | 0 | built |
| GREEN run | `ctest -R '^ControlRenderOutputPathTest$' --output-on-failure > .../logs/test-2.log 2>&1` | 0 | passed |
| Render family | `ctest -R 'ControlRender' --output-on-failure > .../logs/test-3.log 2>&1` | 8 | 5 passed; ControlRenderJobTest Not Run (target not built in that invocation) and ControlRenderSurround failed on CLI-refusal wording — see Other findings; both pre-existing, proven below |
| Family subset, built | `cmake --build build --target ControlRenderJobTest -j4 > .../logs/build-3.log 2>&1` then `ctest -R '^(ControlRenderJobTest\|ControlRenderOutputPathTest\|ControlRenderOutputPublish\|ControlRenderSections)$' --output-on-failure > .../logs/test-4.log 2>&1` | 0, then 0 | all 4 passed, including the real `render.render` child paths in OutputPublish/Sections |

Procedure 4b reversal proof (whole product patch):

| Step | Command | EXIT | Result |
|---|---|---:|---|
| Save patch, reverse it | `git diff -- src/core/ControlCommandsProject.cpp src/core/ControlRenderStaging.cpp include/ControlRenderStaging.h > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 | only the test file remained modified |
| Rebuild without fix | `rm -f build/tests/ControlRenderOutputPathTest; cmake --build build --target zene ControlRenderOutputPathTest -j4 > .../logs/build-4.log 2>&1` | 2 | `error: 'renderTempProjectPath' was not declared in this scope` (test-1.log above is the runtime RED for the same collision with the old formula) |
| Run without fix | `ctest -R '^ControlRenderOutputPathTest$' --output-on-failure > .../logs/test-5.log 2>&1` | 8 | Not Run — executable could not be built from the reverted product code |
| Surround on reverted code | `ctest -R '^ControlRenderSurround$' --output-on-failure > .../logs/test-6.log 2>&1` | 8 | same 2 CLI-refusal wording checks fail on the original code: pre-existing, not this change |
| Restore patch | `git apply .../logs/fix.patch` | 0 | 4 files modified again |
| Rebuild restored | `cmake --build build --target zene ControlRenderOutputPathTest -j4 > .../logs/build-5.log 2>&1` | 0 | built (header changed, so `zene` and the test target were both rebuilt) |
| Run restored | `ctest -R '^ControlRenderOutputPathTest$' --output-on-failure > .../logs/test-7.log 2>&1` | 0 | passed |

Gates:

| Step | Command | EXIT | Result |
|---|---|---:|---|
| feature_check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-56 > .../logs/gates-1.log 2>&1` | 0 | all PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity (no new item), file-length (no new item) |

## Self-check

- The regression test FAILS with the product change reverted and PASSES with
  it: runtime RED with the old pid+ms formula behind the seam, exit 8
  (`test-1.log`, identical path twice at the same injected pid/ms); GREEN,
  exit 0 (`test-2.log`, `test-7.log`). Whole-patch 4b reversal: build exit 2
  and ctest exit 8 without the fix (`build-4.log`, `test-5.log`), build and
  ctest exit 0 restored (`build-5.log`, `test-7.log`).
- The test is deterministic: pid 4242 and 1700000000000 ms are injected
  constants into the `renderTempProjectPath` seam; no wall-clock read, sleep
  or thread race is involved in asserting distinctness.
- The fix is at the cause and complete: the only pid+millisecond temp
  filename construction in `src/core` was the one in `renderSession`; it now
  goes through the shared seam. Siblings already using UUIDs
  (`stagedRenderPath`, RenderQueue staging, publish-aside backup) were
  checked and needed no change. The other caller of the render child path,
  `controlRenderProjectFile`, takes a project file path from its caller and
  never built this temp name, so it is unaffected.
- No collateral damage: the temp project path is purely transient
  (serialised, rendered by the child, removed); nothing about saved projects
  or on-disk data changes, and no limit or check was added. The name keeps
  its previous `zene-render-<pid>-<ms>` prefix and `.mmp` suffix. Real
  `render.render` child executions pass in ControlRenderOutputPublish and
  ControlRenderSections (exit 0, `test-4.log`).
- ALREADY-FIXED / FALSE-POSITIVE does not apply: verdict is FIXED.
- Sibling commands in the changed command file: `ControlCommandsProject.cpp`
  registers the `render` group (`render.render`, `render.realtime`) plus the
  project files/lifecycle commands via `registerProjectCommands`. Only
  `render.render`'s internal temp serialisation changed; its command id,
  schema, reversibility class and reply are untouched, no command was added,
  and `render.realtime` does not serialise a temp project. The render-queue
  and bounce paths stage under their own UUID names already.
- Realtime/undo: nothing added runs on the audio thread (control-handler
  only, no new allocation pattern beyond the string/UUID the handler already
  creates per render); no undo step is involved — the temp file is not
  project state.

## Other findings

- `ControlRenderSurround` fails on this branch before and after this change
  (proven on reverted code, `test-6.log`): the CLI refusals for
  `render --channels 9.1` and `exportstems --channels surround` do not say
  `--channels takes` / `--channels surround is for`. Unrelated to the temp
  project path; also recorded as pre-existing in
  `docs/qwen-fixes-2026-10/cluster-5735-port.md`. Not fixed here.
