FIXED

new-p22-53: `project.new` accepted a directory as `template` (`src/core/ControlCommandsProjectLifecycle.cpp`, finding line 152, the check was at :273 before this change).

## Verdict: REAL, and the damage was worse than the finding says

The handler required only that the path exist:

- `src/core/ControlCommandsProjectLifecycle.cpp:273` (before this commit): `if (!QFileInfo::exists(templ))` -> `NotFound`. `QFileInfo::exists()` is true for a directory, so a directory reached the next line.
- The next line then called `song->createNewProjectFromTemplate(templ)` — that call is at `:283` now; the fixed check at `:278` is the one that used to be at `:273`.
- `Song::createNewProjectFromTemplate` (`src/core/Song.cpp:1996-2005`) runs `loadProject(templ)` (`:1998`) and then clears the session's file name unconditionally: `m_oldFileName = ""; setProjectFileName("")` (`:2001-2002`).
- `Song::loadProject` cannot read a directory: `DataFile dataFile(...)` at `:2077` yields a null head (`:2082`), the refusal branch at `:2114` restores the previous file name (`:2122`), sets `m_loadRefusal` and returns **before** `clearProject()` — the previous project stays loaded and intact.

So the command answered `success` with `file: ""` for a session it never replaced, and the session had lost the name of the file it still had open: the next save would be a Save As, and `project.new` reported a replacement that did not happen.

Observed, not inferred — the red run (`logs/test-14-nofix-red.log`, product change reverted):

```
FAIL!  : ControlProjectTemplateTest::projectNewRefusesADirectoryAsTemplate() Compared values are not the same
   Actual   (Engine::getSong()->projectFileName()): ""
   Expected (session)                             : ".../ControlProjectTemplateTest-uOKTTC/open-session.mmpz"
```

## The fix

One predicate in `project.new`'s handler — `src/core/ControlCommandsProjectLifecycle.cpp:278`:

```cpp
if (!QFileInfo(templ).isFile())   // was: !QFileInfo::exists(templ)
```

The refusal keeps its kind (`NotFound`) and its message ("there is no template at '%1'"), which is still accurate: there is no template there. `isFile()` implies `exists()`, so every path the old check refused is still refused with the same answer, and a directory can no longer reach `createNewProjectFromTemplate`. No other line changed: no schema, no description, no result shape, and no control command was added (`commands_snapshot.json` is untouched; the canary does not move).

`project.new` without `template` is a different branch (`:287`, `createNewProject()`) and is untouched.

## The regression test

`tests/src/core/ControlProjectTemplateTest.cpp` (already the registered test for this area, `tests/CMakeLists.txt:307`, `tests/fork-sources.txt:2853`):

| Case | Test | Drives | Expects |
| --- | --- | --- | --- |
| failure (the regression) | `projectNewRefusesADirectoryAsTemplate` | `project.new {template: <existing directory>}` after `project.save` gave the session a file | the session keeps its file name; `!ok` with kind `NotFound` |
| failure (pre-existing guard) | `projectNewStillRefusesAMissingTemplate` | `project.new {template: <path that is not there>}` | `!ok` with kind `NotFound` — the answer the old check gave |
| normal path (guard) | `projectNewStillAcceptsATemplateFile` | `project.new {template: <a real .mpt>}` | `ok`, `template` echoed, session file name empty (a new project has none) |

Test matrix, the other rows the procedure asks for:

- **Exhaustion / reconfiguration:** none exists on this path. `template` holds no quota, pool, channel count or device/format choice; the handler's only state is the path check, and it mutates nothing before it (the `requireAbsolute` call at `:271` runs first and returns the same way). There is no resource to exhaust and nothing to reconfigure.
- **Audio thread:** no per-period code is touched. Every command handler runs on the UI thread through `ControlRegistry::dispatch` -> `runOnUiThread` (`src/core/ControlRegistry.cpp:274`), so the one `QFileInfo` stat happens there, not on the audio thread. No allocation, lock, wait, log or signal is added to any render path.
- **Undo:** `project.new` has no inverse and records no step; the fix makes the refused call return before the session is touched, so undo is exactly what it was.
- **Platforms:** `QFileInfo::isFile()` is portable and the path is still validated by `requireAbsolute` (`:229-239`) before it, so Windows drive letters and UNC paths are unaffected; no POSIX-only test was added (`QFileInfo::isAbsolute` is what the handler uses).

