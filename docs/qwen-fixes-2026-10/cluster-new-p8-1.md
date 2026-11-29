FALSE-POSITIVE

# Cluster new-p8-1: applying a controller template cannot leave the project clean

## The finding

`src/core/ControlCommandsControllerTemplates.cpp:246` applies a template through
`ControllerSurface::applyTemplate()`, and the handler itself never calls
`setModified()`. The finding's own condition is "if `applyTemplate()` does not do
this internally, saving or quitting can lose the new bindings". It does do it
internally, so the described loss cannot happen.

## Verdict: the call the handler makes marks the project, twice over

1. `ControllerSurface::applyTemplate` (`src/core/ControllerSurface.cpp:165`) ends
   with

   ```
   205    if (created > 0 && Engine::getSong() != nullptr)
   206    {
   207        Engine::getSong()->setModified();
   208    }
   209    return created;
   ```

   That is exactly what the command's description promises
   (`src/core/ControlCommandsControllerTemplates.cpp:217-218`: "This creates project
   state (the model's <connection> element), so the project is marked modified").
   The function is the one implementation every path reaches: the command at
   `ControlCommandsControllerTemplates.cpp:246`, the controller-template menu, whose
   Apply action runs the command and does not call the surface itself
   (`src/gui/ControllerTemplateMenu.cpp:167-168`), and the tests. `applyTemplate`
   has no other product caller.

2. Measured on this branch, in this session. From a clean project
   (`Song::noteProjectSaved(QString())`, the product's own post-save path,
   `src/core/Song.cpp:2725-2729`, which is the only place that clears the flag on
   the save path), the real command
   `ControlRegistry::instance()->invoke("controller.template_apply", ...)` binds at
   least one control and leaves `Song::isModified()` true: `test-7.log`, `EXIT=0`;
   again `test-10.log`, `RESTORED_EXIT=0`. The flag is the one the quit/save prompt
   reads (`include/Song.h:552-555`, `isModified()` returns `m_modified`), and
   nothing on the path clears it: `ControlRegistry::runHandler`
   (`src/core/ControlRegistry.cpp:487-533`) never touches the flag, and the journal
   only sets it, on undo (`src/core/ProjectJournal.cpp:173`) and redo (`:225`).

3. The contract has a second, independent guarantee, so it does not hinge on one
   line: the binding a template creates goes through
   `bindMidiController()` (`src/core/MidiLearn.cpp:277-304`), which constructs a
   `MidiController`; its `MidiPort` constructor ends with `updateMidiPortMode()`
   (`src/core/midi/MidiPort.cpp:126`), and that function marks the Song
   (`src/core/midi/MidiPort.cpp:488-491`). Measured, not assumed: with the
   surface's marking removed (`no-marking.patch`, `git apply`, `APPLY_EXIT=0`) and
   `ControllerSurface.cpp` recompiled (`build-7.log`, `BUILD_EXIT=0`, the log shows
   `Building CXX object src/CMakeFiles/lmmsobjs.dir/core/ControllerSurface.cpp.o`),
   both cases still pass (`test-9.log`, `NO_MARKING_EXIT=0`). Restored with
   `git apply -R` (`APPLY_R_EXIT=0`), rebuilt (`build-8.log`, `BUILD_EXIT=0`), green
   again (`test-10.log`, `RESTORED_EXIT=0`).

4. The sibling paths mark the same way, so the family is consistent: MIDI learn
   (`src/core/MidiLearn.cpp:334-335`, "the binding lives in the project file, so the
   project is now dirty"), `controller.map`
   (`src/core/ControlCommandsControllerMap.cpp:190`) and `controller.unmap`
   (`:206`).

5. This was never different on this branch: `git blame -L 203,210` puts the marking
   in `cbb7176600` (2026-09-15), the controller-surface lane's first commit
   (`blame-2.log`, `BLAME_EXIT=0`). There is no earlier revision of `applyTemplate`
   that "already fixed" it.

## What the tests pin, and why there is no RED/GREEN pair

Commit `c026d9afeb` added two contract cases to
`tests/src/core/ControllerSurfaceTest.cpp`; the file is unchanged since
(`git log --oneline -3 -- tests/src/core/ControllerSurfaceTest.cpp` shows it as the
last edit, and `git status` shows no uncommitted edit):

- `ApplyingATemplateMarksTheProjectModified` (`:575-613`) - a clean project, one
  bound control, a saved template, then the REAL command: the reply binds at least
  one control and `Song::isModified()` is true. This is also the reconfiguration
  path: the template re-binds the control that was already bound when it was saved.
- `ATemplateThatBindsNothingLeavesTheProjectClean` (`:620-661`) - a template whose
  only target does not resolve here (`bound` 0, `skipped` 1, `missing` 1) leaves a
  clean project clean. This is the half that would catch the naive repair the
  finding invites (an unconditional `setModified()` in the handler): "a command ran"
  is not "project state changed".

There is no product change, so there is no RED/GREEN pair to run: the two cases
measure the contract the finding calls broken, and the closest honest negative
control is item 3 above - remove the marking, rebuild, run: still green, which
shows the guarantee is redundant rather than fragile. A test that isolated the
`MidiPort` marking instead would be a different, equally valid experiment; one that
claimed a RED run here would be fake.

## Test matrix for this area

| Path | Case | Result |
|---|---|---|
| normal: template binds a resolvable control | `ApplyingATemplateMarksTheProjectModified` | PASS (`test-7.log`, `test-10.log`) |
| reconfiguration: the same control is already bound | same case (the apply re-binds it) | PASS (`test-7.log`) |
| skip/failure: no target resolves | `ATemplateThatBindsNothingLeavesTheProjectClean` | PASS (`test-7.log`) |
| not found: template name does not exist | `TemplatesReportWhatTheyCannotResolve` (pre-existing) | PASS (`test-8.log`) |
| exhaustion | none in this path: the store is files, not a bounded pool | n/a |
| audio thread | untouched: no product change; no case runs on the audio thread | n/a |
| undo | untouched: the command's recorded descriptor and its single step are unchanged | n/a |
| platform | `QTemporaryDir` + `ConfigManager::setWorkingDir`, the pattern `ControlChainPresetTest` and `ControlArmReversibilityTest` already use; no POSIX-only absolute-path assumption | gates PASS (`gates-2.log`) |

The template store hangs off `<Documents>/Zene Studio/presets/controller-templates/`
(`src/core/ConfigManager.cpp:758-764` derives the working directory from
`QStandardPaths::DocumentsLocation`; `ControllerSurface.cpp:100-107` appends
`controller-templates`). `<Documents>` is a read-only mount on this box
(`env-probe-2.log`: `Read-only file system`, `MKDIR_EXIT=1`), which is why the two
new cases take a working directory of their own; without that they could not run
here at all.

## Commands run this session, with exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-1.r1/logs`.

| # | Exact command | Exit | Log |
|---|---|---:|---|
| 1 | `cmake --build build --target zene ControllerSurfaceTest -j4 > .../logs/build-6.log 2>&1; rc=$?; echo BUILD_EXIT=$rc >> .../logs/build-6.log; exit $rc` | 0 | `build-6.log` (`BUILD_EXIT=0`, both targets up to date) |
| 2 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified ATemplateThatBindsNothingLeavesTheProjectClean > .../logs/test-7.log 2>&1; echo EXIT=$?` | 0 | `test-7.log` (`PASS` both, `Totals: 4 passed, 0 failed`) |
| 3 | `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > .../logs/test-8.log 2>&1; echo CTEST_EXIT=$?` | 8 | `test-8.log`: 16 passed, 1 failed - the pre-existing `TemplatesSaveListReadAndApply` (`ControllerSurfaceTest.cpp:496`), see Other findings |
| 4 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../logs/gates-2.log 2>&1; echo GATES_EXIT=$?` | 0 | `gates-2.log` - all eight rows PASS |
| 5 | `mkdir -p "/home/kruzzzzy/Documents/Zene Studio/presets/controller-templates" > .../logs/env-probe-2.log 2>&1; echo MKDIR_EXIT=$? >> .../logs/env-probe-2.log` | 1 | `env-probe-2.log`: `Read-only file system` |
| 6 | `git apply .../logs/no-marking.patch; echo APPLY_EXIT=$?` | 0 | marking removed; `git diff --stat` shows `src/core/ControllerSurface.cpp | 4 ----` |
| 7 | `cmake --build build --target ControllerSurfaceTest -j4 > .../logs/build-7.log 2>&1; rc=$?; echo BUILD_EXIT=$rc >> .../logs/build-7.log; exit $rc` | 0 | `build-7.log` (`BUILD_EXIT=0`, `ControllerSurface.cpp.o` rebuilt) |
| 8 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified ATemplateThatBindsNothingLeavesTheProjectClean > .../logs/test-9.log 2>&1; echo NO_MARKING_EXIT=$?` | 0 | `test-9.log` - both PASS without the surface's marking (item 3) |
| 9 | `git apply -R .../logs/no-marking.patch; echo APPLY_R_EXIT=$?` | 0 | marking restored; `git status` clean |
| 10 | `cmake --build build --target ControllerSurfaceTest -j4 > .../logs/build-8.log 2>&1; rc=$?; echo BUILD_EXIT=$rc >> .../logs/build-8.log; exit $rc` | 0 | `build-8.log` (`BUILD_EXIT=0`) |
| 11 | `cd build/tests && ./ControllerSurfaceTest ApplyingATemplateMarksTheProjectModified ATemplateThatBindsNothingLeavesTheProjectClean > .../logs/test-10.log 2>&1; echo RESTORED_EXIT=$?` | 0 | `test-10.log` (`Totals: 4 passed, 0 failed`) |
| 12 | `cd build/tests && ctest -R ControllerSurfaceTest --output-on-failure > .../logs/test-11.log 2>&1; echo CTEST_EXIT=$?` | 8 | `test-11.log`: one `FAIL!` line, the same pre-existing case |
| 13 | `git blame -L 203,210 --date=short -- src/core/ControllerSurface.cpp > .../logs/blame-2.log 2>&1; echo BLAME_EXIT=$?` | 0 | `blame-2.log` - all eight lines from `cbb7176600` |

Not claimed: no full-suite run, no GUI harness run (no GUI file changed), and the
`ctest -R ControllerSurfaceTest` family is not green in this sandbox because of the
read-only store (item 3 above, and Other findings). Both cases this cluster added
pass on their own, and the failing case is one this branch does not touch.

## Self-check

1. *Does the regression test FAIL with the product change reverted and PASS with
   it?* There is no product change: the verdict is FALSE-POSITIVE and the diff
   carries a test and this report only. The cases are contract guards, and the
   nearest honest equivalent was run this session: with the marking the finding says
   is missing removed and rebuilt, they still pass (`build-7.log`, `BUILD_EXIT=0`;
   `test-9.log`, `NO_MARKING_EXIT=0`), because the binding marks the project through
   `MidiPort` as well. Restored, rebuilt and green again (`build-8.log`,
   `RESTORED_EXIT=0`). A claimed RED here would be a fake.
2. *Is the test deterministic?* Yes: no wall clock, no sleep, no thread, no timer.
   The seams are `ConfigManager::setWorkingDir()` onto a `QTemporaryDir`, restored by
   a `qScopeGuard` on every return path, and `Song::noteProjectSaved(QString())` for
   a known-clean project
   (`src/core/Song.cpp:2725-2729`); the binding is injected through the landed MIDI
   learn path with an explicit channel and controller number
   (`bindThroughMidiLearn(&knob, 7, 40)`). The command is called synchronously and
   its reply is asserted, so no ordering window exists.
3. *Is the fix at the cause and complete; every caller and sibling checked?* There
   is no fix to make. `ControllerSurface::applyTemplate` has exactly one product
   caller (`ControlCommandsControllerTemplates.cpp:246`) and one GUI path that runs
   the command (`ControllerTemplateMenu.cpp:167-168`); its siblings mark the project
   the same way (`MidiLearn.cpp:334-335`, `ControlCommandsControllerMap.cpp:190`,
   `:206`); and the wider object the value flows into, the `MidiPort` the binding
   constructs, marks the project on its own (`MidiPort.cpp:126`, `:488-491`).
4. *No collateral damage?* No product file changed, so projects, saved data and
   every other caller behave byte-identically; the only tree change in the cluster
   commit is a test. The two new cases write only inside a `QTemporaryDir` and
   remove their template files, and they restore the working directory before they
   return, so the cases that run after them (including the pre-existing save/list
   case) see the same configuration as before.
5. *If the verdict is FALSE-POSITIVE, the code that shows it?*
   `src/core/ControllerSurface.cpp:205-208` (the marking the finding says may be
   missing) reached from `src/core/ControlCommandsControllerTemplates.cpp:246`;
   `src/core/midi/MidiPort.cpp:126` with `:488-491` (the second, independent
   marking); `include/Song.h:552-555` and `src/core/Song.cpp:2725-2729` (the flag
   and its only clearing path); `blame-2.log` (the marking predates the feature
   commit).
6. *Sibling commands in the command files changed, consistent?* None changed: the
   diff touches `tests/src/core/ControllerSurfaceTest.cpp` and this report only, and
   the tests exercise `controller.template_apply` through the registry, so no other
   command's behaviour is touched. `controller.template_save`,
   `controller.template_list` and `controller.template_delete` are unchanged and
   none of them promises a modified flag (they write or read the user preset store,
   not the project).

## Other findings

- `ControllerSurfaceTest::TemplatesSaveListReadAndApply` (pre-existing, line 496)
  fails in this sandbox only: it saves into the real template store under
  `<Documents>/Zene Studio/`, and `<Documents>` is a read-only mount here
  (`env-probe-2.log`, `MKDIR_EXIT=1`). The argument that this is the store and not
  the code: in the same binary run, the same `saveTemplate` call succeeds in a
  writable `QTemporaryDir` (the two cases above) and fails only on `:496`, whose
  code this cluster does not touch. Not repaired here: making that case hermetic
  would change an existing test outside this finding's scope.
- Applying a template marks the project twice (the surface's explicit call and the
  `MidiPort` constructor). Harmless, and the reason a handler-only reading of this
  command is misleading; not changed.
- The test log prints `JO-ID ... already in use by Midicontroller!` twice, from
  cases that existed before this cluster (`test-8.log`). Not investigated here.
