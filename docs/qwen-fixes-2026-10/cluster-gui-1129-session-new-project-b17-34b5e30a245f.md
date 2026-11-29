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

## Commands

Round 1 logs (`...r1/logs`): RED build 0 / ctest 8, GREEN build 0 / ctest 0, 4b revert build 0 / ctest 8, reapply build 0 / ctest 0,
`feature_check.py` EXIT 0 (RESULT: PASS, 8 gates). Round 2 re-ran the whole proof in a fresh log folder (`...r2/logs`), one step at
a time, with the product code unchanged since commit `63309b0f43`:

| Step | Command | EXIT |
|---|---|---|
| fixed build | `cmake --build build --target ProjectOpenIntegrityTest -j4 > logs/build-1.log` | 0 |
| fixed test | `cd build/tests && ctest -R ProjectOpenIntegrityTest --output-on-failure > logs/test-1.log` | 0 |
| revert | `git diff 34b5e30a24 HEAD -- src/core/Song.cpp > logs/fix.patch && git apply -R logs/fix.patch` | 0 (patch 21 lines) |
| reversed build | same target, `logs/build-2.log` | 0 |
| reversed test | same ctest, `logs/test-2.log` | 8: only `newProjectFromTemplateIsNotModifiedAfterDeferredWork` fails, `'!song->isModified()' returned FALSE` at `ProjectOpenIntegrityTest.cpp:512` (10 passed, 1 failed) |
| reapply | `git apply logs/fix.patch` | 0 |
| fixed again build / test | `logs/build-3.log` / `logs/test-3.log` | 0 / 0 (`100% tests passed`) |

`git status --short` and `git diff --stat` were empty after the reapply.

## State sequence (Song.cpp changed)

The test (`newProjectFromTemplateIsNotModifiedAfterDeferredWork`) drives these states. The two runs differ only at the step marked.

Both runs:
1. `clearProject()` and `setLoadOnLaunch(false)`: the project is not modified.
2. A queued connection from `projectFileNameChanged` to `setModified()` is registered, then
   `createNewProjectFromTemplate(template)` is called (`ProjectOpenIntegrityTest.cpp:507`). Each `projectFileNameChanged` emission
   (the load setting the template's name at `Song.cpp:2078`, and the function's own clear) queues one `setModified()` call.

Fixed run (ctest 0):
3. Inside `createNewProjectFromTemplate`, `sendPostedEvents()` delivers the queued `setModified()` calls (`sendPostedEvents()` at `Song.cpp:2013`) and `setModified(false)`
   then clears the flag. The function returns with nothing pending.
4. The test's own `sendPostedEvents()` (line 511) therefore delivers nothing, and `isModified()` is false at line 512.

Reversed run (ctest 8):
3. `createNewProjectFromTemplate` returns with the queued `setModified()` calls still pending.
4. The test's `sendPostedEvents()` (line 511) delivers them, `isModified()` is true, and the assertion at line 512 fails.

## Self-check

- Test fails without the fix, passes with it: round 2 `test-2.log` EXIT 8 (reversed) vs `test-1.log` / `test-3.log` EXIT 0 (fixed).
  The test uses only API present on the base, so the reversed build succeeds (build-2.log EXIT 0) and the failure is the behaviour assertion.
- Deterministic: the seam is a `Qt::QueuedConnection` on `Song::projectFileNameChanged` and explicit `QCoreApplication::sendPostedEvents()`
  calls; no timers, sleeps or wall-clock values.
- Fix at the cause, callers and siblings: `createNewProjectFromTemplate` is called only from `createNewProject()` (`Song.cpp:1936,1944`);
  the built-in-default sibling path already drains and resets (`Song.cpp:1986-1988`); the header is unchanged.
- No collateral damage: `loadProject` and the save format are untouched, so old projects load as before. A refused load returns early
  (`m_loadRefusal` non-empty) so the previous project's unsaved edits keep their marker. No limit or check was added that other callers could hit.
- Not an ALREADY-FIXED/FALSE-POSITIVE verdict: the evidence for REAL is the red run above.
- No skips added; the new test function is small; complexity gate PASS. No control command added; no audio-thread code touched.
- Not verified: the GUI shortcut flow (Ctrl+N then Ctrl+O prompt). No GUI harness was run; the test injects a queued `setModified()` to model the deferred UI work.
- The untracked `Testing/` directory the review mentioned is not present in this worktree (`git status --short` is empty).

Delegation: Haiku ran the round 2 fixed / reversed / fixed build+test sequence (one start; round 1 used two); I rewrote the test-sequence
description, the report and the manifest, and read the logs.

## Other findings

None.