Determinism: the test uses no timer, no sleep, no thread and no injected clock. It builds its fixtures (a directory, a missing name, a saved project) inside its own `QTemporaryDir` and asserts only on what the command returns and on `Song::projectFileName()`. Every run takes the same path through the handler.

## Commands and EXIT codes

All commands ran from `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p22-53`; logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p22-53.r1/logs`. `T=<that log folder>`.

Rows 13 and 14 are the exact chained command lines recorded in the proof manifest (`logs/proof.json`), run in that order from the committed tree: the reverse-apply leaves the product change out, the chain exits 1, then the apply puts it back, the chain exits 0, and `git status` is clean afterwards. Rows 3-9 are the same two states run as separate commands.

| # | Command | EXIT | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ControlProjectTemplateTest -j4` | 0 | `build-10.log` |
| 2 | `cd build/tests && ./ControlProjectTemplateTest projectNewRefusesADirectoryAsTemplate projectNewStillRefusesAMissingTemplate projectNewStillAcceptsATemplateFile` | 0 | `test-13-green-final.log` |
| 3 | `git diff -- src/core/ControlCommandsProjectLifecycle.cpp > $T/fix.patch` | 0 (`WRITE_EXIT=0`) | — |
| 4 | `git apply -R $T/fix.patch` | 0 (`REVERT_EXIT=0`) | — |
| 5 | `cmake --build build --target ControlProjectTemplateTest -j4` | 0 | `build-11-nofix.log` |
| 6 | `cd build/tests && ./ControlProjectTemplateTest projectNewRefusesADirectoryAsTemplate projectNewStillRefusesAMissingTemplate projectNewStillAcceptsATemplateFile` | **1** (1 failed at the file-name comparison) | `test-14-nofix-red.log` |
| 7 | `git apply $T/fix.patch` | 0 (`REAPPLY_EXIT=0`) | — |
| 8 | `cmake --build build --target zene ControlProjectTemplateTest -j4` | 0 | `build-12-fix.log` |
| 9 | `cd build/tests && ./ControlProjectTemplateTest projectNewRefusesADirectoryAsTemplate projectNewStillRefusesAMissingTemplate projectNewStillAcceptsATemplateFile` | **0** (5 passed) | `test-15-refix-green.log` |
| 10 | `cd build/tests && ctest -R "ControlProject\|ProjectOpenIntegrity" --output-on-failure` | 0 (5/5) | `test-16-family.log` |
| 11 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-3.log` |
| 12 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p22-53` | 0 (`RESULT: PASS - submit`) | `submit-2.log` |
| 13 | `cd <worktree> && git apply -R $T/fix.patch && cmake --build build --target ControlProjectTemplateTest -j4 && cd build/tests && ./ControlProjectTemplateTest projectNewRefusesADirectoryAsTemplate projectNewStillRefusesAMissingTemplate projectNewStillAcceptsATemplateFile` | **1** (4 passed, 1 failed) | `build-13-red.log`, `test-17-red.log` |
| 14 | `cd <worktree> && git apply $T/fix.patch && cmake --build build --target zene ControlProjectTemplateTest -j4 && cd build/tests && ./ControlProjectTemplateTest projectNewRefusesADirectoryAsTemplate projectNewStillRefusesAMissingTemplate projectNewStillAcceptsATemplateFile` | **0** (`EXIT=0` recorded in the log) | `build-14-green.log`, `test-18-green.log` |

Earlier runs from the same session, kept so nothing is hidden (they used the same test file before its two guard cases were added; both show the same failure):

