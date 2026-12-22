FIXED

Cluster new-p21-165: "FileBrowserTreeWidget does not explicitly stop a preview on destruction". The finding is REAL, and it
has two halves: a destructor that never stopped the preview, and a `stopPreview()` that dereferenced a deleted audio
engine. Both are fixed in two hunks of `FileBrowserTreeWidget` only, and one new test source proves both.

## 1. Evidence that it is real

- **The destructor was `= default`.** `include/FileBrowser.h:136` before this change:
  `~FileBrowserTreeWidget() override = default;`. It is now declared at `include/FileBrowser.h:139` and defined at
  `src/gui/FileBrowser.cpp:502`.
- **Only two events ever stopped a preview**, and neither is delivered to a destroyed widget:
  `FileBrowserTreeWidget::hideEvent` (`src/gui/FileBrowser.cpp:627`) and `::focusOutEvent`
  (`src/gui/FileBrowser.cpp:637`) call `stopPreview()`. Qt sends no `QHideEvent` from `QWidget::~QWidget()`; a widget
  destroyed while it is visible keeps its handle. Measured, not assumed: the RED run below shows 0 stop requests for a
  shown tree deleted while its handle is set.
- **The handle has exactly one owner: the widget.** `previewFileItem` stores the engine-owned handle in the raw member
  (`src/gui/FileBrowser.cpp:894`, `m_previewPlayHandle = newPPH;`), and `stopPreview()`
  (`src/gui/FileBrowser.cpp:903`) is the only code that asks the engine to remove it. Once the widget is gone, nothing
  in the process can name the handle any more: a preset preview loops until the engine is torn down.
- **`stopPreview()` was not null-safe.** Before this change it called `Engine::audioEngine()->removePlayHandle(...)`
  unconditionally. `Engine::destroy()` deletes the engine at `src/core/Engine.cpp:121`
  (`deleteHelper( &s_audioEngine );`, which nulls the pointer), and a window destroyed after the engine - the GUI is
  destroyed last in `main()` - reaches the destructor with a null engine. That is a null dereference, not a leak.
- **RED, measured twice on this branch**: `test-red-3.log` (before the fix, working tree = commit `3a3f9590b7`) and
  `test-red-4.log` (the fix reversed with `git apply -R fix.patch`) both fail with
  `previewStopRequestsForTest() = 0` where `1` is expected, and `previewStopRequestsWithoutEngineForTest() = 0` where
  `1` is expected.

## 2. Test matrix (written before the product edit)

| Path | What the test does | Result with the fix |
| --- | --- | --- |
| normal | a `FileBrowserTreeWidget` holding a live handle (`setPreviewPlayHandleForTest`) is deleted while the engine is up | exactly 1 removal request, 0 engine-less drops |
| failure / teardown | `Engine::destroy()` first, then a tree with a handle is deleted (the null-engine path) | 0 engine requests, exactly 1 drop, no crash |
| exhaustion / reconfiguration | not applicable: the path has no capacity, no setting, no reconfiguration and no queue of its own; stated here rather than skipped silently | — |
| audio thread | no render-path code is touched. `stopPreview()` stays a GUI-thread function; the guard adds no allocation, lock, wait or log; the mutex it already took is unchanged | — |
| platforms | no Qt-6-only API and no new include; the seam is `#ifdef LMMS_TESTING`, which `tests/CMakeLists.txt:13` defines only for `lmmsobjs` and `:2648` for each test target, so the shipping `zene` compiles none of it | builds (Qt 6.4.2 here; nothing version-specific) |

The test is `tests/src/gui/FileBrowserPreviewTeardownTest.cpp`, registered in `tests/CMakeLists.txt` (LMMS_TESTS, plus
the offscreen environment property), `tests/all-sources.txt` and `tests/fork-sources.txt`.

## 3. The fix (two hunks, `FileBrowserTreeWidget` only)

1. `src/gui/FileBrowser.cpp:502-510` - a real destructor:
   ```cpp
   FileBrowserTreeWidget::~FileBrowserTreeWidget()
   {
       stopPreview();
   }
   ```
2. `src/gui/FileBrowser.cpp:903` - `stopPreview()` asks the engine only when there is one, and always drops the
   handle:
   ```cpp
   if (AudioEngine* const engine = Engine::audioEngine())
   {
       engine->removePlayHandle(m_previewPlayHandle);
   }
   m_previewPlayHandle = nullptr;
   ```
   With a live engine the behaviour is byte-for-byte the old behaviour (same call, same order, same null assignment).

