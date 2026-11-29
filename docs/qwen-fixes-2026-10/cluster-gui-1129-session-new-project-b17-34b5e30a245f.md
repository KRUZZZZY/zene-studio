FIXED

# gui-1129-session-new-project-b17: a new project from a template can become dirty after loading

Finding (Luna 050/m0-train-55, B17): Ctrl+N then Ctrl+O without editing prompted to save a project nobody touched.

## Verdict: REAL

| Evidence | Where |
|---|---|
| `createNewProject()` takes the template path (user `default.mpt`, then the factory one) | `src/core/Song.cpp:1934-1946` |
| `createNewProjectFromTemplate()` called `loadProject()`, cleared the file name and returned, with no drain and no clean reset after the file-name change | `src/core/Song.cpp:1996-2005` at base |
| `loadProject()` resets the flag at its own end, before returning to the template function | `src/core/Song.cpp:2413` at base (`setModified(false)`) |
| `setModified(bool)` is ignored only while `m_loadingProject` is set, so a deferred slot running after the load marks the document modified | `src/core/Song.cpp:1028-1035` |
| the sibling path (built-in default project) drains posted events and only then resets the flag | `src/core/Song.cpp:1986-1988` |

## Fix (1 product file)

`Song::createNewProjectFromTemplate` now ends with `QCoreApplication::sendPostedEvents(); setModified(false);`, the same
drain-then-reset order the fallback path uses. It returns early when `m_loadRefusal` is non-empty: a refused load leaves the
PREVIOUS project loaded, and its unsaved edits must keep their modified marker (`src/core/Song.cpp:2094-2112` set the refusal).

Callers and siblings: `createNewProjectFromTemplate` is called only from `createNewProject()` (`Song.cpp:1936,1944`); the
header declaration is unchanged (`include/Song.h:485`), so no other target needed a rebuild. Saved data and the load path
(`loadProject`) are untouched. Realtime: this runs on the UI thread only; nothing on the audio thread changed.

## Regression test

`tests/src/core/ProjectOpenIntegrityTest.cpp`, `newProjectFromTemplateIsNotModifiedAfterDeferredWork`. It queues a reaction to
`Song::projectFileNameChanged` (emitted by the template function's own file-name clear), creates a project from a template
file, runs one `sendPostedEvents()` (what the event loop does before the next click) and asserts the project is not modified.
No timing or sleeps: queued delivery is driven explicitly. It uses only API present on the base, so the red run builds.

## Commands (from the logs in the log folder)

| Step | Command | EXIT |
|---|---|---|
| RED build | `cmake --build build --target ProjectOpenIntegrityTest -j4 > logs/build-1.log` | 0 |
| RED test | `cd build/tests && ctest -R ProjectOpenIntegrityTest --output-on-failure > logs/test-1.log` | 8 (`newProjectFromTemplateIsNotModifiedAfterDeferredWork`: `'!song->isModified()' returned FALSE`, line 512; 10 passed, 1 failed) |
| GREEN build | same target, `logs/build-2.log` | 0 |
| GREEN test | same ctest, `logs/test-2.log` | 0 |
| 4b revert | `git diff -- src/core/Song.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 |
| 4b build / test without fix | `logs/build-3.log` / `logs/test-3.log` | 0 / 8 (same single failure) |
| 4b reapply | `git apply logs/fix.patch` | 0 |
| 4b build / test with fix | `logs/build-4.log` / `logs/test-4.log` | 0 / 0 (`100% tests passed`) |
| Gates | `python3 .../feature_check.py <worktree> > logs/gates-1.log` | 0, RESULT: PASS (all 8 gates) |

Note: in step 4b the delegate started the revert-run build and ctest in parallel; the failing test shows the unfixed binary
was the one tested, and build-4/test-4 timestamps show the rebuilt binary ran for the final pass (binary mtime 04:36:34, test 04:36:36).

## State sequence (Song.cpp changed)

1. `clearProject()`: not modified. 2. `createNewProjectFromTemplate(template)` returns: `loadProject` has reset the flag, a queued
`setModified()` is pending. 3. `sendPostedEvents()` delivers it: before the fix `isModified()` is true, after the fix it is false
(the function drained it and reset the flag). 4. `projectFileName()` is empty (template cannot be overwritten).

## Self-check

- Test fails without the fix, passes with it: test-3.log EXIT 8 vs test-4.log EXIT 0.
- No skips added; the new test function is small (CCN 1); complexity gate PASS.
- No control command added; no audio-thread code touched.
- `tests/upstream-modifications.txt` already lists `src/core/Song.cpp`; the registration gate passed.
- Not verified: the GUI flow itself (Ctrl+N then Ctrl+O prompt); no GUI harness was run. The core test models the deferred event.

Delegation: Haiku ran the RED build+test and the GREEN / revert / reapply build+test sequence (two starts); I wrote the test,
fix, report and read the logs.

## Other findings

None.