| Command | EXIT | Log |
| --- | --- | --- |
| `cmake --build build --target ControlProjectTemplateTest -j4` (baseline, before any test) | 0 (process exit; log ends `Built target ControlProjectTemplateTest`) | `build-1.log` |
| `ctest -R ControlProjectTemplateTest` (baseline, before any test) | 0 | `test-1-baseline.log` |
| build of the test with the new cases, product still unfixed | 0 | `build-2.log` |
| `ctest -R ControlProjectTemplateTest` (first RED) | 8 | `test-2-red.log` |
| build with the fix (`zene` + test) | 0 | `build-3.log` |
| `ctest -R ControlProjectTemplateTest` (first GREEN) | 0 | `test-3-green.log` |
| direct run of the two cases (first GREEN) | 0 | `test-4-green-direct.log` |
| build of the family targets | 0 | `build-4-family.log` |
| `ctest -R "ControlProject\|ProjectOpenIntegrity"` | 0 (5/5) | `test-5-family.log` |
| first 4b: rebuild without the fix | 0 | `build-5-nofix.log` |
| first 4b: run without the fix | 1 | `test-6-nofix-red.log` |
| first 4b: rebuild with the fix | 0 | `build-6-fixagain.log` |
| first 4b: run with the fix | 0 | `test-7-refix-green.log` |
| `feature_check.py` | 0 | `gates-1.log` |
| build after reordering the assertions | 0 | `build-7.log` |
| `ctest -R ControlProjectTemplateTest` | 0 | `test-8-green-final.log` |
| direct run of the two cases | 0 | `test-9-green-final-direct.log` |
| 4b with the reordered test: rebuild without the fix | 0 | `build-8-nofix-final.log` |
| 4b with the reordered test: run without the fix | 1 | `test-10-nofix-final-red.log` |
| 4b with the reordered test: rebuild with the fix | 0 | `build-9-fix-final.log` |
| 4b with the reordered test: run with the fix | 0 | `test-11-refix-final-green.log` |
| `ctest -R "ControlProject\|ProjectOpenIntegrity"` | 0 (5/5) | `test-12-family-final.log` |
| `feature_check.py` | 0 | `gates-2.log` |
| `submit_check.py` before the commit | 1 (nothing committed, report missing) | `submit-1-precommit.log` |

## Gates (`gates-3.log`, unpiped EXIT=0)