The observation point is the `LMMS_TESTING` seam in `include/FileBrowser.h:150-167`: two counters
(`previewStopRequestsForTest()` at `include/FileBrowser.h:155`,
`previewStopRequestsWithoutEngineForTest()` at `:158`) and the handle setter at `:166`, because a preview's removal is
deferred to the render thread (`PlayHandle::affinityMatters()` is false for a sample preview, `include/PlayHandle.h:84`)
and the engine's `m_newPlayHandles`/`m_playHandlesToRemove` are private.

## 4. Commands and EXIT codes (all logs in `~/.config/kads/zene/state/runs/new-p21-165.r7/logs/`)

| Step | Command | EXIT | Result |
| --- | --- | --- | --- |
| build (first try) | `cmake --build build --target zene FileBrowserPreviewTeardownTest -j4 > build-red-1.log` | 2 | `No rule to make target` - the configure that creates the new target ran inside that same invocation; not a code failure (`help` lists the target afterwards) |
| build RED | `cmake --build build --target zene FileBrowserPreviewTeardownTest -j4 > build-red-2.log` | 0 | built |
| test (test defect) | from `build/tests`: `ctest -R FileBrowserPreviewTeardownTest --output-on-failure > test-red-2.log` | 8 | the first version drove Space with a WAV `FileItem`; no plugin supports `wav` in this tree, so the item is `FileType::Unknown` and no preview starts. Test corrected (seam-injected handle) *before* any product change |
| build RED | `cmake --build build --target zene FileBrowserPreviewTeardownTest -j4 > build-red-3.log` | 0 | built |
| **RED** | `ctest -R FileBrowserPreviewTeardownTest --output-on-failure > test-red-3.log` | **8** | 0 vs 1 requests, 0 vs 1 engine-less drops |
| gates (1) | `python3 .../feature_check.py <worktree> > gates-1.log` | 1 | `all-sources.txt does not match the recipe in its own header`: the new test was untracked, so the manifest's `git ls-files` recipe could not derive it |
| stage + gates (2) | `git add ...` then `python3 .../feature_check.py <worktree> > gates-2.log` | 0 | 8 gates PASS |
| commit A | `git commit` | 0 | `3a3f9590b7` - test + seam + registrations (red on purpose) |
| build GREEN | `cmake --build build --target zene FileBrowserPreviewTeardownTest TrackRouteDropTest FileSearchJobTest -j4 > build-green-1.log` | 0 | built |
| test (over-wide regex) | `ctest -R "FileBrowserPreviewTeardownTest\|TrackRouteDropTest\|FileSearchJobTest\|Browser" ... > test-green-1.log` | 8 | the trio PASSED; the `Browser` alternative also matched 11 tests not built in this tree (`***Not Run`, no executable). Regex artifact, narrowed below |
| build GREEN | `cmake --build build --target zene FileBrowserPreviewTeardownTest TrackRouteDropTest FileSearchJobTest -j4 > build-green-2.log` | 0 | built |
| **GREEN** | `ctest -R "FileBrowserPreviewTeardownTest\|TrackRouteDropTest\|FileSearchJobTest" --output-on-failure > test-green-2.log` | **0** | 3/3 passed (`TrackRouteDropTest`, `FileSearchJobTest`, `FileBrowserPreviewTeardownTest`) |
| save the fix | `git diff -- include/FileBrowser.h src/gui/FileBrowser.cpp > fix.patch` | 0 | 60 lines, the two hunks only (HEAD was commit A, so the seam is not in it) |
| reverse it | `git apply -R .../logs/fix.patch` | 0 | product files back to commit A |
| build reversed | `cmake --build build --target zene FileBrowserPreviewTeardownTest -j4 > build-red-4.log` | 0 | built |
| **RED again** | `ctest -R FileBrowserPreviewTeardownTest --output-on-failure > test-red-4.log` | **8** | 0 vs 1, both assertions - the test catches the bug |
| re-apply | `git apply .../logs/fix.patch` | 0 | fix restored |
| build fixed | `cmake --build build --target zene FileBrowserPreviewTeardownTest -j4 > build-green-3.log` | 0 | built |
| **GREEN again** | `ctest -R FileBrowserPreviewTeardownTest --output-on-failure > test-green-3.log` | **0** | 1/1 passed |
| gates (3) | `python3 .../feature_check.py <worktree> > gates-3.log` | **0** | table below |
| GUI harness | `QT_QPA_PLATFORM=offscreen python3 tests/control-shell.py build/zene <logs>/shots > screenshot-1.log` | 0 | `PASS: shell control-surface driver (every check held)`; `shots/shell-arrange.png`, sha256 `532efb6b72a4431d0606a9c270e984b8f20bdd7c195948455eacad349a69bdc8` |