```
feature-check kads-new-p22-53 (base 34b5e30a2, 2 changed files)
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

Registration needed no change: `src/core/ControlCommandsProjectLifecycle.cpp` is a fork file already listed at `tests/fork-sources.txt:1907`, and `tests/src/core/ControlProjectTemplateTest.cpp` at `tests/fork-sources.txt:2853`. No product file was added and no inherited file was modified.

## Self-check

- **The regression test FAILS with the product change reverted and PASSES with it (exit codes).** Reverted (`git apply -R $T/fix.patch`, EXIT 0), rebuilt (`build-11-nofix.log`, EXIT 0), ran (`test-14-nofix-red.log`): **EXIT=1**, failing on `projectNewRefusesADirectoryAsTemplate` with `Actual "" / Expected ".../open-session.mmpz"`. Restored (`git apply $T/fix.patch`, EXIT 0), rebuilt `zene` and the test (`build-12-fix.log`, EXIT 0), ran (`test-15-refix-green.log`): **EXIT=0**, 5 passed. The two guard cases pass in both states, as guards must.
- **The test is deterministic.** No wall clock, sleep, timer, thread or random value: the fixtures are a directory, a missing name and a saved project inside the test's own `QTemporaryDir`, and the assertions are the command's reply and `Song::projectFileName()`. No seam is needed because the only input that varies is the fixture's own file-system kind.
- **The fix is at the cause and complete; every caller and sibling checked.** The cause is the one predicate in `project.new`'s handler (`:278`). Siblings and callers:
  - `project.new` without `template` -> `Song::createNewProject()` (`:287`), untouched.
  - The other callers of `Song::createNewProjectFromTemplate` cannot receive a user path that is a directory: `Song::createNewProject` passes its own default-template paths (`src/core/Song.cpp:1936`, `:1944`), `TemplatesMenu::addTemplatesFromDir` lists only `QDir::Files` (`src/gui/menus/TemplatesMenu.cpp:54-55`), and `src/core/main.cpp:1833` passes the internal recovery file. The shared function has no error channel, which is why the typed refusal belongs in the command — changing it would have meant a new return type through every caller for no behavioural gain on their paths.
  - `project.open`, the other path that takes a caller's path into `loadProject`: a directory is already answered with a typed `Refused` from `song->loadRefusal()` (`src/core/ControlCommandsProjectFiles.cpp:657-662`), the session is left as it was (`src/core/Song.cpp:2114-2122`) and no restore step is pushed, because a refused load returns before `pushLoadedSessionForRedo` (`src/core/SessionCheckpoint.cpp:263-264`). Unchanged and consistent with the refusal `project.new` now gives.
  - `project.save_as_template` (`:299`) takes a NAME, not a path, validated by `validTemplateName` which rejects separators (`:218-222`); `project.export_midi` (`:431`) and `project.save` write rather than load; `project.import` (`:388`) keeps its own `exists()` check (see Other findings); `transport.set_metronome` (`:506`) takes no path. None is affected.
- **No collateral damage.** No limit was added, and the new predicate is strictly stronger than the old one: `isFile()` implies `exists()`, so every path the old check accepted and that is a file is still accepted, with the same kind and message for the rest. Proven by the two guards (`projectNewStillRefusesAMissingTemplate`, `projectNewStillAcceptsATemplateFile`) and by the family run (`test-16-family.log`, 5/5: `ControlProjectArchiveTest`, `ControlProjectTemplateTest`, `ControlProjectMediaTest`, `ProjectOpenIntegrityTest`, `ControlProjectEvents`). Saved projects still load: the template fixture used by the accept case is written by `project.save` in this build and loaded back through `createNewProjectFromTemplate`.
- **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable: the verdict is FIXED, and the code above plus the red run show the defect in this tree.
- **Nothing added runs on the audio thread.** The changed line runs in a command handler dispatched through `ControlRegistry::dispatch` -> `runOnUiThread` (`src/core/ControlRegistry.cpp:274`); no render, play or period code was touched, and the added code is one `QFileInfo` query plus a string on a path that returns an error.
- **Sibling commands in the command file I changed** (`transport.audition_start`, `transport.audition_stop`, `transport.get_state`, `transport.groove`, `transport.low_latency`, `transport.metronome_options`, `transport.midi_options`, `transport.panic`, `transport.play`, `transport.punch_clear`, `transport.punch_get_state`, `transport.punch_here`, `transport.punch_set`, `transport.record`, `transport.record_options`): not affected. My whole product diff is one predicate inside `project.new`'s handler lambda (`src/core/ControlCommandsProjectLifecycle.cpp:265-292`). `"template"` is a command key in exactly one handler in `src/core/` — `project.new`'s args schema (`:258`), result schema (`:262`) and handler (`:268`, `:271`) are the only hits when `src/core/ControlCommands*.cpp` is searched for it — so no `transport.*` command takes a template or can reach the check. The only `transport.*` command registered in this file is `transport.set_metronome` (`:503-535`), which takes no path. The `transport.*` group lives in `src/core/ControlCommandsTransport.cpp:126`, `src/core/ControlCommandsPunch.cpp:233/267/293` and `src/core/ControlCommandsTransportMap.cpp:587`; none of them calls `Song::createNewProjectFromTemplate`, whose only callers are `src/core/ControlCommandsProjectLifecycle.cpp:283`, `src/core/Song.cpp:1936` and `:1944`, `src/gui/menus/TemplatesMenu.cpp:34` and `src/core/main.cpp:1833`.
- **Undo stays one honest step.** `project.new` records no undo step, and the fix only makes a refused call return before the session is touched. No new control command was added, so `tools/mcp-zene-control/zene_control/commands_snapshot.json` is unchanged.

## Other findings

- `project.import` (`src/core/ControlCommandsProjectLifecycle.cpp:407`) has the same `QFileInfo::exists()` shape. A directory there is answered with a typed `Refused` by `ImportFilter::tryImportFile` and adds no tracks, so it loses nothing and is not the reported bug; making it `NotFound` would change another command's answer outside this finding's scope. Left as it is, deliberately.
- `Song::createNewProject()` (`src/core/Song.cpp:1926-1946`) accepts its own `default.mpt` paths on `QFile::exists()` alone. A directory named `default.mpt` in the user template directory would take the same path into `createNewProjectFromTemplate`. Not reachable from `template`, and not reported; flagging it rather than changing it.
- In this test environment the fresh project's `tripleoscillator` and `kicker` instruments are not on the plugin search path, so a new project logs `Plugin not found.` warnings (`test-14-nofix-red.log`). Pre-existing, unrelated to this fix, and it fails nothing.