`gates-3.log` (the table and the unpiped exit code 0):

```
feature-check kads-new-p21-165 (base 3436a808b, 8 changed files; logs in .../build/feature-check)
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

## 5. Self-check

- **The regression test FAILS with the product change reverted and PASSES with it.** Reverted with
  `git apply -R fix.patch` (EXIT=0), rebuilt (`build-red-4.log`, EXIT=0), ran (`test-red-4.log`, **EXIT=8**, 0 vs 1 twice);
  re-applied (`git apply fix.patch`, EXIT=0), rebuilt (`build-green-3.log`, EXIT=0), ran (`test-green-3.log`,
  **EXIT=0**, 1/1 passed). Same conclusion from the pre-fix tree before the commit: `test-red-3.log` EXIT=8.
- **The test is deterministic.** No sleeps, no wall-clock timing, no threads started: it injects the handle through
  `setPreviewPlayHandleForTest()` and reads two in-process counters, then asserts exact values. It never reads the
  engine's queues - the removal is deferred to the render thread, so those could not answer deterministically.
- **Cause and completeness.** Every caller and sibling of what changed was checked:
  - the `stopPreview()` callers (`keyPressEvent` at `src/gui/FileBrowser.cpp:574`,
    `keyReleaseEvent` at `:621`, `previewFileItem` at `:840`, `hideEvent` at `:630`, `focusOutEvent` at `:640`, the
    mouse-release path at `:995`, and the new destructor at `:507`) all keep working; the null guard only adds a branch
    none of them can hit differently.
  - the other preview owner in the browser, `BrowserResultActions::stopPreview()`
    (`src/gui/BrowserResults.cpp:174-179`), does not hold a raw `PlayHandle` at all - it fires `browser.preview_stop`
    and the command owns the handle - so it has no equivalent teardown hole and is unchanged.
  - `include/FileBrowser.h` and `src/gui/FileBrowser.cpp` changed together; every target including that header was
    rebuilt (`zene`/`lmmsobjs`, `FileBrowserPreviewTeardownTest`, `TrackRouteDropTest`, `FileSearchJobTest`), and both
    ledger lines are in `tests/upstream-modifications.txt`.
- **No collateral damage.** With an engine the call sequence is unchanged (`removePlayHandle` then the pointer is
  nulled). No save format, project data, limit or check changed; nothing new rejects a legitimate caller; a project
  opened and rendered before opens and renders the same. The destructor only stops a preview that used to outlive its
  owner. No undo step is created (no model is touched) and no control command was added.
- **Verdict section.** The verdict is FIXED, so the ALREADY-FIXED / FALSE-POSITIVE evidence item does not apply; the
  REAL evidence is section 1.
- **Not proven, stated plainly:** the engine-side completion of the removal (`m_playHandlesToRemove` drained by the
  render stage) is engine behaviour this fix does not change and this test does not measure; what it measures is the
  widget's request, which is the defect.

## Other findings

- `docs`/`logs`: `r1`'s "stranded tracked.patch" mentioned in the checkpoint does not exist in this environment (no
  `tracked.patch` in the worktree, `~/.config/kads/zene/state/runs/new-p21-165.diag.r6/` is empty and no earlier
  `new-p21-165.*` run folder exists), so it was not used as a reference.
- Qt detail worth knowing for other widgets: a widget destroyed while visible gets no `QHideEvent`, so cleanup that
  lives only in `hideEvent` is not a teardown path. Not changed here beyond this widget.
- `tests/fork-sources.txt` and `tests/all-sources.txt` only reproduce from their own `git ls-files` recipe once a new
  test file is staged; the gate reports an untracked file as a manifest mismatch (seen in `gates-1.log`).
